#pragma once
#include <QString>
#include <QList>
#include <QStringList>

#include <memory>
#include <optional>

#include "include/database/entities/Profile.h"

// Secure chain mode helpers: the DoH server list and the bootstrap of the VPN server's host name.
namespace Configs
{
    // Values of the secure_route_mode setting.
    namespace SecureRouteMode {
        // Device -> VPN hop(s) -> landing proxy -> internet.
        constexpr int VpnAndProxy = 0;
        // Device -> VPN hop(s) -> internet; the landing proxy is not used (spec 3.1b).
        constexpr int VpnOnly = 1;
        // Device -> landing proxy -> internet; the shell starts the landing proxy profile itself (spec 3.1a).
        constexpr int ProxyOnly = 2;
    }

    // Secure chain mode is on and starting `ent` puts no landing proxy behind it: VPN-only mode with a profile other than
    // the landing proxy. Starting the landing proxy itself is proxy-only in every mode. Any thread.
    bool SecureVpnOnly(const std::shared_ptr<Profile> &ent);

    // The secure_extra_vpn_ids text as ids; nullopt when it is not up to two comma-separated non-negative ids. Any thread.
    std::optional<QList<int>> SecureParseHopIds(const QString &text);

    // The VPN profiles that follow `ent` in the chain (secure_extra_vpn_ids), in order; empty when secure chain mode is off or
    // `ent` is the landing proxy (proxy-only). Any thread.
    QList<int> SecureExtraVpnIds(const std::shared_ptr<Profile> &ent);

    // The DoH servers from settings, or the built-in default when the setting is blank.
    QStringList SecureDohServers();

    // Empty when every address is a DoH/DoT/TCP DNS server given by IP; otherwise why not.
    QString SecureDohServersProblem(const QString &text);

    // The hop of `ent` the device dials directly: its group's front proxy, else a chain's first hop, else the profile itself; -1 when none.
    int SecureDirectHopId(const std::shared_ptr<Profile> &ent);

    // The host name `hop` dials, unwrapped; empty when it dials an IP list entry or has no address.
    QString SecureDialHost(const std::shared_ptr<Profile> &hop);

    // The cached IP for `host`, or empty. Any thread.
    QString SecureBootstrapCached(const QString &host);

    // What the device dials for `ent` in secure chain mode (the VPN server, or the proxy in proxy-only mode): an IP
    // literal, the IP list's current address, the host name's cached bootstrap IP, else the host name itself; empty when
    // there is no directly dialed hop. A group front proxy, when set, is what is dialed. Reads only, any thread.
    QString SecureVpnDialAddress(const std::shared_ptr<Profile> &ent);

    // The landing proxy's host as configured (a name stays a name: the VPN server resolves it), for a connection that
    // starts `ent`; empty when secure chain mode is off, in VPN-only mode, or with no valid landing proxy. Any thread.
    QString SecureLandingProxyHost(const std::shared_ptr<Profile> &ent);

    // Blocking, never on the UI thread: when secure chain mode is on and the directly dialed hop of `ent` has an uncached host
    // name, resolves it over direct DoH (through the core), else through the system resolver, and caches the result.
    void SecureBootstrapPrepare(const std::shared_ptr<Profile> &ent);
}
