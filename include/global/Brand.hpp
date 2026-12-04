#pragma once

// Product identity.
#define BRAND_NAME "Node Proxy Client"
#define BRAND_EXE "NodeProxyClient"
#define BRAND_CORE_EXE "NodeProxyCore"
#define BRAND_ID "nodeproxy"
#define BRAND_COMPANY "Node Proxy"
#define BRAND_COPYRIGHT "Node Proxy. Based on Throne (GPL-3.0)"
#define BRAND_WEBSITE "https://node-proxy.com"
#define BRAND_PROXY_SHOP_URL "https://node-proxy.com"
#define BRAND_UPDATE_REPO ""
#define BRAND_SOURCE_URL "https://github.com/throneproj/Throne"
#define BRAND_VPN_SHOP_URL ""

#include <QString>
#include <QUrl>
#include <QUrlQuery>

namespace Brand {
    inline QString name() { return QStringLiteral(BRAND_NAME); }
    inline QString exeName() { return QStringLiteral(BRAND_EXE); }
    inline QString coreExeName() { return QStringLiteral(BRAND_CORE_EXE); }
    // Lower-case machine id for pipes, interface names, URL schemes and firewall objects.
    inline QString id() { return QStringLiteral(BRAND_ID); }
    inline QString company() { return QStringLiteral(BRAND_COMPANY); }
    inline QString website() { return QStringLiteral(BRAND_WEBSITE); }
    inline QString sourceUrl() { return QStringLiteral(BRAND_SOURCE_URL); }
    // "owner/repo" for release checks; empty when this build has no update channel.
    inline QString updateRepo() { return QStringLiteral(BRAND_UPDATE_REPO); }
    inline bool hasUpdateChannel() { return !updateRepo().isEmpty(); }

    // Where the app sends users who need a proxy, tagged with the screen that showed the link.
    // placement: short ascii tag such as "onboarding", "empty-proxies", "proxy-error", "home-banner", "about".
    inline QString proxyShopUrl(const QString &placement) {
        QUrl url(QStringLiteral(BRAND_PROXY_SHOP_URL));
        QUrlQuery query(url);
        query.addQueryItem(QStringLiteral("utm_source"), id() + QStringLiteral("-app"));
        query.addQueryItem(QStringLiteral("utm_medium"), QStringLiteral("app"));
        query.addQueryItem(QStringLiteral("utm_campaign"), placement);
        url.setQuery(query);
        return url.toString(QUrl::FullyEncoded);
    }

    // Recommended VPN service for users without their own server; empty until one is chosen.
    inline QString vpnShopUrl() { return QStringLiteral(BRAND_VPN_SHOP_URL); }
    inline bool hasVpnRecommendation() { return !vpnShopUrl().isEmpty(); }
} // namespace Brand

// Compile-time variants for places that need a literal.
#define BRAND_TUN_NAME BRAND_ID "-tun"
#define BRAND_BRIDGE_NAME BRAND_ID "-br"
