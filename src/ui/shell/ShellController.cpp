#include "include/ui/shell/ShellController.h"

#include <QCoreApplication>
#include <QHash>
#include <QHostAddress>
#include <QHostInfo>
#include <QLocale>
#include <QNetworkInterface>
#include <QPointer>
#include <QTimer>

#include "include/configs/SecureBootstrap.h"
#include "include/database/GroupsRepo.h"
#include "include/database/ProfilesRepo.h"
#include "include/engine/EngineEvents.h"
#include "include/engine/EngineHost.h"
#include "include/engine/connection/ConnectionManager.h"
#include "include/engine/services/GroupService.h"
#include "include/engine/services/SettingsService.h"
#include "include/engine/tests/TestRunner.h"
#include "include/global/Configs.hpp"
#include "include/global/CountryHelper.hpp"
#include "include/sys/KillSwitch.hpp"
#include "include/ui/mainwindow.h"
#include "include/global/Utils.hpp"
#include "include/ui/utils/GuiUtils.hpp"

namespace {
    constexpr int kShellPingIntervalMs = 30 * 1000;
    constexpr int kShellPingRetryMs = 10 * 1000;
    constexpr int kShellPingHistory = 40;
    // Failed pings in a row before the window says the chain is down.
    constexpr int kShellPingDownAfter = 2;

    // UDP results belong to an address, not to a profile id: an edited proxy is checked again.
    QString shellUdpKey(const std::shared_ptr<Configs::Profile> &profile) {
        if (profile == nullptr || profile->outbound == nullptr) return {};
        return profile->type + QLatin1Char('|') + profile->outbound->DisplayAddress();
    }
} // namespace

ShellController::ShellController(MainWindow *mainWindow, QObject *parent) : QObject(parent), m_mainWindow(mainWindow) {
    auto *connectionManager = Engine::host()->connection();
    connect(connectionManager, &Engine::ConnectionManager::connectionStateChanged, this,
            [this](Engine::ConnectionState state) { onConnectionStateChanged(state); });
    connect(connectionManager, &Engine::ConnectionManager::statusChanged, this, &ShellController::stateChanged);
    connect(connectionManager, &Engine::ConnectionManager::stopFinished, this, [this](int) { emit stateChanged(); });
    connect(connectionManager, &Engine::ConnectionManager::startFinished, this,
            [this](quint64, int, Engine::StartOutcome outcome, const QString &error) {
                switch (outcome) {
                    case Engine::StartOutcome::Started:
                        m_lastError.clear();
                        break;
                    case Engine::StartOutcome::Superseded:
                    case Engine::StartOutcome::Exiting:
                        break;
                    default:
                        m_lastError = error.trimmed().isEmpty() ? tr("The connection could not be started.") : error.trimmed();
                        break;
                }
                emit stateChanged();
            });
    connect(Sys::KillSwitch::instance(), &Sys::KillSwitch::stateChanged, this, &ShellController::stateChanged);

    // Test results and subscription refreshes can change many profiles in a row: one list refresh per burst.
    auto *listsDebounce = new QTimer(this);
    listsDebounce->setSingleShot(true);
    listsDebounce->setInterval(200);
    connect(listsDebounce, &QTimer::timeout, this, &ShellController::listsChanged);
    const auto scheduleLists = [listsDebounce] { listsDebounce->start(); };

    auto *events = Engine::EngineEvents::instance();
    connect(events, &Engine::EngineEvents::profilesChanged, this, [scheduleLists](const QList<int> &) { scheduleLists(); });
    connect(events, &Engine::EngineEvents::profilesRemoved, this, [scheduleLists](const QList<int> &) { scheduleLists(); });
    connect(events, &Engine::EngineEvents::groupsChanged, this, [scheduleLists] { scheduleLists(); });
    connect(events, &Engine::EngineEvents::groupOrderChanged, this, [scheduleLists](const QList<int> &) { scheduleLists(); });
    connect(events, &Engine::EngineEvents::subscriptionFinished, this, [scheduleLists](int, bool) { scheduleLists(); });
    connect(events, &Engine::EngineEvents::subscriptionGroupChanged, this,
            [scheduleLists](int, const QList<int> &) { scheduleLists(); });
    connect(events, &Engine::EngineEvents::subscriptionReplacedRunning, this, [this](int) { emit stateChanged(); });
    connect(events, &Engine::EngineEvents::settingsChanged, this, [this, scheduleLists](const QStringList &) {
        scheduleLists();
        emit stateChanged();
    });

    m_tick = new QTimer(this);
    m_tick->setInterval(1000);
    connect(m_tick, &QTimer::timeout, this, [this] {
        sampleRates();
        emit tick();
    });
    m_tick->start();

    m_pingTimer = new QTimer(this);
    m_pingTimer->setSingleShot(true);
    m_pingTimer->setInterval(kShellPingIntervalMs);
    connect(m_pingTimer, &QTimer::timeout, this, &ShellController::refreshChainLatency);

    const int last = connectionManager->resolveLastProfile();
    if (last >= 0 && last != landingProxyId()) {
        const auto profile = Configs::dataManager->profilesRepo->GetProfile(last);
        if (profile != nullptr && isVpnType(profile->type)) m_selectedVpn = last;
    }
    if (connectionManager->connectionState() == Engine::ConnectionState::Running) {
        m_session.start();
        QTimer::singleShot(1500, this, &ShellController::refreshChainLatency);
    }
}

