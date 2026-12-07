#include "include/sys/KillSwitch.hpp"
#include "include/global/Brand.hpp"

#include "include/configs/DnsAddress.h"
#include "include/configs/SecureBootstrap.h"
#include "include/global/Configs.hpp"
#include "include/global/Logger.hpp"
#include "include/sys/CoreElevation.hpp"
#include "include/sys/Process.hpp"
#include "include/sys/ServiceManager.hpp"

#include <QDeadlineTimer>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QThread>
#include <QTimer>

#ifdef Q_OS_WIN
#include "include/sys/windows/GuardService.hpp"

#include <QHostAddress>
#include <QJsonParseError>
#endif

#include <chrono>
#include <future>
#include <memory>
#include <utility>

namespace Sys {
    namespace {
        constexpr int kReadyTimeoutMs = 15000;
        constexpr int kCloseGraceMs = 5000;
        constexpr int kRespawnIntervalMs = 30000;
        constexpr int kShutdownWaitMs = 3000;

        const QString kPrivilege = QStringLiteral("privilege");
        const QString kUnsupported = QStringLiteral("unsupported");
        const QString kConfig = QStringLiteral("config");
        const QString kTampered = QStringLiteral("tampered");
        const QString kInternal = QStringLiteral("internal");
        const QString kCrash = QStringLiteral("crash");
        const QString kTimeout = QStringLiteral("timeout");
        const QString kOverridden = QStringLiteral("overridden");
        // Windows: the guard service is not installed, not running, or does not answer.
        const QString kServiceUnavailable = QStringLiteral("service_unavailable");

        std::atomic<quint16> g_killSwitchApiPort{0};
        // Set once instance() has built the switch on the UI thread; SetApiPort never creates it from a worker.
        std::atomic<KillSwitch *> g_killSwitchInstance{nullptr};

        QString killSwitchIdentityMessage(const QString &detail) {
            auto message = QStringLiteral("the core cannot adopt the kill-switch group 1950896719 here (it needs CAP_SETGID and that GID "
                                          "mapped in this user namespace); the kill switch keeps blocking traffic, and profiles stay "
                                          "refused until kill_switch is turned off");
            if (!detail.isEmpty()) message += QStringLiteral("; the core reported: %1").arg(detail);
            return message;
        }

        // Must match genTunName() and the l3-direct outbound's bridge_name in generate.cpp.
        QString tunName() {
#ifdef Q_OS_MACOS
            return {};
#else
            return QStringLiteral(BRAND_TUN_NAME);
#endif
        }

        QString bridgeName() {
#ifdef Q_OS_LINUX
            if (Configs::dataManager->settingsRepo->vpn_l3_bridge) return QStringLiteral(BRAND_BRIDGE_NAME);
#endif
            return {};
        }

#ifdef Q_OS_WIN
        constexpr int kPermitTimeoutMs = 15000;
        // Installing the base tier can take a while on a busy BFE.
        constexpr int kServiceArmTimeoutMs = 30000;
        constexpr int kServiceTimeoutMs = 10000;
        constexpr int kServicePollMs = 10000;

        // The guard drops relative entries; resolve them against the working directory the core inherits.
        QString nativePath(const QString &path) {
            const auto trimmed = path.trimmed();
            if (trimmed.isEmpty()) return {};
            return QDir::toNativeSeparators(QDir::cleanPath(QDir::current().absoluteFilePath(trimmed)));
        }

        bool listsPath(const QStringList &paths, const QString &path) {
            return paths.contains(nativePath(path), Qt::CaseInsensitive);
        }

        // An address the guard service accepts as a VPN server or DoH resolver (a global unicast one), as it prints it; empty
        // for anything else.
        QString guardAddress(const QString &text) {
            QHostAddress address;
            if (!address.setAddress(text.trimmed()) || address.isNull()) return {};
            bool mapped = false;
            const quint32 v4 = address.toIPv4Address(&mapped);
            if (mapped) address = QHostAddress(v4);
            address.setScopeId({});
            if (address.isLoopback() || address.isMulticast() || address.isLinkLocal() || address.isBroadcast() ||
                address == QHostAddress(QHostAddress::AnyIPv4) || address == QHostAddress(QHostAddress::AnyIPv6)) {
                return {};
            }
            return address.toString();
        }

        // The DoH resolvers secure mode dials directly (secure_doh_servers, else the built-in ones), by IP, for the guard
        // service's narrow permit to them; the service falls back to the built-in ones when this is empty.
        QStringList dohIps() {
            QStringList ips;
            for (const auto &server : Configs::SecureDohServers()) {
                Configs::DnsAddress parsed;
                if (!Configs::ParseDnsAddress(server, &parsed)) continue;
                if (const auto ip = guardAddress(parsed.server); !ip.isEmpty() && !ips.contains(ip, Qt::CaseInsensitive)) ips << ip;
            }
            return ips;
        }
#endif

        void stopHard(QProcess *process) {
#ifdef Q_OS_MACOS
            // Never SIGKILL on macOS: pf keeps the rules until the guard removes them itself.
            process->terminate();
#else
            process->kill();
#endif
        }

        const char *stateName(KillSwitch::State state) {
            switch (state) {
                case KillSwitch::State::Disabled: return "disabled";
                case KillSwitch::State::Arming: return "arming";
                case KillSwitch::State::Armed: return "armed";
                case KillSwitch::State::Failed: return "failed";
            }
            return "unknown";
        }
    } // namespace

