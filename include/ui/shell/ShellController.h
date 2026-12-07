#pragma once

#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QObject>
#include <QPair>
#include <QSet>
#include <QString>

#include <memory>
#include <optional>

#include "include/engine/EngineTypes.h"

class MainWindow;
class QTimer;
class QWidget;

namespace Configs {
    class Profile;
}

// What the Node Proxy window shows and does, on top of the engine and MainWindow (which stays the owner of the tray, the
// engine policy and the classic view). UI thread only.
class ShellController : public QObject {
    Q_OBJECT

public:
    enum class Status {
        Off,
        Connecting,
        Disconnecting,
        Protected,
        // Not connected while the kill switch holds the network closed (after a failure, or before the first connect).
        Blocked,
        // The kill switch itself could not be turned on.
        Failed,
    };

    // How traffic leaves (setting secure_route_mode).
    enum class RouteMode { Chain = 0, VpnOnly = 1, ProxyOnly = 2 };

    enum class ConnectBlocker { None, NeedProxy, NeedVpn };

    // One node of the chain the user builds on the home screen: device -> node 1 -> ... -> internet.
    enum class NodeKind { Vpn, Proxy };
    struct ChainNode {
        NodeKind kind = NodeKind::Vpn;
        // -1 while none is chosen.
        int profileId = -1;
        bool operator==(const ChainNode &other) const { return kind == other.kind && profileId == other.profileId; }
    };
    static constexpr int kMaxChainNodes = 3;

    // Whether the landing proxy relays UDP (SOCKS5 UDP ASSOCIATE), checked through the running connection.
    enum class UdpSupport { Unknown, Checking, Supported, NotSupported, NeedsConnection };

    explicit ShellController(MainWindow *mainWindow, QObject *parent = nullptr);

    MainWindow *mainWindow() const { return m_mainWindow; }

    Status status() const;

    // Connected, but the last pings through the whole chain failed: the kill switch keeps the traffic blocked.
    bool chainDown() const;

    // The last start failure, cleared by the next connect or disconnect.
    QString lastError() const { return m_lastError; }

    // Why the kill switch is not working; empty when it works.
    QString killSwitchProblem() const;

    std::shared_ptr<Configs::Profile> running() const;

    // The landing proxy runs on its own, without a VPN in front of it.
    bool proxyOnlyRunning() const;

    RouteMode routeMode() const;

    // Saves the mode; a running connection switches over at once. error gets a refusal.
    bool setRouteMode(RouteMode mode, QString *error = nullptr);

    // The mode the running connection uses (routeMode() while not connected).
    RouteMode effectiveRouteMode() const;

    int landingProxyId() const;

    // Null while none is chosen or it was deleted.
    std::shared_ptr<Configs::Profile> landingProxy() const;

    // The chain as saved: secure_route_mode, the selected VPN, secure_extra_vpn_ids and the landing proxy. A node whose
    // profile is missing has profileId -1.
    QList<ChainNode> chainNodes() const;

    // 1 to 3 nodes, every one chosen, a proxy only last, no profile twice.
    static bool chainNodesValid(const QList<ChainNode> &nodes);

    // Saves the chain and moves a running connection onto it; error gets a refusal.
    bool setChainNodes(const QList<ChainNode> &nodes, QString *error = nullptr);

    // The profiles of the other nodes, so a picker for node `index` can keep them out.
    QSet<int> chainProfilesExcept(int index) const;

    // A VPN profile id, or -1.
    int selectedVpn() const;

    std::shared_ptr<Configs::Profile> selectedVpnProfile() const;

    // While connected through a VPN, switching reconnects through the new server.
    void setSelectedVpn(int id);

    QString exitIp() const;

    QString exitLocation() const;

    // The address the device dials for a VPN server: its IP, the cached IP of its name, else the name.
    static QString vpnDialAddress(const std::shared_ptr<Configs::Profile> &profile);

    // host:port of a proxy.
    static QString proxyAddress(const std::shared_ptr<Configs::Profile> &profile);

    // Where a node of the chain is, by IP where possible: the address it is dialed at, else one looked up while connected
    // (then the lookup goes through the chain, so nothing leaks); the configured name until then. host:port for a proxy.
    QString nodeAddress(const std::shared_ptr<Configs::Profile> &profile);

    // This computer's address in the local network, or empty.
    static QString localAddress();

    // Ping through the whole running chain in ms; 0 while unknown, -1 when the last one failed.
    int chainLatency() const { return m_chainLatency; }

    // The latest pings (-1 = failed), oldest first.
    QList<int> chainLatencyHistory() const { return m_latencyHistory; }

    // Pings the running chain now (also done every 30 s while connected).
    void refreshChainLatency();