void ShellController::onConnectionStateChanged(Engine::ConnectionState state) {
    if (state == Engine::ConnectionState::Running) {
        if (!m_session.isValid()) {
            m_session.start();
            m_chainLatency = 0;
            m_pingFailures = 0;
            m_latencyHistory.clear();
            m_sessionDown = 0;
            m_sessionUp = 0;
            m_rateHistory.clear();
            // First ping once the exit lookup is through, then the UDP check of a SOCKS5 proxy nobody checked yet.
            QTimer::singleShot(1500, this, &ShellController::refreshChainLatency);
            QTimer::singleShot(6000, this, [this] {
                const auto landing = landingProxy();
                if (landing != nullptr && udpSupport(landing->id) == UdpSupport::Unknown) checkUdp();
            });
        }
    } else {
        m_session.invalidate();
        m_pingTimer->stop();
        m_chainLatency = 0;
        m_pingFailures = 0;
        if (state == Engine::ConnectionState::Idle) m_rechecking = false;
    }
    if (state == Engine::ConnectionState::Connecting) m_lastError.clear();
    // Follow what actually runs, so the picker and the chain show it.
    if (const auto profile = running(); profile != nullptr && profile->id != landingProxyId() && isVpnType(profile->type)) {
        m_selectedVpn = profile->id;
    }
    emit stateChanged();
}

void ShellController::sampleRates() {
    if (status() != Status::Protected) return;
    const auto rates = liveRates();
    const qint64 down = rates.has_value() ? rates->proxyDown + rates->directDown : 0;
    const qint64 up = rates.has_value() ? rates->proxyUp + rates->directUp : 0;
    m_sessionDown += down;
    m_sessionUp += up;
    m_rateHistory.append({down, up});
    while (m_rateHistory.size() > kShellPingHistory) m_rateHistory.removeFirst();
}

void ShellController::checkProfiles(const QList<int> &profileIds, bool ping) {
    auto *tests = Engine::host()->tests();
    if (tests == nullptr) return;
    QList<int> needPing;
    QList<int> needCountry;
    for (const int id : profileIds) {
        const auto profile = Configs::dataManager->profilesRepo->GetProfile(id);
        if (profile == nullptr || profile->outbound == nullptr) continue;
        if (ping && !profile->HasLatencyResult() && !m_pingAsked.contains(id)) needPing << id;
        if (profile->test_country.trimmed().isEmpty() && !m_countryAsked.contains(id)) needCountry << id;
    }
    if ((needPing.isEmpty() && needCountry.isEmpty()) || m_checking) return;
    for (const int id : needPing) m_pingAsked.insert(id);
    for (const int id : needCountry) m_countryAsked.insert(id);
    m_checking = true;
    const QPointer<ShellController> self(this);
    // Both callbacks may run on a test thread, or at once when the runner refuses: always queued back here.
    const auto finish = [self] {
        if (self.isNull()) return;
        QMetaObject::invokeMethod(self.data(), [self] {
            if (self.isNull()) return;
            self->m_checking = false;
            emit self->listsChanged();
        }, Qt::QueuedConnection);
    };
    // The runner calls onFinished itself, also on a refusal: a refused batch is only forgotten so a later call asks again.
    const auto lookUpCountries = [self, needCountry, finish] {
        if (self.isNull()) return;
        QMetaObject::invokeMethod(self.data(), [self, needCountry, finish] {
            if (self.isNull()) return;
            auto *runner = Engine::host()->tests();
            if (needCountry.isEmpty() || runner == nullptr) {
                finish();
                return;
            }
            if (!runner->runIpTests(needCountry, finish, false)) {
                for (const int id : needCountry) self->m_countryAsked.remove(id);
            }
        }, Qt::QueuedConnection);
    };
    if (needPing.isEmpty()) {
        lookUpCountries();
    } else if (!tests->runUrlTests(needPing, lookUpCountries, false)) {
        for (const int id : needPing) m_pingAsked.remove(id);
    }
}

