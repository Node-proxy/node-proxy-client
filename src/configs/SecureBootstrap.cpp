#include "include/configs/SecureBootstrap.h"

#include "include/api/RPC.h"
#include "include/configs/DnsAddress.h"
#include "include/configs/EndpointOverride.h"
#include "include/database/GroupsRepo.h"
#include "include/database/ProfilesRepo.h"
#include "include/global/Configs.hpp"

#include <QHash>
#include <QHostAddress>
#include <QHostInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QObject>

namespace Configs
{
    namespace {
        QMutex secureCacheMutex;
        QHash<QString, QString> secureCache;
        bool secureCacheLoaded = false;

        QString secureCacheKey(const QString &host) { return host.trimmed().toLower(); }

        // secureCacheMutex held.
        void secureLoadCacheLocked() {
            if (secureCacheLoaded) return;
            secureCacheLoaded = true;
            const auto stored = QString2QJsonObject(dataManager->settingsRepo->secure_bootstrap_cache);
            for (auto it = stored.constBegin(); it != stored.constEnd(); ++it) {
                const auto address = it.value().toString().trimmed();
                if (IsIpAddress(address)) secureCache.insert(secureCacheKey(it.key()), address);
            }
        }

        void secureStoreCache(const QString &host, const QString &address) {
            QJsonObject stored;
            {
                QMutexLocker locker(&secureCacheMutex);
                secureLoadCacheLocked();
                secureCache.insert(secureCacheKey(host), address);
                for (auto it = secureCache.cbegin(); it != secureCache.cend(); ++it) stored[it.key()] = it.value();
            }
            const auto text = QJsonObject2QString(stored, true);
            // SettingsRepo::Save() runs on the main thread only.
            runOnUiThread([text] {
                auto &settings = *dataManager->settingsRepo;
                settings.secure_bootstrap_cache = text;
                settings.Save();
            });
        }

        // An IPv4 answer first: the Tun may carry no IPv6, and the direct hop must be dialable on any network.
        QString securePickAddress(const QStringList &addresses) {
            for (const auto &address : addresses) {
                if (IsIpAddressV4(address)) return address;
            }
            for (const auto &address : addresses) {
                if (IsIpAddress(address)) return address;
            }
            return {};
        }

        // Spec 3.7 step 3: DoH to each configured resolver in turn, dialed directly by the core's dns-direct.
        QString secureResolveViaDoh(const QString &host) {
            if (API::defaultClient == nullptr) return {};
            for (const auto &doh : SecureDohServers()) {
                DnsAddress parsed;
                if (!ParseDnsAddress(doh, &parsed)) continue;
                QJsonObject server{
                    {"type", parsed.type},
                    {"tag", "dns-direct"},
                    {"server", parsed.server},
                };
                if (parsed.port > 0) server["server_port"] = parsed.port;
                if (!parsed.path.isEmpty()) server["path"] = parsed.path;
                const QJsonObject probe{
                    {"log", QJsonObject{{"level", "warn"}}},
                    {"dns", QJsonObject{{"servers", QJsonArray{server}}}},
                    {"outbounds", QJsonArray{QJsonObject{{"type", "direct"}, {"tag", "direct"}}}},
                };
                bool rpcOK = false;
                QString coreError;
                // A running box answers from its own dns-direct instead, which secure mode also builds from these resolvers.
                const auto reply = API::defaultClient->ResolveDomains(&rpcOK, QStringList{host}, QJsonObject2QString(probe, true), &coreError);
                if (!rpcOK) {
                    MW_show_log(QObject::tr("[Secure mode] DoH lookup of %1 via %2 failed: %3")
                                    .arg(host, doh, coreError.isEmpty() ? QObject::tr("the core did not answer") : coreError));
                    continue;
                }
                QStringList addresses;
                for (const auto &result : reply.results) {
                    for (const auto &address : result.addresses) addresses << QString::fromStdString(address);
                }
                if (const auto address = securePickAddress(addresses); !address.isEmpty()) return address;
                MW_show_log(QObject::tr("[Secure mode] DoH lookup of %1 via %2 returned no address").arg(host, doh));
            }
            return {};
        }

        // Spec 3.7 step 4: the system resolver, for the VPN server's name only.
        QString secureResolveViaSystem(const QString &host) {
            const auto info = QHostInfo::fromName(host);
            if (info.error() != QHostInfo::NoError) {
                MW_show_log(QObject::tr("[Secure mode] System DNS lookup of %1 failed: %2").arg(host, info.errorString()));
                return {};
            }
            QStringList addresses;
            for (const auto &address : info.addresses()) {
                auto plain = address;
                plain.setScopeId({});
                addresses << plain.toString();
            }
            return securePickAddress(addresses);
        }
    } // namespace

    bool SecureVpnOnly(const std::shared_ptr<Profile> &ent) {
        const auto &settings = dataManager->settingsRepo;
        if (!settings->secure_chain_mode || settings->secure_route_mode != SecureRouteMode::VpnOnly || ent == nullptr) return false;
        return ent->id != settings->secure_landing_proxy_id;
    }

    std::optional<QList<int>> SecureParseHopIds(const QString &text) {
        QList<int> ids;
        for (const auto &part : text.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
            bool ok = false;
            const int id = part.trimmed().toInt(&ok);
            if (!ok || id < 0) return std::nullopt;
            ids << id;
        }
        if (ids.size() > 2) return std::nullopt;
        return ids;
    }