    struct GuardConfig {
        QByteArray json;
        QStringList extraPaths;
    };

    namespace {
        // forService: the Windows guard service permits only the core images it finds under Program Files itself and ignores
        // extra_paths, so none are sent; it gets the DoH resolvers' addresses, and the boot-time block is asked for (never by
        // a debug build).
        GuardConfig buildConfig(bool forService = false) {
            const auto *settings = Configs::dataManager->settingsRepo.get();
            GuardConfig config;
#ifdef Q_OS_WIN
            if (!forService) {
                for (const auto &path : settings->GetExtraCorePaths()) {
                    const auto native = nativePath(path);
                    if (!native.isEmpty() && !config.extraPaths.contains(native, Qt::CaseInsensitive)) config.extraPaths << native;
                }
            }
#endif
            // Secure chain mode has a LAN switch of its own; disable_private_range_bypass is the routing profile's.
            const bool allowLan = settings->secure_chain_mode ? settings->secure_allow_lan : !settings->disable_private_range_bypass;
            QJsonObject object{
                {"allow_lan", allowLan},
                {"tun_name", tunName()},
                {"tun_cidrs", QJsonArray{settings->vpn_tun_ipv4_cidr, settings->vpn_tun_ipv6_cidr}},
                {"extra_paths", QJsonArray::fromStringList(config.extraPaths)},
                {"bridge_name", bridgeName()},
                {"api_port", int(g_killSwitchApiPort.load())},
            };
            if (forService) {
#ifdef NKR_CPP_DEBUG
                object.insert(QStringLiteral("boot_time"), false);
#else
                object.insert(QStringLiteral("boot_time"), true);
#endif
#ifdef Q_OS_WIN
                object.insert(QStringLiteral("doh_ips"), QJsonArray::fromStringList(dohIps()));
#endif
            }
            config.json = QJsonDocument(object).toJson(QJsonDocument::Compact);
            return config;
        }
    } // namespace

    class GuardProcess : public QProcess {
    public:
        explicit GuardProcess(QObject *parent) : QProcess(parent), readyTimer(new QTimer(this)) {
            readyTimer->setSingleShot(true);
        }

        QByteArray config;
        // What the guard reads on stdin: config plus launch-only keys, never compared.
        QByteArray launch;
        QStringList extraPaths;
        QByteArray stderrTail;
        QTimer *readyTimer;
        bool ready = false;
        // Once set, the guard's exit is expected and never read as a failure.
        bool closing = false;
    };

    // Never destroyed: ~QProcess would SIGKILL a guard that still has to remove its own rules.
    KillSwitch *KillSwitch::instance() {
        static auto *self = [] {
            auto *created = new KillSwitch;
            g_killSwitchInstance.store(created);
            return created;
        }();
        return self;
    }

    bool KillSwitch::BlocksAppTraffic() {
        // Never instance(): built on a worker thread, the switch would live there.
        const auto *self = g_killSwitchInstance.load();
        if (self == nullptr) return false;
        const auto current = self->state();
        return current == State::Armed || current == State::Arming;
    }

    bool KillSwitch::Enabled() {
        // The user's choice in secure chain mode too: on by default, asked once in a portable copy.
        return Configs::dataManager->settingsRepo->kill_switch;
    }

    bool KillSwitch::allowsStart() const {
        const auto current = state();
        return current == State::Disabled || current == State::Armed;
    }

    bool KillSwitch::failedForPrivileges() const {
        return state() == State::Failed && failureCode_ == kPrivilege;
    }

    bool KillSwitch::failedPersistently() const {
        if (state() != State::Failed) return false;
        return failureCode_ == kPrivilege || failureCode_ == kUnsupported || failureCode_ == kConfig || failureCode_ == kOverridden;
    }

    bool KillSwitch::failedForIdentity() const {
        return state() == State::Failed && failureCode_ == kUnsupported && identityUnsupported_ && (active_ != nullptr || pending_ != nullptr);
    }

    QString KillSwitch::failureText() const {
        if (failureCode_ == kOverridden) return failureMessage_;
        QString text;
        if (failureCode_ == kPrivilege) {
#ifdef Q_OS_WIN
            text = CoreElevation::CurrentStatus() == CoreElevation::Status::Stale
                       ? tr("Node Proxy Client was updated: grant the core administrator rights again to turn the kill switch back on.")
                       : tr("The kill switch needs the core to run as administrator.");
#else
            text = tr("The kill switch needs the core to have root privileges.");
#endif
            // The guard's own text for an unprivileged core only repeats the line above.
            if (failureMessage_.startsWith(QLatin1String("the kill switch needs the core"))) return text;
        } else if (failureCode_ == kUnsupported) {
            return failureMessage_.isEmpty() ? tr("The kill switch is not supported on this system.") : failureMessage_;
        } else if (failureCode_ == kTampered) {
            text = tr("Another program removed the kill switch rules or disabled the system firewall.");
        } else if (failureCode_ == kConfig) {
            text = tr("The kill switch rejected its settings.");
        } else if (failureCode_ == kServiceUnavailable) {
            text = tr("The kill switch service is not installed or not running, so Node Proxy Client does not connect. Grant the core "
                      "administrator rights again or reinstall Node Proxy Client.");
        } else {
            text = tr("The kill switch process stopped unexpectedly.");
        }
        if (!failureMessage_.isEmpty()) text += "\n\n" + tr("Details: %1").arg(failureMessage_);
        return text;
    }