QString ShellController::rateText(qint64 bytesPerSecond) {
    if (bytesPerSecond < 1024) return QCoreApplication::translate("ShellController", "%1 B/s").arg(bytesPerSecond);
    if (bytesPerSecond < 1024 * 1024)
        return QCoreApplication::translate("ShellController", "%1 KB/s").arg(double(bytesPerSecond) / 1024.0, 0, 'f', bytesPerSecond < 10 * 1024 ? 1 : 0);
    return QCoreApplication::translate("ShellController", "%1 MB/s").arg(double(bytesPerSecond) / (1024.0 * 1024.0), 0, 'f', 1);
}

QString ShellController::bytesText(qint64 bytes) {
    if (bytes < 1024 * 1024) return QCoreApplication::translate("ShellController", "%1 KB").arg(bytes / 1024);
    if (bytes < 1024LL * 1024 * 1024) return QCoreApplication::translate("ShellController", "%1 MB").arg(bytes / (1024 * 1024));
    return QCoreApplication::translate("ShellController", "%1 GB").arg(double(bytes) / (1024.0 * 1024.0 * 1024.0), 0, 'f', 1);
}

QString ShellController::countryName(const QString &countryCode) {
    const QString code = countryCode.trimmed().toUpper();
    if (code.size() != 2) return {};
    if (Configs::dataManager->settingsRepo->language == 4) {
        static const QHash<QString, QString> russian{
            {"AE", "ОАЭ"}, {"AM", "Армения"}, {"AR", "Аргентина"}, {"AT", "Австрия"}, {"AU", "Австралия"}, {"AZ", "Азербайджан"},
            {"BE", "Бельгия"}, {"BG", "Болгария"}, {"BR", "Бразилия"}, {"BY", "Беларусь"}, {"CA", "Канада"}, {"CH", "Швейцария"},
            {"CL", "Чили"}, {"CN", "Китай"}, {"CO", "Колумбия"}, {"CY", "Кипр"}, {"CZ", "Чехия"}, {"DE", "Германия"}, {"DK", "Дания"},
            {"EE", "Эстония"}, {"EG", "Египет"}, {"ES", "Испания"}, {"FI", "Финляндия"}, {"FR", "Франция"}, {"GB", "Великобритания"},
            {"GE", "Грузия"}, {"GR", "Греция"}, {"HK", "Гонконг"}, {"HR", "Хорватия"}, {"HU", "Венгрия"}, {"ID", "Индонезия"},
            {"IE", "Ирландия"}, {"IL", "Израиль"}, {"IN", "Индия"}, {"IR", "Иран"}, {"IS", "Исландия"}, {"IT", "Италия"},
            {"JP", "Япония"}, {"KG", "Киргизия"}, {"KR", "Южная Корея"}, {"KZ", "Казахстан"}, {"LT", "Литва"}, {"LU", "Люксембург"},
            {"LV", "Латвия"}, {"MD", "Молдова"}, {"MX", "Мексика"}, {"MY", "Малайзия"}, {"NL", "Нидерланды"}, {"NO", "Норвегия"},
            {"NZ", "Новая Зеландия"}, {"PH", "Филиппины"}, {"PL", "Польша"}, {"PT", "Португалия"}, {"RO", "Румыния"}, {"RS", "Сербия"},
            {"RU", "Россия"}, {"SA", "Саудовская Аравия"}, {"SE", "Швеция"}, {"SG", "Сингапур"}, {"SI", "Словения"}, {"SK", "Словакия"},
            {"TH", "Таиланд"}, {"TR", "Турция"}, {"TW", "Тайвань"}, {"UA", "Украина"}, {"US", "США"}, {"UZ", "Узбекистан"},
            {"VN", "Вьетнам"}, {"ZA", "ЮАР"},
        };
        if (const auto it = russian.constFind(code); it != russian.constEnd()) return it.value();
    }
    const QString name = CountryCodeToName(code);
    if (!name.isEmpty()) return name;
    return QLocale::territoryToString(QLocale::codeToTerritory(code));
}

QString ShellController::profileDetails(const std::shared_ptr<Configs::Profile> &profile) {
    if (profile == nullptr || profile->outbound == nullptr) return {};
    QStringList parts{profileProtocol(profile)};
    if (!isProxyType(profile->type)) {
        const auto security = profile->outbound->GetSecurity();
        if (!security.transport.isEmpty()) {
            parts << security.transport;
        } else if (security.label == QObject::tr("Reality")) {
            parts << QStringLiteral("Reality");
        }
    }
    parts.removeAll(QString());
    parts.removeDuplicates();
    return parts.join(QStringLiteral(" · "));
}

