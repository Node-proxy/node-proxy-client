#pragma once

#include <QElapsedTimer>
#include <QList>
#include <QMutex>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>

class QThread;
class QTimer;

namespace Sys {
    class GuardProcess;
    struct GuardConfig;

    // UI thread only, except state() and permitExtraCore().
    class KillSwitch : public QObject {
        Q_OBJECT

    public:
        enum class State { Disabled, Arming, Armed, Failed };

        // ThroneCore's exit code when THRONE_GUARD is set but it cannot adopt the guard group (no CAP_SETGID, or the GID is not
        // mapped in this user namespace). Must match guard.IdentityExitCode in core/internal/guard/guard.go.
        static constexpr int kCoreIdentityExitCode = 86;

        static KillSwitch *instance();

        // Any thread: a guard is armed or re-arming, so the app's own direct requests are dropped.
        static bool BlocksAppTraffic();

        // Any thread: the kill switch is wanted, i.e. kill_switch is on or secure_chain_mode forces it on.
        static bool Enabled();

        [[nodiscard]] State state() const { return state_.load(); }
        [[nodiscard]] bool allowsStart() const;
        [[nodiscard]] QString failureCode() const { return failureCode_; }
        [[nodiscard]] QString failureMessage() const { return failureMessage_; }
        [[nodiscard]] bool failedForPrivileges() const;
        // Failed with a code a respawn cannot fix while nothing changes: privilege, unsupported, config, overridden.
        [[nodiscard]] bool failedPersistently() const;
        // UI thread. Failed (unsupported) only because the core cannot adopt the guard group while a guard still runs and blocks:
        // profiles are refused, but the kill switch is not "not active".
        [[nodiscard]] bool failedForIdentity() const;
        [[nodiscard]] QString failureText() const;

        // Any thread. Set by noteIdentityUnsupported(); CoreProcess::Start then omits THRONE_GUARD.
        [[nodiscard]] bool identityUnsupported() const { return identityUnsupported_.load(); }

        // Main thread, when a core exited with kCoreIdentityExitCode. Sticky until kill_switch is turned off (never saved): the
        // guard keeps being armed and blocking, but the state reports Failed with code "unsupported" (detail as the message), so
        // starts stay refused and the process lives.
        void noteIdentityUnsupported(const QString &detail);

        // Main thread, before the first apply(); headless --no-kill-switch. A saved kill_switch=true then fails closed with code
        // "overridden" instead of arming, so profiles stay refused while the API can turn the setting off. Never saved.
        void setOverride(bool overridden);

        // Any thread: the Throne API's TCP listen port, 0 when it does not listen. The guard lets the replies of inbound connections
        // to it out, so a kill switch never cuts the API off. A change re-applies an armed or arming guard on the UI thread.
        static void SetApiPort(quint16 port);

        void apply();

        void whenSettled(QObject *context, std::function<void(bool armed)> callback);

        // Worker threads only: blocks until the guard permits the extra core's executable or gives up (Windows).
        bool permitExtraCore(const QString &path);

        // UI thread. The user's explicit "Disconnect" in the GUI (StopOptions::userDisconnect): the Windows guard service lifts
        // its block (RELEASE) until the next start; always sent, whatever state was cached. Nothing else lifts it: not an API or
        // automatic stop, not exit, not a crash, not shutdown(). A --guard process is closed until the next start.
        void releaseByUser();

        // UI thread, before every start: re-arms the Windows guard service after releaseByUser(), or starts the --guard process
        // the first time and after releaseByUser() (the state turns Arming).
        void armForStart();

        // Worker threads only. Pings of servers go out directly, not through the chain: the Windows guard service lets the
        // core reach these addresses too, on top of the VPN servers, until endDirectTests(). True when nothing needed doing.
        bool allowDirectTests(const QStringList &ips, QString *error);

        // Worker threads only. Back to the VPN servers alone.
        void endDirectTests();