    void KillSwitch::noteIdentityUnsupported(const QString &detail) {
        identityDetail_ = detail;
        identityUnsupported_ = true;
        apply();
    }

    void KillSwitch::setOverride(bool overridden) {
        overridden_ = overridden;
    }

    void KillSwitch::SetApiPort(quint16 port) {
        if (g_killSwitchApiPort.exchange(port) == port) return;
        // Not built yet: its first apply() reads the new port.
        auto *self = g_killSwitchInstance.load();
        if (self == nullptr) return;
        // The state is read on the UI thread, so an apply() racing this change cannot keep the old port.
        QMetaObject::invokeMethod(self, [self] {
            const auto current = self->state();
            // A guard kept under the identity failure reports Failed but still needs the new port.
            if (current != State::Arming && current != State::Armed && self->active_ == nullptr && self->pending_ == nullptr) return;
            // A teardown stops the listener first; re-arming then would only respawn a guard that shutdown() closes next.
            if (Configs::dataManager->settingsRepo->prepare_exit) return;
            self->apply();
        }, Qt::QueuedConnection);
    }

    void KillSwitch::apply() {
        if (shutdown_) return;
#ifdef Q_OS_WIN
        if (useService()) {
            applyService();
            return;
        }
#endif
        if (!Enabled()) {
            identityUnsupported_ = false;
            identityDetail_.clear();
            const bool wasOn = state() != State::Disabled;
            closeGuard(std::exchange(pending_, nullptr));
            closeGuard(std::exchange(active_, nullptr));
            if (wasOn) MW_show_log(tr("[Kill switch] Off."));
            setState(State::Disabled);
            settle();
            return;
        }
        if (processReleased_) {
            // No start since launch or since the user's Disconnect: the internet stays open until armForStart().
            closeGuard(std::exchange(pending_, nullptr));
            closeGuard(std::exchange(active_, nullptr));
            if (state() != State::Disabled) setState(State::Disabled);
            settle();
            return;
        }
        if (overridden_) {
            closeGuard(std::exchange(pending_, nullptr));
            closeGuard(std::exchange(active_, nullptr));
            const auto message = QStringLiteral("turned off for this run by --no-kill-switch (THRONE_KILL_SWITCH); profiles stay refused "
                                                "until kill_switch is turned off");
            if (state() == State::Failed && failureCode_ == kOverridden && failureMessage_ == message) {
                settle();
                return;
            }
            fail(kOverridden, message);
            return;
        }
        if (identityUnsupported_ && state() == State::Armed) failIdentity();
        const auto config = buildConfig();
        if (pending_ != nullptr && pending_->config == config.json) return;
        if (active_ != nullptr && active_->config == config.json) {
            if (pending_ != nullptr) {
                closeGuard(std::exchange(pending_, nullptr));
                settle();
            }
            return;
        }
        spawn(config);
    }

    void KillSwitch::whenSettled(QObject *context, std::function<void(bool armed)> callback) {
        if (state() != State::Arming) {
            callback(state() == State::Armed);
            return;
        }
        waiters_.append({context, context != nullptr, false, std::move(callback)});
    }

    bool KillSwitch::hasPending() const {
#ifdef Q_OS_WIN
        if (serviceInFlight_ > 0) return true;
#endif
        return pending_ != nullptr;
    }

    void KillSwitch::whenIdle(std::function<void()> callback) {
        if (!hasPending()) {
            callback();
            return;
        }
        waiters_.append({this, true, true, [callback = std::move(callback)](bool) { callback(); }});
    }

    bool KillSwitch::permitExtraCore(const QString &path) {
#ifndef Q_OS_WIN
        Q_UNUSED(path)
        return true;
#else
        if (state() == State::Disabled) return true;
        auto promise = std::make_shared<std::promise<bool>>();
        auto future = promise->get_future();
        runOnUiThread([this, path, promise] {
            const auto listed = [this, path] {
                return active_ != nullptr && listsPath(active_->extraPaths, path);
            };
            if (state() == State::Disabled || listed()) {
                promise->set_value(true);
                return;
            }
            if (backend_ == Backend::Service) {
                // The guard service never widens the core's permits to programs named over its pipe.
                MW_show_log(tr("[Kill switch] The kill switch service does not allow extra cores such as %1.").arg(nativePath(path)));
                promise->set_value(false);
                return;
            }
            auto *settings = Configs::dataManager->settingsRepo.get();
            if (settings->AddExtraCorePath(path)) settings->Save();
            MW_show_log(tr("[Kill switch] Allowing the extra core %1.").arg(nativePath(path)));
            apply();
            whenIdle([this, promise, listed] { promise->set_value(state() == State::Armed && listed()); });
        });
        if (future.wait_for(std::chrono::milliseconds(kPermitTimeoutMs)) != std::future_status::ready) return false;
        try {
            return future.get();
        } catch (const std::future_error &) {
            return false;
        }
#endif
    }