QString ShellController::plainName(const std::shared_ptr<Configs::Profile> &profile) {
    if (profile == nullptr) return {};
    return profile->outbound != nullptr ? profile->outbound->DisplayName() : profile->name;
}

ShellController::Status ShellController::status() const {
    switch (Engine::host()->connection()->connectionState()) {
        case Engine::ConnectionState::Connecting:
            return Status::Connecting;
        case Engine::ConnectionState::Stopping:
            return Status::Disconnecting;
        case Engine::ConnectionState::Running:
            return Status::Protected;
        case Engine::ConnectionState::Idle:
            break;
    }
    auto *killSwitch = Sys::KillSwitch::instance();
    if (Sys::KillSwitch::Enabled() && killSwitch->state() == Sys::KillSwitch::State::Failed && !killSwitch->failedForIdentity()) {
        return Status::Failed;
    }
    if (Sys::KillSwitch::BlocksAppTraffic()) return Status::Blocked;
    return Status::Off;
}

bool ShellController::chainDown() const {
    return status() == Status::Protected && m_pingFailures >= kShellPingDownAfter;
}

QString ShellController::killSwitchProblem() const {
    auto *killSwitch = Sys::KillSwitch::instance();
    if (killSwitch->state() != Sys::KillSwitch::State::Failed) return {};
    return killSwitch->failureText();
}

std::shared_ptr<Configs::Profile> ShellController::running() const {
    return Engine::host()->connection()->runningSnapshot();
}

bool ShellController::proxyOnlyRunning() const {
    const auto profile = running();
    return profile != nullptr && profile->id == landingProxyId();
}

ShellController::RouteMode ShellController::routeMode() const {
    return static_cast<RouteMode>(qBound(0, Configs::dataManager->settingsRepo->secure_route_mode, 2));
}

ShellController::RouteMode ShellController::effectiveRouteMode() const {
    const auto profile = running();
    if (profile == nullptr) return routeMode();
    if (profile->id == landingProxyId()) return RouteMode::ProxyOnly;
    return routeMode() == RouteMode::VpnOnly ? RouteMode::VpnOnly : RouteMode::Chain;
}

bool ShellController::setRouteMode(RouteMode mode, QString *error) {
    if (mode == routeMode()) return true;
    const auto before = status();
    const bool connected = before == Status::Protected || before == Status::Connecting;
    Engine::SettingsService::ApplyResult result;
    const auto refusal = Engine::SettingsService::Update(
        [mode](Configs::SettingsValues &values) { values.secure_route_mode = static_cast<int>(mode); }, {.interactive = true}, &result);
    if (refusal) {
        if (error != nullptr) *error = SettingsApplyErrorText(*refusal);
        emit stateChanged();
        return false;
    }
    if (connected) {
        // Switch the running connection over; a mode whose server or proxy is missing restarts as it is and fails closed.
        const int target = targetProfileFor(mode);
        const auto profile = running();
        if (target >= 0 && (profile == nullptr || profile->id != target)) {
            startProfile(target);
        } else if (result.restartNeeded) {
            applyPendingRestart();
        }
    }
    emit stateChanged();
    return true;
}

QList<ShellController::ChainNode> ShellController::chainNodes() const {
    const RouteMode mode = routeMode();
    const int landing = landingProxy() != nullptr ? landingProxyId() : -1;
    QList<ChainNode> nodes;
    if (mode == RouteMode::ProxyOnly) {
        nodes.append({NodeKind::Proxy, landing});
        return nodes;
    }
    int first = selectedVpn();
    if (first < 0) {
        const auto servers = vpnProfiles();
        if (!servers.isEmpty()) first = servers.first()->id;
    }
    nodes.append({NodeKind::Vpn, first});
    const auto extras = Configs::SecureParseHopIds(Configs::dataManager->settingsRepo->secure_extra_vpn_ids).value_or(QList<int>{});
    for (const int id : extras) {
        const auto profile = Configs::dataManager->profilesRepo->GetProfile(id);
        const bool valid = profile != nullptr && profile->outbound != nullptr && isVpnType(profile->type);
        nodes.append({NodeKind::Vpn, valid ? id : -1});
    }
    if (mode == RouteMode::Chain) nodes.append({NodeKind::Proxy, landing});
    return nodes;
}

bool ShellController::chainNodesValid(const QList<ChainNode> &nodes) {
    if (nodes.isEmpty() || nodes.size() > kMaxChainNodes) return false;
    QSet<int> seen;
    for (int i = 0; i < nodes.size(); ++i) {
        const auto &node = nodes.at(i);
        if (node.profileId < 0 || seen.contains(node.profileId)) return false;
        if (node.kind == NodeKind::Proxy && i != nodes.size() - 1) return false;
        seen.insert(node.profileId);
    }
    return true;
}