        // Worker threads only, after the bootstrap and before the build: blocks until the Windows guard service has replaced its
        // list of VPN servers the core may reach before its tunnel is up with ips (SET_VPN_IPS). Literal IP addresses only;
        // anything else is skipped. True when nothing needed sending (no service, no block, no address); false with *error set
        // when the service refused or did not answer, and the start must not go on.
        bool allowVpnServers(const QStringList &ips, QString *error);

        // UI thread. Never lifts the Windows guard service's block; it only stops talking to it (or closes a --guard process).
        void shutdown();

    signals:
        void stateChanged();

    private:
        struct Waiter {
            QPointer<QObject> context;
            bool bound = false;
            // Waits for the pending guard to resolve, not only for the state to leave Arming.
            bool idle = false;
            std::function<void(bool)> callback;
        };

        KillSwitch() = default;

        void spawn(const GuardConfig &config);
        void closeGuard(GuardProcess *guard);
        void readOutput(GuardProcess *guard);
        void readErrors(GuardProcess *guard, bool flush);
        void handleLine(GuardProcess *guard, const QString &line);
        void onReady(GuardProcess *guard);
        void onReadyTimeout(GuardProcess *guard);
        void onStartFailed(GuardProcess *guard);
        void onFinished(GuardProcess *guard, int exitCode, bool crashed);
        void armFailed(const QString &code, const QString &message);
        void protectionLost(const QString &code, const QString &message);
        void fail(const QString &code, const QString &message);
        // Identity unsupported: report Failed (unsupported) while any guard keeps running and blocking.
        void failIdentity();
        void setState(State state);
        void settle();
        void whenIdle(std::function<void()> callback);
        // A guard process is starting or a command to the guard service is in flight.
        [[nodiscard]] bool hasPending() const;

#ifdef Q_OS_WIN
        enum class Backend { Unknown, Service, Missing, Process };
        struct ServiceResult {
            // The service answered (ok may still be false).
            bool answered = false;
            bool ok = false;
            QString code;
            QString message;
            QStringList vpnIps;
            QStringList warnings;
            bool armed = false;
        };

        // Decides between the guard service and (debug builds only) a --guard process; true for the service or its absence.
        bool useService();
        void applyService();
        void serviceSync();
        void serviceArm(const GuardConfig &config);
        void serviceRelease(const QString &why);
        void serviceCommand(const QByteArray &command, int timeoutMs, std::function<void(const ServiceResult &)> done);
        void servicePoll();
        void serviceUnavailable(const QString &message);

        Backend backend_ = Backend::Unknown;
        // The service's state is known (STATUS answered, or this run armed or released it).
        bool serviceKnown_ = false;
        // The service holds no block: the user's Disconnect, a disarmed state at startup, or an --unblock; armForStart() ends it.
        bool released_ = false;
        int serviceInFlight_ = 0;
        bool serviceSyncing_ = false;
        // Replies to commands sent before the last release or re-arm are stale.
        quint64 serviceGeneration_ = 0;
        QByteArray serviceWanted_;
        QByteArray serviceArmed_;
        QStringList serviceExtraPaths_;
        QStringList serviceVpnIps_;
        QThread *serviceThread_ = nullptr;
        QObject *serviceWorker_ = nullptr;
        QTimer *servicePollTimer_ = nullptr;
#endif

        std::atomic<State> state_ = State::Disabled;
        std::atomic<bool> identityUnsupported_ = false;
        QString identityDetail_;
        bool overridden_ = false;
        // The VPN servers the last start allowed (allowVpnServers), kept so the pings' extra addresses can be taken back.
        QMutex baseIpsMutex_;
        QStringList baseIps_;
        // Sends the full allowed list; an empty one only when allowEmpty.
        bool sendVpnIps(const QStringList &ips, QString *error, bool allowEmpty);
        // The --guard process blocks only from a start until the user's Disconnect: none at launch, none after Disconnect.
        bool processReleased_ = true;
        GuardProcess *active_ = nullptr;
        GuardProcess *pending_ = nullptr;
        QString failureCode_;
        QString failureMessage_;
        QElapsedTimer lastRespawn_;
        QList<Waiter> waiters_;
        bool shutdown_ = false;
    };
} // namespace Sys