    void KillSwitch::shutdown() {
        if (shutdown_) return;
        shutdown_ = true;
        waiters_.clear();
        active_ = nullptr;
        pending_ = nullptr;
#ifdef Q_OS_WIN
        // The guard service keeps its block: an exit is not the user's Disconnect. Replies still on their way are dropped.
        if (servicePollTimer_ != nullptr) servicePollTimer_->stop();
        if (serviceThread_ != nullptr) {
            serviceThread_->quit();
            serviceThread_->wait(QDeadlineTimer(kShutdownWaitMs));
        }
#endif

        QList<GuardProcess *> guards;
        // GuardProcess has no metaobject of its own, and every QProcess child is one.
        for (auto *child : findChildren<QProcess *>(QString(), Qt::FindDirectChildrenOnly)) guards << static_cast<GuardProcess *>(child);
        for (auto *guard : guards) {
            guard->closing = true;
            guard->readyTimer->stop();
            if (guard->state() != QProcess::NotRunning) guard->closeWriteChannel();
        }
        const QDeadlineTimer deadline(kShutdownWaitMs);
        for (auto *guard : guards) {
            if (guard->state() != QProcess::NotRunning) guard->waitForFinished(int(qMax<qint64>(0, deadline.remainingTime())));
        }
        for (auto *guard : guards) {
            if (guard->state() == QProcess::NotRunning) continue;
            LOG_WARN("kill switch: a guard did not exit after its input closed, stopping it");
            stopHard(guard);
            guard->waitForFinished(1000);
        }
    }

    void KillSwitch::spawn(const GuardConfig &config) {
        closeGuard(std::exchange(pending_, nullptr));
        auto *guard = new GuardProcess(this);
        guard->config = config.json;
        guard->launch = config.json;
        if (active_ != nullptr) {
            // The READY guard's anchor stays loaded until this one is ready, so no state formed outside the block (macOS flush).
            auto object = QJsonDocument::fromJson(config.json).object();
            object.insert(QStringLiteral("keep_states"), true);
            guard->launch = QJsonDocument(object).toJson(QJsonDocument::Compact);
        }
        guard->extraPaths = config.extraPaths;
        pending_ = guard;

        connect(guard->readyTimer, &QTimer::timeout, this, [this, guard] { onReadyTimeout(guard); });
        // The write channel stays open for the guard's whole life: EOF is its signal to remove the rules.
        connect(guard, &QProcess::started, this, [guard] {
            if (!guard->closing) guard->write(guard->launch + '\n');
        });
        connect(guard, &QProcess::readyReadStandardOutput, this, [this, guard] { readOutput(guard); });
        connect(guard, &QProcess::readyReadStandardError, this, [this, guard] { readErrors(guard, false); });
        connect(guard, &QProcess::errorOccurred, this, [this, guard](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) {
                onStartFailed(guard);
                return;
            }
            LOG_WARN(QString("kill switch: guard process error %1: %2").arg(int(error)).arg(guard->errorString()));
        });
        connect(guard, &QProcess::finished, this, [this, guard](int exitCode, QProcess::ExitStatus status) {
            onFinished(guard, exitCode, status == QProcess::CrashExit);
        });