QSet<int> ShellController::chainProfilesExcept(int index) const {
    QSet<int> ids;
    const auto nodes = chainNodes();
    for (int i = 0; i < nodes.size(); ++i) {
        if (i != index && nodes.at(i).profileId >= 0) ids.insert(nodes.at(i).profileId);
    }
    return ids;
}

bool ShellController::setChainNodes(const QList<ChainNode> &nodes, QString *error) {
    if (!chainNodesValid(nodes)) {
        if (error != nullptr) *error = tr("This chain is not possible: up to three nodes, and a proxy only at the end.");
        return false;
    }
    const bool hasProxy = nodes.last().kind == NodeKind::Proxy;
    RouteMode mode = RouteMode::VpnOnly;
    if (hasProxy) mode = nodes.size() == 1 ? RouteMode::ProxyOnly : RouteMode::Chain;
    QStringList extras;
    for (int i = 1; i < nodes.size(); ++i) {
        if (nodes.at(i).kind == NodeKind::Vpn) extras << QString::number(nodes.at(i).profileId);
    }
    const int landing = hasProxy ? nodes.last().profileId : -1;
    const auto before = status();
    const bool connected = before == Status::Protected || before == Status::Connecting;
    Engine::SettingsService::ApplyResult result;
    const auto refusal = Engine::SettingsService::Update(
        [mode, landing, extras](Configs::SettingsValues &values) {
            values.secure_route_mode = static_cast<int>(mode);
            if (landing >= 0) values.secure_landing_proxy_id = landing;
            values.secure_extra_vpn_ids = extras.join(QLatin1Char(','));
        },
        {.interactive = true}, &result);
    if (refusal) {
        if (error != nullptr) *error = SettingsApplyErrorText(*refusal);
        emit stateChanged();
        return false;
    }
    if (nodes.first().kind == NodeKind::Vpn) m_selectedVpn = nodes.first().profileId;
    if (connected) {
        // Move the running connection onto the new chain; the kill switch stays on throughout.
        const int target = nodes.first().profileId;
        const auto profile = running();
        if (profile == nullptr || profile->id != target) {
            startProfile(target);
        } else if (result.restartNeeded) {
            applyPendingRestart();
        }
    }
    emit stateChanged();
    return true;
}

int ShellController::landingProxyId() const {
    return Configs::dataManager->settingsRepo->secure_landing_proxy_id;
}

std::shared_ptr<Configs::Profile> ShellController::landingProxy() const {
    const int id = landingProxyId();
    if (id < 0) return nullptr;
    auto profile = Configs::dataManager->profilesRepo->GetProfile(id);
    if (profile == nullptr || profile->outbound == nullptr || !isProxyType(profile->type)) return nullptr;
    return profile;
}

int ShellController::selectedVpn() const {
    if (m_selectedVpn < 0) return -1;
    const auto profile = Configs::dataManager->profilesRepo->GetProfile(m_selectedVpn);
    if (profile == nullptr || profile->outbound == nullptr || !isVpnType(profile->type)) return -1;
    return m_selectedVpn;
}

std::shared_ptr<Configs::Profile> ShellController::selectedVpnProfile() const {
    const int id = selectedVpn();
    return id >= 0 ? Configs::dataManager->profilesRepo->GetProfile(id) : nullptr;
}

void ShellController::setSelectedVpn(int id) {
    if (id == m_selectedVpn) return;
    m_selectedVpn = id;
    const auto current = status();
    if ((current == Status::Protected || current == Status::Connecting) && effectiveRouteMode() != RouteMode::ProxyOnly && id >= 0) {
        // Already connected through another server: switch over.
        const auto profile = running();
        if (profile == nullptr || profile->id != id) startProfile(id);
    }
    emit stateChanged();
}

int ShellController::targetProfileFor(RouteMode mode) {
    if (mode == RouteMode::ProxyOnly) return landingProxy() != nullptr ? landingProxyId() : -1;
    int id = selectedVpn();
    if (id < 0) {
        const auto servers = vpnProfiles();
        if (servers.isEmpty()) return -1;
        id = servers.first()->id;
        m_selectedVpn = id;
    }
    return id;
}

QString ShellController::exitIp() const {
    const auto profile = running();
    return profile != nullptr ? profile->runningExitIp : QString();
}

QString ShellController::exitLocation() const {
    const auto profile = running();
    return profile != nullptr ? profile->runningCountryInfo : QString();
}

QString ShellController::vpnDialAddress(const std::shared_ptr<Configs::Profile> &profile) {
    if (profile == nullptr || profile->outbound == nullptr) return {};
    return Configs::SecureVpnDialAddress(profile);
}