    // The user's "Check" after the chain went down: pings at once and, when that fails too, reconnects. The kill switch stays
    // on throughout, so nothing leaks meanwhile.
    void recheckChain();

    // A recheck is running.
    bool rechecking() const { return m_rechecking; }

    UdpSupport udpSupport(int proxyProfileId) const;

    // Checks the landing proxy's UDP support through the running connection; false when that is not possible now.
    bool checkUdp();

    // Seconds since the current connection came up; 0 while not connected.
    qint64 sessionSeconds() const;

    std::optional<Engine::LiveRates> liveRates() const;

    // Bytes moved since the connection came up, summed from the live rates once a second.
    qint64 sessionDownloaded() const { return m_sessionDown; }

    qint64 sessionUploaded() const { return m_sessionUp; }

    // The latest rates in bytes per second (download, upload), one a second, oldest first.
    QList<QPair<qint64, qint64>> rateHistory() const { return m_rateHistory; }

    // "1.4 MB/s"
    static QString rateText(qint64 bytesPerSecond);

    // Fills in what the window shows for these profiles, once a session each: the country (an exit IP test) where it is
    // unknown and, with ping, the latency where there is none. The lists refresh when the results come in.
    void checkProfiles(const QList<int> &profileIds, bool ping = false);

    // "183 MB"
    static QString bytesText(qint64 bytes);

    // A country name in the window's language for an ISO code (English for the countries without a Russian name here).
    static QString countryName(const QString &countryCode);

    // The protocol and its transport or security in plain words: "VLESS · XHTTP", "VLESS · Reality", "SOCKS5".
    static QString profileDetails(const std::shared_ptr<Configs::Profile> &profile);

    // The name without a flag.
    static QString plainName(const std::shared_ptr<Configs::Profile> &profile);

    ConnectBlocker connectSelected();

    // The user's Disconnect: also lifts the kill switch's block.
    void disconnectVpn();

    // Connect when off or blocked, disconnect when connected or connecting.
    ConnectBlocker toggleConnection();

    // Makes profileId the landing proxy and applies it to a running connection; error gets the refusal.
    bool setLandingProxy(int profileId, QString *error = nullptr);

    // Applies a settings commit's restart to a running connection.
    static void applyPendingRestart();

    void showClassicView();

    static bool isProxyType(const QString &type);

    static bool isVpnType(const QString &type);

    // In tab order; archived groups are skipped.
    static QList<std::shared_ptr<Configs::Profile>> vpnProfiles();

    static QList<std::shared_ptr<Configs::Profile>> proxyProfiles();

    // Country flag (from the last IP test) and name.
    static QString profileTitle(const std::shared_ptr<Configs::Profile> &profile);

    // The protocol in plain words (VLESS, Trojan, ...).
    static QString profileProtocol(const std::shared_ptr<Configs::Profile> &profile);

    // The first plain (non-subscription, non-archived) group, created when there is none; -1 with error on failure.
    static int localGroupId(QString *error);

    static QString groupName(int groupId);

    static bool isSubscriptionGroup(int groupId);

signals:
    // Connection state, running profile, exit IP, kill switch, mode, chain ping or UDP check changed.
    void stateChanged();

    // Profiles, groups or settings changed.
    void listsChanged();

    // Once a second, for rates and the session time.
    void tick();

private:
    void onConnectionStateChanged(Engine::ConnectionState state);

    ConnectBlocker startProfile(int profileId);

    // The profile a mode starts: the landing proxy for proxy only, else the chosen VPN server (-1 when missing).
    int targetProfileFor(RouteMode mode);

    void onLatency(int latencyMs);

    // Once a second: adds the live rates to the session totals and the history.
    void sampleRates();

    void onUdpResult(int proxyId, bool conclusive, bool supported);

    MainWindow *m_mainWindow;
    QTimer *m_tick = nullptr;
    QTimer *m_pingTimer = nullptr;
    QElapsedTimer m_session;
    QString m_lastError;
    int m_selectedVpn = -1;
    int m_chainLatency = 0;
    int m_pingFailures = 0;
    bool m_pinging = false;
    bool m_rechecking = false;
    QList<int> m_latencyHistory;
    QSet<int> m_countryAsked;
    QSet<int> m_pingAsked;
    bool m_checking = false;
    qint64 m_sessionDown = 0;
    qint64 m_sessionUp = 0;
    QList<QPair<qint64, qint64>> m_rateHistory;
    QHash<int, UdpSupport> m_udp;
    // Server names of the chain's nodes looked up while connected -> their IP.
    QHash<QString, QString> m_resolved;
    QSet<QString> m_resolving;
    int m_udpChecking = -1;
};