        LOG_INFO("kill switch: starting a guard with " + QString::fromUtf8(guard->launch));
        // Before start(): Windows reports a failed start synchronously, and that must move Arming on to Failed.
        // Under an identity failure the state stays Failed (unsupported) whatever the guard does.
        if (active_ == nullptr && !identityUnsupported()) setState(State::Arming);
        guard->readyTimer->start(kReadyTimeoutMs);
        auto env = Sys::ServiceManager::ChildEnvironment();
        Sys::CoreElevation::ApplyEnvironment(env);
        guard->setProcessEnvironment(env);
        Configs_sys::IsolateChild(guard);
        guard->start(Configs::FindCoreRealPath(), {QStringLiteral("--guard")});
    }

    void KillSwitch::closeGuard(GuardProcess *guard) {
        if (guard == nullptr || guard->closing) return;
        guard->closing = true;
        guard->readyTimer->stop();
        if (guard->state() == QProcess::NotRunning) {
            guard->deleteLater();
            return;
        }
        guard->closeWriteChannel();
        QTimer::singleShot(kCloseGraceMs, guard, [guard] {
            if (guard->state() == QProcess::NotRunning) return;
            LOG_WARN("kill switch: a closed guard is still running, stopping it");
            stopHard(guard);
        });
    }

    void KillSwitch::readOutput(GuardProcess *guard) {
        while (guard->canReadLine()) {
            const auto line = QString::fromUtf8(guard->readLine()).trimmed();
            if (!line.isEmpty()) handleLine(guard, line);
        }
    }

    void KillSwitch::readErrors(GuardProcess *guard, bool flush) {
        guard->stderrTail += guard->readAllStandardError();
        for (auto end = guard->stderrTail.indexOf('\n'); end >= 0; end = guard->stderrTail.indexOf('\n')) {
            const auto line = QString::fromUtf8(guard->stderrTail.left(end)).trimmed();
            guard->stderrTail.remove(0, end + 1);
            if (!line.isEmpty()) MW_show_log("[Kill switch] " + line);
        }
        if (flush && !guard->stderrTail.trimmed().isEmpty()) {
            MW_show_log("[Kill switch] " + QString::fromUtf8(guard->stderrTail).trimmed());
            guard->stderrTail.clear();
        }
    }

    void KillSwitch::handleLine(GuardProcess *guard, const QString &line) {
        const auto verb = line.section(' ', 0, 0);
        const auto rest = line.section(' ', 1);
        if (verb == QLatin1String("WARN")) {
            LOG_WARN("kill switch: " + rest);
            MW_show_log(tr("[Kill switch] Warning: %1").arg(rest));
            return;
        }
        if (verb == QLatin1String("READY")) {
            onReady(guard);
            return;
        }
        if (verb != QLatin1String("ERROR") && verb != QLatin1String("FAIL")) {
            MW_show_log("[Kill switch] " + line);
            return;
        }
        if (guard->closing) return;
        const auto code = rest.section(' ', 0, 0);
        const auto message = rest.section(' ', 1);
        const bool wasActive = guard == active_;
        const bool wasPending = guard == pending_;
        if (wasActive) active_ = nullptr;
        if (wasPending) pending_ = nullptr;
        closeGuard(guard);
        if (wasActive) protectionLost(code, message);
        else if (wasPending) armFailed(code, message);
    }

    void KillSwitch::onReady(GuardProcess *guard) {
        if (guard != pending_ || guard->ready) return;
        guard->ready = true;
        guard->readyTimer->stop();
        auto *previous = std::exchange(active_, guard);
        pending_ = nullptr;
        closeGuard(previous);
        LOG_INFO("kill switch: armed with " + QString::fromUtf8(guard->config));
        MW_show_log(previous == nullptr ? tr("[Kill switch] On: only traffic through Node Proxy Client can leave this device.")
                                        : tr("[Kill switch] New settings applied."));
        if (identityUnsupported_) {
            failIdentity();
            return;
        }
        setState(State::Armed);
        settle();
    }

    void KillSwitch::onReadyTimeout(GuardProcess *guard) {
        if (guard != pending_ || guard->ready) return;
        pending_ = nullptr;
        closeGuard(guard);
        stopHard(guard);
        armFailed(kTimeout, tr("the kill switch did not respond within %1 seconds").arg(kReadyTimeoutMs / 1000));
    }

    void KillSwitch::onStartFailed(GuardProcess *guard) {
        guard->readyTimer->stop();
        const auto message = tr("could not start %1: %2").arg(guard->program(), guard->errorString());
        LOG_ERROR("kill switch: " + message);
        const bool wasPending = !guard->closing && guard == pending_;
        if (wasPending) pending_ = nullptr;
        guard->closing = true;
        guard->deleteLater();
        if (wasPending) armFailed(kInternal, message);
    }

    void KillSwitch::onFinished(GuardProcess *guard, int exitCode, bool crashed) {
        readOutput(guard);
        if (const auto last = QString::fromUtf8(guard->readAllStandardOutput()).trimmed(); !last.isEmpty()) {
            handleLine(guard, last);
        }
        readErrors(guard, true);
        guard->readyTimer->stop();

        Logging::Write(guard->closing ? Logging::Level::Info : Logging::Level::Error,
                       QString("kill switch: guard %1 (code %2)").arg(crashed ? "crashed" : "exited").arg(exitCode));
        const bool wasActive = !guard->closing && guard == active_;
        const bool wasPending = !guard->closing && guard == pending_;
        if (wasActive) active_ = nullptr;
        if (wasPending) pending_ = nullptr;
        guard->closing = true;
        guard->deleteLater();
        if (wasActive) {
            protectionLost(kCrash, crashed ? tr("the kill switch process crashed")
                                           : tr("the kill switch process exited with code %1").arg(exitCode));
        } else if (wasPending) {
            armFailed(kCrash, crashed ? tr("the kill switch process crashed before it was ready")
                                      : tr("the kill switch process exited with code %1 before it was ready").arg(exitCode));
        }
    }

    void KillSwitch::armFailed(const QString &code, const QString &message) {
        LOG_ERROR(QString("kill switch: arming failed (%1): %2").arg(code, message));
        if (active_ != nullptr) {
            MW_show_log(tr("[Kill switch] The new settings could not be applied, the previous ones stay in force: %1").arg(message));
            if (code != kPrivilege && code != kUnsupported && code != kConfig) {
                // apply() is a no-op once the kept guard's config matches again (e.g. the API port moved back).
                QTimer::singleShot(kRespawnIntervalMs, this, [this] {
                    if (shutdown_ || pending_ != nullptr || active_ == nullptr) return;
                    if (Configs::dataManager->settingsRepo->prepare_exit) return;
                    apply();
                });
            }
            settle();
            return;
        }
        fail(code, message);
    }

    void KillSwitch::protectionLost(const QString &code, const QString &message) {
        LOG_ERROR(QString("kill switch: protection lost (%1): %2").arg(code, message));
        MW_show_log(tr("[Kill switch] Protection lost: %1").arg(message));
        if (shutdown_) return;
        if (!Enabled()) {
            apply();
            return;
        }
        if (pending_ != nullptr) {
            if (!identityUnsupported()) setState(State::Arming);
            settle();
            return;
        }
        const bool recoverable = code != kPrivilege && code != kUnsupported && code != kConfig;
        if (recoverable && (!lastRespawn_.isValid() || lastRespawn_.hasExpired(kRespawnIntervalMs))) {
            lastRespawn_.start();
            MW_show_log(tr("[Kill switch] Starting it again..."));
            spawn(buildConfig());
            return;
        }
        fail(code, message);
    }

    void KillSwitch::fail(const QString &code, const QString &message) {
        failureCode_ = code;
        failureMessage_ = message;
        MW_show_log(tr("[Kill switch] Not active: %1").arg(message.isEmpty() ? code : message));
        setState(State::Failed);
        settle();
    }

    void KillSwitch::failIdentity() {
        const auto message = killSwitchIdentityMessage(identityDetail_);
        if (state() != State::Failed || failureCode_ != kUnsupported || failureMessage_ != message) {
            failureCode_ = kUnsupported;
            failureMessage_ = message;
            // Not fail(): its "Not active" would be wrong while a guard still blocks.
            MW_show_log(QStringLiteral("[Kill switch] Profiles refused (%1): %2").arg(kUnsupported, message));
            setState(State::Failed);
        }
        settle();
    }

    void KillSwitch::setState(State state) {
        if (state != State::Failed) {
            failureCode_.clear();
            failureMessage_.clear();
        }
        if (state_.exchange(state) == state) return;
        LOG_INFO(QString("kill switch: %1").arg(stateName(state)));
        emit stateChanged();
    }

    void KillSwitch::settle() {
        const auto waiting = std::exchange(waiters_, {});
        for (const auto &waiter : waiting) {
            if (waiter.idle ? hasPending() : state() == State::Arming) {
                waiters_.append(waiter);
                continue;
            }
            if (waiter.bound && waiter.context.isNull()) continue;
            waiter.callback(state() == State::Armed);
        }
    }

    void KillSwitch::releaseByUser() {
        if (shutdown_) return;
#ifdef Q_OS_WIN
        if (backend_ != Backend::Service) {
#endif
            processReleased_ = true;
            apply();
            return;
#ifdef Q_OS_WIN
        }
        // Never skipped on a cached released_: the service may have been armed again since (another session, a restart), and
        // the user's Disconnect must lift whatever it holds now.
        serviceRelease(QStringLiteral("the user disconnected"));
        setState(State::Disabled);
        settle();
#endif
    }

    void KillSwitch::armForStart() {
        if (shutdown_) return;
#ifdef Q_OS_WIN
        if (backend_ != Backend::Service) {
#endif
            if (!std::exchange(processReleased_, false)) return;
            apply();
            return;
#ifdef Q_OS_WIN
        }
        if (!released_) return;
        if (!Enabled() || overridden_) return;
        // A STATUS still in flight must not report the old, released state over this arm.
        ++serviceGeneration_;
        released_ = false;
        serviceKnown_ = true;
        serviceArm(buildConfig(true));
#endif
    }

    bool KillSwitch::allowVpnServers(const QStringList &ips, QString *error) {
        {
            QMutexLocker lock(&baseIpsMutex_);
            baseIps_ = ips;
        }
        return sendVpnIps(ips, error, false);
    }

    bool KillSwitch::allowDirectTests(const QStringList &ips, QString *error) {
        QStringList all;
        {
            QMutexLocker lock(&baseIpsMutex_);
            all = baseIps_;
        }
        all << ips;
        return sendVpnIps(all, error, false);
    }

    void KillSwitch::endDirectTests() {
        QStringList base;
        {
            QMutexLocker lock(&baseIpsMutex_);
            base = baseIps_;
        }
        sendVpnIps(base, nullptr, true);
    }

    bool KillSwitch::sendVpnIps(const QStringList &ips, QString *error, bool allowEmpty) {
#ifndef Q_OS_WIN
        Q_UNUSED(ips)
        Q_UNUSED(error)
        Q_UNUSED(allowEmpty)
        return true;
#else
        if (state() == State::Disabled) return true;
        QStringList wanted;
        for (const auto &ip : ips) {
            if (const auto text = guardAddress(ip); !text.isEmpty() && !wanted.contains(text, Qt::CaseInsensitive)) wanted << text;
        }
        if (wanted.isEmpty() && !allowEmpty) return true;
        struct Outcome {
            bool ok = false;
            QString error;
        };
        auto promise = std::make_shared<std::promise<Outcome>>();
        auto future = promise->get_future();
        runOnUiThread([this, wanted, promise] {
            if (shutdown_ || backend_ != Backend::Service || !Enabled() || overridden_ || released_ || state() == State::Disabled) {
                promise->set_value({true, {}});
                return;
            }
            LOG_INFO("kill switch: allowing the VPN servers " + wanted.join(", "));
            serviceCommand("SET_VPN_IPS " + QJsonDocument(QJsonArray::fromStringList(wanted)).toJson(QJsonDocument::Compact), kServiceArmTimeoutMs,
                           [this, promise](const ServiceResult &result) {
                               const bool ok = result.answered && result.ok;
                               if (ok) {
                                   serviceVpnIps_ = result.vpnIps;
                                   // An ARM answered while this was in flight left the state to it.
                                   if (serviceInFlight_ == 0 && state() == State::Arming && !released_ && !identityUnsupported_ &&
                                       !serviceArmed_.isEmpty() && serviceArmed_ == serviceWanted_) {
                                       setState(State::Armed);
                                   }
                               } else {
                                   LOG_ERROR("kill switch: the guard service did not take the VPN servers: " + result.message);
                               }
                               promise->set_value({ok, ok ? QString() : result.message.isEmpty() ? result.code : result.message});
                               settle();
                           });
        });
        // Commands run one at a time, so an ARM ahead of this one may take its own timeout first.
        if (future.wait_for(std::chrono::milliseconds(2 * kServiceArmTimeoutMs + kServiceTimeoutMs)) != std::future_status::ready) {
            if (error != nullptr) *error = tr("the kill switch service did not answer");
            return false;
        }
        try {
            const auto outcome = future.get();
            if (!outcome.ok && error != nullptr) *error = outcome.error;
            return outcome.ok;
        } catch (const std::future_error &) {
            if (error != nullptr) *error = tr("the kill switch is shutting down");
            return false;
        }
#endif
    }