QString ShellController::proxyAddress(const std::shared_ptr<Configs::Profile> &profile) {
    if (profile == nullptr || profile->outbound == nullptr) return {};
    return profile->outbound->DisplayAddress();
}

QString ShellController::nodeAddress(const std::shared_ptr<Configs::Profile> &profile) {
    if (profile == nullptr || profile->outbound == nullptr) return {};
    const bool proxy = isProxyType(profile->type);
    const QString configured = proxy ? proxyAddress(profile) : vpnDialAddress(profile);
    QString host = profile->outbound->GetAddress().trimmed();
    if (host.startsWith(QLatin1Char('[')) && host.endsWith(QLatin1Char(']'))) host = host.mid(1, host.size() - 2);
    if (host.isEmpty() || !QHostAddress(host).isNull()) return configured;
    // The first VPN is dialed at its cached IP.
    if (!proxy && configured != host) return configured;
    const QString port = proxy ? configured.section(QLatin1Char(':'), -1) : QString();
    if (const QString ip = m_resolved.value(host); !ip.isEmpty()) return proxy ? ip + QLatin1Char(':') + port : ip;
    if (status() == Status::Protected && !chainDown() && !m_resolving.contains(host)) {
        m_resolving.insert(host);
        QHostInfo::lookupHost(host, this, [this, host](const QHostInfo &info) {
            m_resolving.remove(host);
            QString found;
            for (const auto &address : info.addresses()) {
                if (address.protocol() == QAbstractSocket::IPv4Protocol) {
                    found = address.toString();
                    break;
                }
                if (found.isEmpty()) found = address.toString();
            }
            if (found.isEmpty()) return;
            m_resolved.insert(host, found);
            emit stateChanged();
        });
    }
    return configured;
}

QString ShellController::localAddress() {
    QString fallback;
    for (const auto &netInterface : QNetworkInterface::allInterfaces()) {
        const auto flags = netInterface.flags();
        if (!flags.testFlag(QNetworkInterface::IsUp) || !flags.testFlag(QNetworkInterface::IsRunning) ||
            flags.testFlag(QNetworkInterface::IsLoopBack)) {
            continue;
        }
        const auto type = netInterface.type();
        const bool physical = type == QNetworkInterface::Ethernet || type == QNetworkInterface::Wifi;
        for (const auto &entry : netInterface.addressEntries()) {
            const QHostAddress ip = entry.ip();
            if (ip.protocol() != QAbstractSocket::IPv4Protocol || ip.isLoopback() || ip.isLinkLocal()) continue;
            const bool lan = ip.isInSubnet(QHostAddress(QStringLiteral("192.168.0.0")), 16) ||
                             ip.isInSubnet(QHostAddress(QStringLiteral("10.0.0.0")), 8) ||
                             ip.isInSubnet(QHostAddress(QStringLiteral("172.16.0.0")), 12);
            if (!lan) continue;
            if (physical) return ip.toString();
            if (fallback.isEmpty()) fallback = ip.toString();
        }
    }
    return fallback;
}

void ShellController::refreshChainLatency() {
    if (m_pinging || status() != Status::Protected) return;
    auto *tests = Engine::host()->tests();
    if (tests == nullptr) return;
    m_pinging = true;
    const QPointer<ShellController> self(this);
    const bool started = tests->runCurrentLatency([self](int latencyMs, const QString &) {
        // Always queued, also for a refusal answered on this thread: that one is handled below.
        if (self.isNull()) return;
        QMetaObject::invokeMethod(self.data(), [self, latencyMs] {
            if (!self.isNull()) self->onLatency(latencyMs);
        }, Qt::QueuedConnection);
    });
    if (!started) {
        // Another test is running: try again a bit later.
        m_pinging = false;
        m_pingTimer->start(kShellPingRetryMs);
    }
}

void ShellController::recheckChain() {
    if (status() != Status::Protected || m_rechecking) return;
    m_rechecking = true;
    m_pingTimer->stop();
    emit stateChanged();
    // A ping already on its way answers the recheck too.
    if (!m_pinging) refreshChainLatency();
}

void ShellController::onLatency(int latencyMs) {
    if (!m_pinging) return;
    m_pinging = false;
    if (status() != Status::Protected) {
        m_rechecking = false;
        return;
    }
    if (m_rechecking) {
        m_rechecking = false;
        if (latencyMs <= 0) {
            // Still down: reconnect the same way. The kill switch keeps the network closed while it restarts.
            const auto profile = running();
            m_chainLatency = -1;
            if (profile != nullptr) {
                startProfile(profile->id);
                return;
            }
        }
    }
    if (latencyMs > 0) {
        m_chainLatency = latencyMs;
        m_pingFailures = 0;
    } else {
        m_chainLatency = -1;
        ++m_pingFailures;
    }
    m_latencyHistory.append(latencyMs > 0 ? latencyMs : -1);
    while (m_latencyHistory.size() > kShellPingHistory) m_latencyHistory.removeFirst();
    m_pingTimer->start(m_pingFailures > 0 ? kShellPingRetryMs : kShellPingIntervalMs);
    emit stateChanged();
}