    QList<int> SecureExtraVpnIds(const std::shared_ptr<Profile> &ent) {
        const auto &settings = dataManager->settingsRepo;
        if (!settings->secure_chain_mode || ent == nullptr || ent->id == settings->secure_landing_proxy_id) return {};
        return SecureParseHopIds(settings->secure_extra_vpn_ids).value_or(QList<int>{});
    }

    QStringList SecureDohServers() {
        auto servers = SplitDnsAddresses(dataManager->settingsRepo->secure_doh_servers);
        if (servers.isEmpty()) servers = SplitDnsAddresses(kSecureDefaultDohServers);
        return servers;
    }

    QString SecureDohServersProblem(const QString &text) {
        const auto servers = SplitDnsAddresses(text);
        if (servers.isEmpty()) return QObject::tr("No DoH server is set.");
        static const QStringList tcpTypes = {"https", "tls", "tcp"};
        for (const auto &address : servers) {
            DnsAddress parsed;
            QString why;
            if (!ParseDnsAddress(address, &parsed, &why)) return QObject::tr("\"%1\": %2").arg(address, why);
            // UDP and QUIC cannot cross an HTTP proxy, nor a SOCKS5 one without UDP ASSOCIATE.
            if (!tcpTypes.contains(parsed.type))
                return QObject::tr("\"%1\" must be an https://, tls:// or tcp:// address.").arg(address);
            // A host name would itself need a lookup outside the chain.
            if (!IsIpAddress(parsed.server))
                return QObject::tr("\"%1\" must name its server by IP address.").arg(address);
        }
        return {};
    }

    int SecureDirectHopId(const std::shared_ptr<Profile> &ent) {
        if (ent == nullptr) return -1;
        if (const auto group = dataManager->groupsRepo->GetGroup(ent->gid); group != nullptr && group->front_proxy_id >= 0)
            return group->front_proxy_id;
        if (ent->type == "chain") {
            const auto *chain = ent->Chain();
            // The stored list runs from the first hop dialed to the exit; the build reverses it.
            if (chain == nullptr || chain->list.isEmpty()) return -1;
            return chain->list.first();
        }
        return ent->id;
    }

    QString SecureDialHost(const std::shared_ptr<Profile> &hop) {
        if (hop == nullptr || hop->outbound == nullptr) return {};
        if (hop->endpoint.mode == EndpointSource::Mode::IpList) return {};
        auto host = hop->outbound->GetAddress().trimmed();
        UnwrapIPV6Host(host);
        return host;
    }

    QString SecureBootstrapCached(const QString &host) {
        if (host.isEmpty()) return {};
        QMutexLocker locker(&secureCacheMutex);
        secureLoadCacheLocked();
        return secureCache.value(secureCacheKey(host));
    }

    QString SecureVpnDialAddress(const std::shared_ptr<Profile> &ent) {
        const int hopId = SecureDirectHopId(ent);
        if (hopId < 0) return {};
        const auto hop = dataManager->profilesRepo->GetProfile(hopId);
        if (hop == nullptr || hop->outbound == nullptr) return {};
        if (hop->endpoint.mode == EndpointSource::Mode::IpList) return ResolveEndpointSource(hop->endpoint).address;
        const auto host = SecureDialHost(hop);
        if (host.isEmpty() || IsIpAddress(host)) return host;
        const auto cached = SecureBootstrapCached(host);
        return cached.isEmpty() ? host : cached;
    }

    QString SecureLandingProxyHost(const std::shared_ptr<Profile> &ent) {
        const auto &settings = dataManager->settingsRepo;
        if (!settings->secure_chain_mode || ent == nullptr || settings->secure_landing_proxy_id < 0 || SecureVpnOnly(ent)) return {};
        const auto landing = dataManager->profilesRepo->GetProfile(settings->secure_landing_proxy_id);
        if (landing == nullptr || landing->outbound == nullptr) return {};
        auto host = landing->outbound->GetAddress().trimmed();
        UnwrapIPV6Host(host);
        return host;
    }

    void SecureBootstrapPrepare(const std::shared_ptr<Profile> &ent) {
        if (!dataManager->settingsRepo->secure_chain_mode || ent == nullptr) return;
        const int hopId = SecureDirectHopId(ent);
        if (hopId < 0) return;
        const auto host = SecureDialHost(dataManager->profilesRepo->GetProfile(hopId));
        // Spec 3.7 steps 1-2: an IP needs no DNS, and a cached name is dialed by its cached IP.
        if (host.isEmpty() || IsIpAddress(host) || !SecureBootstrapCached(host).isEmpty()) return;
        auto address = secureResolveViaDoh(host);
        if (address.isEmpty()) address = secureResolveViaSystem(host);
        if (address.isEmpty()) {
            // The build then leaves the name to route.default_domain_resolver, i.e. the same DoH servers dialed directly.
            MW_show_log(QObject::tr("[Secure mode] Could not resolve the VPN server %1 before connecting").arg(host));
            return;
        }
        MW_show_log(QObject::tr("[Secure mode] Resolved the VPN server %1 to %2 and cached it").arg(host, address));
        secureStoreCache(host, address);
    }
}