#ifdef Q_OS_WIN
    bool KillSwitch::useService() {
        if (backend_ == Backend::Unknown || backend_ == Backend::Missing) {
            const auto previous = backend_;
            if (GuardService::Installed()) {
                backend_ = Backend::Service;
            } else if (!GuardService::IsInstalledCopy()) {
                // Portable copy: the --guard process holds the block only while the app runs (lifted on exit or crash),
                // so deleting the folder can never leave the computer offline.
                backend_ = Backend::Process;
            } else {
#ifdef NKR_CPP_DEBUG
                // Debug builds only: the --guard process lifts its block when Throne dies, which the release build never allows.
                backend_ = Backend::Process;
#else
                backend_ = Backend::Missing;
#endif
            }
            if (backend_ != previous) {
                const QString what = backend_ == Backend::Service   ? QStringLiteral("using the guard service")
                                     : backend_ == Backend::Process ? QStringLiteral("the guard service is not installed, using a --guard process (portable copy: protection lasts while the app runs)")
                                                                    : QStringLiteral("the guard service is not installed");
                LOG_INFO("kill switch: " + what);
            }
            if (backend_ == Backend::Service && previous == Backend::Missing) serviceKnown_ = false;
        }
        return backend_ != Backend::Process;
    }

    void KillSwitch::applyService() {
        if (servicePollTimer_ == nullptr) {
            servicePollTimer_ = new QTimer(this);
            servicePollTimer_->setInterval(kServicePollMs);
            connect(servicePollTimer_, &QTimer::timeout, this, [this] { servicePoll(); });
            servicePollTimer_->start();
        }
        if (!Enabled()) {
            const bool wasOn = state() != State::Disabled;
            // Turning the setting off is the user's explicit choice, like Disconnect; secure chain mode never gets here.
            if (backend_ == Backend::Service && !(serviceKnown_ && released_)) serviceRelease(QStringLiteral("kill_switch was turned off"));
            if (wasOn) MW_show_log(tr("[Kill switch] Off."));
            setState(State::Disabled);
            settle();
            return;
        }
        if (overridden_) {
            // The service keeps whatever block it holds; only Disconnect lifts it.
            const auto message = QStringLiteral("turned off for this run by --no-kill-switch (THRONE_KILL_SWITCH); profiles stay refused "
                                                "until kill_switch is turned off");
            if (state() == State::Failed && failureCode_ == kOverridden && failureMessage_ == message) {
                settle();
                return;
            }
            fail(kOverridden, message);
            return;
        }
        if (backend_ == Backend::Missing) {
            serviceUnavailable(tr("the kill switch service (%1) is not installed").arg(QString::fromWCharArray(GuardService::kServiceName)));
            return;
        }
        if (!serviceKnown_) {
            serviceSync();
            return;
        }
        if (released_) {
            setState(State::Disabled);
            settle();
            return;
        }
        const auto config = buildConfig(true);
        if (serviceInFlight_ > 0 && serviceWanted_ == config.json) return;
        if (serviceInFlight_ == 0 && state() == State::Armed && serviceArmed_ == config.json) return;
        serviceArm(config);
    }

    // At startup: whether the service still blocks (a crash, a reboot) decides between arming now and waiting for a start.
    void KillSwitch::serviceSync() {
        if (serviceSyncing_) return;
        serviceSyncing_ = true;
        // A failed service stays Failed while it is retried, so the state does not flicker every poll.
        if (state() != State::Failed && !identityUnsupported()) setState(State::Arming);
        const auto generation = serviceGeneration_;
        serviceCommand("STATUS", kServiceTimeoutMs, [this, generation](const ServiceResult &result) {
            serviceSyncing_ = false;
            if (generation != serviceGeneration_) {
                settle();
                return;
            }
            if (!result.answered) {
                serviceUnavailable(result.message);
                return;
            }
            serviceKnown_ = true;
            serviceVpnIps_ = result.vpnIps;
            released_ = !result.armed;
            if (released_) LOG_INFO("kill switch: the guard service holds no block; it arms at the next start");
            apply();
        });
    }

    void KillSwitch::serviceArm(const GuardConfig &config) {
        serviceWanted_ = config.json;
        if (state() != State::Armed && !identityUnsupported()) setState(State::Arming);
        LOG_INFO("kill switch: arming the guard service with " + QString::fromUtf8(config.json));
        const auto generation = serviceGeneration_;
        serviceCommand("ARM " + config.json, kServiceArmTimeoutMs, [this, generation, config](const ServiceResult &result) {
            if (generation != serviceGeneration_) {
                settle();
                return;
            }
            if (!result.answered || !result.ok) {
                const auto code = !result.answered ? kServiceUnavailable : result.code.isEmpty() ? kInternal : result.code;
                LOG_ERROR(QString("kill switch: the guard service did not arm (%1): %2").arg(code, result.message));
                if (serviceInFlight_ > 0) {
                    // A newer command decides the state.
                    settle();
                    return;
                }
                if (!result.answered) {
                    serviceUnavailable(result.message);
                } else if (state() == State::Armed) {
                    // The service keeps the previous base rules until a new set is installed whole.
                    MW_show_log(tr("[Kill switch] The new settings could not be applied, the previous ones stay in force: %1").arg(result.message));
                    settle();
                } else {
                    fail(code, result.message);
                }
                return;
            }
            serviceArmed_ = config.json;
            serviceExtraPaths_ = config.extraPaths;
            serviceVpnIps_ = result.vpnIps;
            for (const auto &warning : result.warnings) MW_show_log(tr("[Kill switch] Warning: %1").arg(warning));
            if (serviceInFlight_ > 0) {
                settle();
                return;
            }
            LOG_INFO("kill switch: the guard service armed with " + QString::fromUtf8(config.json));
            MW_show_log(state() == State::Armed ? tr("[Kill switch] New settings applied.")
                                                : tr("[Kill switch] On: only traffic through Node Proxy Client can leave this device."));
            if (identityUnsupported_) {
                failIdentity();
                return;
            }
            setState(State::Armed);
            settle();
        });
    }

    void KillSwitch::serviceRelease(const QString &why) {
        // Replies to an ARM or STATUS still in flight are stale from here on.
        ++serviceGeneration_;
        released_ = true;
        serviceKnown_ = true;
        serviceArmed_.clear();
        serviceWanted_.clear();
        serviceExtraPaths_.clear();
        LOG_INFO("kill switch: releasing the guard service's block: " + why);
        serviceCommand("RELEASE", kServiceArmTimeoutMs, [this](const ServiceResult &result) {
            if (result.answered && result.ok) {
                MW_show_log(tr("[Kill switch] Network block lifted."));
            } else {
                LOG_ERROR("kill switch: the guard service did not release: " + result.message);
                MW_show_log(tr("[Kill switch] Could not lift the network block: %1. Run \"Remove network block\" from the Start menu.")
                                .arg(result.message));
            }
            settle();
        });
    }

    void KillSwitch::serviceUnavailable(const QString &message) {
        if (state() == State::Failed && failureCode_ == kServiceUnavailable && failureMessage_ == message) {
            settle();
            return;
        }
        // The persistent rules keep blocking without the service, but the tun's permits are gone: nothing connects.
        fail(kServiceUnavailable, message);
    }

    // Every kServicePollMs: notices a dead or returning service, and a block lifted outside Throne.
    void KillSwitch::servicePoll() {
        if (shutdown_ || serviceInFlight_ > 0 || serviceSyncing_) return;
        const auto *settings = Configs::dataManager->settingsRepo.get();
        if (settings->prepare_exit || !Enabled() || overridden_) return;
        const bool unavailable = state() == State::Failed && failureCode_ == kServiceUnavailable;
        if (backend_ == Backend::Missing) {
            if (unavailable) apply();
            return;
        }
        if (backend_ != Backend::Service) return;
        if (!serviceKnown_ || unavailable) {
            serviceKnown_ = false;
            apply();
            return;
        }
        // Polled while released too, so the cached state never hides a block armed again outside this session.
        const auto generation = serviceGeneration_;
        serviceCommand("STATUS", kServiceTimeoutMs, [this, generation](const ServiceResult &result) {
            if (generation != serviceGeneration_ || serviceInFlight_ > 0) {
                settle();
                return;
            }
            if (!result.answered) {
                // Released, there is nothing to protect until the next start, which finds the service missing itself.
                if (released_) {
                    settle();
                    return;
                }
                serviceUnavailable(result.message);
                return;
            }
            serviceVpnIps_ = result.vpnIps;
            if (released_) {
                if (result.armed) {
                    // Armed again elsewhere (another session's start, a REARM): follow it, so Disconnect knows to lift it.
                    LOG_INFO("kill switch: the guard service was armed again outside this session");
                    released_ = false;
                    serviceKnown_ = false;
                    apply();
                    return;
                }
                settle();
                return;
            }
            if (!result.armed && state() == State::Armed) {
                MW_show_log(tr("[Kill switch] The network block was lifted outside Node Proxy Client; it comes back at the next connection."));
                released_ = true;
                serviceArmed_.clear();
                setState(State::Disabled);
            }
            settle();
        });
    }

    // Commands run one at a time, in order, on a thread of their own; done runs on this (the UI) thread unless shut down.
    void KillSwitch::serviceCommand(const QByteArray &command, int timeoutMs, std::function<void(const ServiceResult &)> done) {
        if (serviceThread_ == nullptr) {
            serviceThread_ = new QThread(this);
            serviceThread_->setObjectName(QStringLiteral("KillSwitchService"));
            serviceWorker_ = new QObject;
            serviceWorker_->moveToThread(serviceThread_);
            connect(serviceThread_, &QThread::finished, serviceWorker_, &QObject::deleteLater);
            serviceThread_->start();
        }
        ++serviceInFlight_;
        QMetaObject::invokeMethod(serviceWorker_, [this, command, timeoutMs, done = std::move(done)] {
            const auto reply = GuardService::Transact(command, timeoutMs);
            QMetaObject::invokeMethod(this, [this, reply, done] {
                --serviceInFlight_;
                if (shutdown_) return;
                ServiceResult result;
                result.answered = reply.answered;
                if (!reply.answered) {
                    result.message = reply.error;
                } else {
                    QJsonParseError parseError{};
                    const auto object = QJsonDocument::fromJson(reply.json, &parseError).object();
                    if (parseError.error != QJsonParseError::NoError) {
                        result.answered = false;
                        result.message = tr("the kill switch service sent an invalid reply");
                    } else {
                        result.ok = object.value(QStringLiteral("ok")).toBool();
                        result.code = object.value(QStringLiteral("code")).toString();
                        result.message = object.value(QStringLiteral("error")).toString();
                        result.armed = object.value(QStringLiteral("armed")).toBool();
                        for (const auto &value : object.value(QStringLiteral("vpn_ips")).toArray()) result.vpnIps << value.toString();
                        for (const auto &value : object.value(QStringLiteral("warnings")).toArray()) result.warnings << value.toString();
                    }
                }
                done(result);
            }, Qt::QueuedConnection);
        }, Qt::QueuedConnection);
    }
#endif
} // namespace Sys