ShellController::UdpSupport ShellController::udpSupport(int proxyProfileId) const {
    const auto profile = Configs::dataManager->profilesRepo->GetProfile(proxyProfileId);
    if (profile == nullptr || !isProxyType(profile->type)) return UdpSupport::Unknown;
    if (profile->type == QLatin1String("http")) return UdpSupport::NotSupported;
    if (proxyProfileId == m_udpChecking) return UdpSupport::Checking;
    const auto it = m_udp.constFind(proxyProfileId);
    if (it == m_udp.constEnd()) return UdpSupport::Unknown;
    return it.value();
}

bool ShellController::checkUdp() {
    const auto landing = landingProxy();
    if (landing == nullptr) return false;
    if (landing->type == QLatin1String("http")) {
        emit stateChanged();
        return true;
    }
    if (m_udpChecking >= 0) return true;
    if (status() != Status::Protected || effectiveRouteMode() == RouteMode::VpnOnly) {
        m_udp.insert(landing->id, UdpSupport::NeedsConnection);
        emit stateChanged();
        return false;
    }
    auto *tests = Engine::host()->tests();
    if (tests == nullptr) return false;
    const int id = landing->id;
    m_udpChecking = id;
    emit stateChanged();
    const QPointer<ShellController> self(this);
    const QString key = shellUdpKey(landing);
    const bool started = tests->runProxyUdpCheck([self, id, key](const Engine::TestRunner::UdpCheckResult &result) {
        const bool conclusive = result.conclusive;
        const bool supported = result.supported;
        if (self.isNull()) return;
        QMetaObject::invokeMethod(self.data(), [self, id, key, conclusive, supported] {
            if (self.isNull()) return;
            // The proxy was edited meanwhile: the answer is about the old address.
            if (shellUdpKey(Configs::dataManager->profilesRepo->GetProfile(id)) != key) {
                self->onUdpResult(id, false, false);
                return;
            }
            self->onUdpResult(id, conclusive, supported);
        }, Qt::QueuedConnection);
    });
    if (!started && m_udpChecking == id) onUdpResult(id, false, false);
    return true;
}

void ShellController::onUdpResult(int proxyId, bool conclusive, bool supported) {
    // A late answer to a check that was refused or superseded.
    if (m_udpChecking != proxyId) return;
    m_udpChecking = -1;
    if (conclusive) {
        m_udp.insert(proxyId, supported ? UdpSupport::Supported : UdpSupport::NotSupported);
    } else {
        m_udp.remove(proxyId);
    }
    emit stateChanged();
}

qint64 ShellController::sessionSeconds() const {
    return m_session.isValid() ? m_session.elapsed() / 1000 : 0;
}

std::optional<Engine::LiveRates> ShellController::liveRates() const {
    if (running() == nullptr) return std::nullopt;
    return Engine::host()->freshLiveRates(3000);
}

ShellController::ConnectBlocker ShellController::connectSelected() {
    // Every node needs its server or proxy; the connection starts the first node, the build adds the others.
    const auto nodes = chainNodes();
    for (const auto &node : nodes) {
        if (node.profileId < 0) return node.kind == NodeKind::Proxy ? ConnectBlocker::NeedProxy : ConnectBlocker::NeedVpn;
    }
    if (nodes.first().kind == NodeKind::Vpn) m_selectedVpn = nodes.first().profileId;
    return startProfile(nodes.first().profileId);
}

ShellController::ConnectBlocker ShellController::startProfile(int profileId) {
    const auto &settings = Configs::dataManager->settingsRepo;
    if (profileId < 0) return ConnectBlocker::NeedVpn;
    m_lastError.clear();
    // Secure chain mode runs only in Tun mode; turning it on may ask for administrator rights.
    if (settings->secure_chain_mode && !settings->spmode_vpn) {
        Engine::ModeChange change;
        change.restart = false;
        Engine::host()->connection()->setTun(true, change);
        if (!settings->spmode_vpn) {
            emit stateChanged();
            return ConnectBlocker::None;
        }
    }
    m_mainWindow->profile_start(profileId);
    emit stateChanged();
    return ConnectBlocker::None;
}

void ShellController::disconnectVpn() {
    m_lastError.clear();
    m_mainWindow->profile_disconnect();
    emit stateChanged();
}

ShellController::ConnectBlocker ShellController::toggleConnection() {
    switch (status()) {
        case Status::Protected:
        case Status::Connecting:
            disconnectVpn();
            return ConnectBlocker::None;
        case Status::Disconnecting:
            return ConnectBlocker::None;
        case Status::Off:
        case Status::Blocked:
        case Status::Failed:
            break;
    }
    return connectSelected();
}

bool ShellController::setLandingProxy(int profileId, QString *error) {
    const bool wasProxyOnly = proxyOnlyRunning();
    Engine::SettingsService::ApplyResult result;
    const auto refusal = Engine::SettingsService::Update(
        [profileId](Configs::SettingsValues &values) { values.secure_landing_proxy_id = profileId; }, {.interactive = true}, &result);
    if (refusal) {
        if (error != nullptr) *error = SettingsApplyErrorText(*refusal);
        return false;
    }
    if (wasProxyOnly && profileId >= 0) {
        // The old proxy ran on its own: run the new one the same way.
        m_mainWindow->profile_start(profileId);
    } else if (result.restartNeeded) {
        applyPendingRestart();
    }
    emit stateChanged();
    return true;
}

void ShellController::applyPendingRestart() {
    auto *connectionManager = Engine::host()->connection();
    if (connectionManager->runningSnapshot() == nullptr) return;
    connectionManager->applyPendingRestart();
}

void ShellController::showClassicView() {
    m_mainWindow->showClassicView();
}

bool ShellController::isProxyType(const QString &type) {
    return type == QLatin1String("http") || type == QLatin1String("socks");
}

bool ShellController::isVpnType(const QString &type) {
    // Secure chain mode refuses selectors, direct and extra-core profiles as the VPN hop (generate_plan.cpp).
    return !type.isEmpty() && !isProxyType(type) && type != QLatin1String("direct") && type != QLatin1String("autoselector") &&
           type != QLatin1String("extracore");
}

namespace {
    QList<std::shared_ptr<Configs::Profile>> shellProfilesWhere(bool (*accept)(const QString &type)) {
        QList<std::shared_ptr<Configs::Profile>> out;
        const auto *data = Configs::dataManager;
        for (const int gid : data->groupsRepo->GetGroupsTabOrder()) {
            const auto group = data->groupsRepo->GetGroup(gid);
            if (group == nullptr || group->archive) continue;
            for (const auto &profile : data->profilesRepo->GetProfileBatch(group->DisplayedProfiles())) {
                if (profile != nullptr && profile->outbound != nullptr && accept(profile->type)) out << profile;
            }
        }
        return out;
    }
} // namespace

QList<std::shared_ptr<Configs::Profile>> ShellController::vpnProfiles() {
    return shellProfilesWhere(&ShellController::isVpnType);
}

QList<std::shared_ptr<Configs::Profile>> ShellController::proxyProfiles() {
    return shellProfilesWhere(&ShellController::isProxyType);
}

QString ShellController::profileTitle(const std::shared_ptr<Configs::Profile> &profile) {
    if (profile == nullptr) return {};
    QString title = profile->outbound != nullptr ? profile->outbound->DisplayName() : profile->name;
    if (!profile->test_country.isEmpty()) {
        const QString flag = CountryCodeToFlag(profile->test_country);
        if (!flag.isEmpty() && !title.contains(flag)) title = flag + QLatin1Char(' ') + title;
    }
    return title;
}

QString ShellController::profileProtocol(const std::shared_ptr<Configs::Profile> &profile) {
    if (profile == nullptr || profile->outbound == nullptr) return {};
    if (profile->type == QLatin1String("socks")) return QStringLiteral("SOCKS5");
    if (profile->type == QLatin1String("http")) return QStringLiteral("HTTP");
    return profile->outbound->DisplayType();
}

int ShellController::localGroupId(QString *error) {
    const auto *data = Configs::dataManager;
    for (const int gid : data->groupsRepo->GetGroupsTabOrder()) {
        const auto group = data->groupsRepo->GetGroup(gid);
        if (group != nullptr && !group->archive && group->url.isEmpty()) return gid;
    }
    Engine::GroupService::NewGroup spec;
    spec.name = tr("My servers");
    int gid = -1;
    if (const auto refusal = Engine::GroupService::Add(spec, &gid)) {
        if (error != nullptr) *error = refusal->message;
        return -1;
    }
    return gid;
}

QString ShellController::groupName(int groupId) {
    const auto group = Configs::dataManager->groupsRepo->GetGroup(groupId);
    return group != nullptr ? group->name : QString();
}

bool ShellController::isSubscriptionGroup(int groupId) {
    const auto group = Configs::dataManager->groupsRepo->GetGroup(groupId);
    return group != nullptr && !group->url.isEmpty();
}
