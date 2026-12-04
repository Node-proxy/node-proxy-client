#include "include/ui/shell/ShellConnectPanel.h"

#include <QDesktopServices>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include "include/database/ProfilesRepo.h"
#include "include/database/entities/Profile.h"
#include "include/global/Brand.hpp"
#include "include/global/Configs.hpp"
#include "include/sys/KillSwitch.hpp"
#include "include/ui/shell/ShellController.h"
#include "include/ui/shell/ShellDialogs.h"
#include "include/ui/shell/ShellWidgets.h"

namespace {
    QPushButton *shellPanelLink(const QString &text, QWidget *parent) {
        auto *link = new QPushButton(text, parent);
        ShellSetRole(link, "link");
        ShellNoFocus(link);
        link->setCursor(Qt::PointingHandCursor);
        link->setFlat(true);
        return link;
    }

    QLabel *shellPanelLabel(QWidget *parent, int px, bool bold, const char *role = nullptr) {
        auto *label = new QLabel(parent);
        label->setAlignment(Qt::AlignCenter);
        label->setWordWrap(true);
        label->setTextFormat(Qt::PlainText);
        label->setTextInteractionFlags(Qt::NoTextInteraction);
        if (role != nullptr) ShellSetRole(label, role);
        ShellSetFontPx(label, px, bold);
        return label;
    }

    // The host of an address shown under a chain node: "host:port" loses the port.
    QToolButton *shellCornerButton(QWidget *parent) {
        auto *button = new QToolButton(parent);
        ShellSetRole(button, "icon");
        ShellNoFocus(button);
        button->setIconSize(QSize(20, 20));
        button->setFixedSize(36, 36);
        button->setCursor(Qt::PointingHandCursor);
        button->setAutoRaise(true);
        return button;
    }

    QString shellHostOnly(const QString &address) {
        if (address.startsWith(QLatin1Char('['))) {
            const auto end = address.indexOf(QLatin1Char(']'));
            return end > 0 ? address.mid(1, end - 1) : address;
        }
        if (address.count(QLatin1Char(':')) == 1) return address.section(QLatin1Char(':'), 0, 0);
        return address;
    }
} // namespace

ShellConnectPanel::ShellConnectPanel(ShellController *controller, QWidget *parent)
    : QWidget(parent), m_controller(controller), m_palette(ShellPalette::current()) {
    setObjectName(QStringLiteral("ShellPage"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(6);

    // Settings, route mode, expanded view.
    auto *topRow = new QHBoxLayout;
    topRow->setSpacing(6);
    m_settingsButton = shellCornerButton(this);
    m_settingsButton->setToolTip(tr("Settings"));
    m_settingsButton->setAccessibleName(tr("Settings"));
    connect(m_settingsButton, &QToolButton::clicked, this, &ShellConnectPanel::settingsRequested);
    m_mode = new ShellSegmented({tr("VPN + proxy"), tr("VPN only"), tr("Proxy only")}, this);
    connect(m_mode, &ShellSegmented::activated, this, &ShellConnectPanel::onModeChosen);
    m_expandButton = shellCornerButton(this);
    m_expandButton->setToolTip(tr("Expanded view"));
    m_expandButton->setAccessibleName(tr("Expanded view"));
    connect(m_expandButton, &QToolButton::clicked, this, &ShellConnectPanel::expandRequested);
    topRow->addWidget(m_settingsButton);
    topRow->addWidget(m_mode, 1);
    topRow->addWidget(m_expandButton);
    layout->addLayout(topRow);
    // A dark amber on a frosted pill: plain orange is hard to read on the light gradient.
    m_modeNote = shellPanelLabel(this, 12, true, "notice");
    layout->addWidget(m_modeNote);
    // The button sits a little lower, in the room the old status explanation took.
    layout->addSpacing(12);

    // Button and status.
    m_button = new ShellConnectButton(150, this);
    connect(m_button, &QAbstractButton::clicked, this, &ShellConnectPanel::onConnectClicked);
    auto *buttonRow = new QHBoxLayout;
    buttonRow->addStretch(1);
    buttonRow->addWidget(m_button);
    buttonRow->addStretch(1);
    layout->addLayout(buttonRow);

    m_statusTitle = shellPanelLabel(this, 20, true);
    m_statusTitle->setFixedHeight(28);
    layout->addWidget(m_statusTitle);
    // Only for what needs attention (errors, a missing VPN or proxy); hidden while all is well.
    m_statusDetail = shellPanelLabel(this, 13, false, "secondary");
    m_statusDetail->setMaximumHeight(34);
    m_statusDetail->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
    layout->addWidget(m_statusDetail);

    // One line under the status: where sites see you and the exit address, or what to do after a failure.
    auto *metaRow = new QWidget(this);
    metaRow->setFixedHeight(30);
    auto *metaLayout = new QHBoxLayout(metaRow);
    metaLayout->setContentsMargins(0, 0, 0, 0);
    metaLayout->setSpacing(12);
    m_meta = shellPanelLabel(metaRow, 12, true, "secondary");
    m_meta->setWordWrap(false);
    m_unblock = shellPanelLink(tr("Unblock the internet"), metaRow);
    connect(m_unblock, &QPushButton::clicked, this, &ShellConnectPanel::requestStop);
    // After a failure the big button checks again; turning the protection off is this separate, confirmed step.
    m_stop = new QPushButton(tr("Turn protection off"), metaRow);
    ShellSetRole(m_stop, "stop");
    ShellNoFocus(m_stop);
    m_stop->setCursor(Qt::PointingHandCursor);
    connect(m_stop, &QPushButton::clicked, this, &ShellConnectPanel::requestStop);
    m_proxyHelp = shellPanelLink(tr("Need a working proxy?"), metaRow);
    connect(m_proxyHelp, &QPushButton::clicked, this, [] {
        QDesktopServices::openUrl(QUrl(Brand::proxyShopUrl(QStringLiteral("proxy-error"))));
    });
    metaLayout->addStretch(1);
    metaLayout->addWidget(m_meta);
    metaLayout->addWidget(m_unblock);
    metaLayout->addWidget(m_stop);
    metaLayout->addWidget(m_proxyHelp);
    metaLayout->addStretch(1);
    layout->addWidget(metaRow);

    m_chain = new ShellChainView(this);
    connect(m_chain, &ShellChainView::nodeClicked, this, [this](int index) {
        // Nodes: You, [VPN], [Proxy], Internet.
        const auto mode = m_controller->routeMode();
        const bool hasVpn = mode != ShellController::RouteMode::ProxyOnly;
        if (hasVpn && index == 1) {
            openServerPicker();
        } else if (mode != ShellController::RouteMode::VpnOnly && index == (hasVpn ? 2 : 1)) {
            openProxyPicker();
        }
    });
    layout->addWidget(m_chain);

    // Ping, download, upload.
    m_metrics = new QFrame(this);
    ShellSetRole(m_metrics, "card");
    m_metrics->setFixedHeight(58);
    {
        auto *row = new QHBoxLayout(m_metrics);
        row->setContentsMargins(14, 8, 14, 8);
        row->setSpacing(12);
        const auto addCell = [this, row](const QString &caption, QLabel **value, bool last) {
            auto *cell = new QVBoxLayout;
            cell->setSpacing(1);
            auto *label = new QLabel(caption, m_metrics);
            ShellSetRole(label, "secondary");
            ShellSetFontPx(label, 11);
            *value = new QLabel(QStringLiteral("—"), m_metrics);
            ShellSetFontPx(*value, 15, true);
            cell->addWidget(label);
            cell->addWidget(*value);
            row->addLayout(cell, 1);
            if (!last) {
                auto *line = new QFrame(m_metrics);
                ShellSetRole(line, "divider");
                line->setFixedWidth(1);
                row->addWidget(line);
            }
        };
        addCell(tr("Ping"), &m_pingValue, false);
        addCell(tr("Download"), &m_downValue, false);
        addCell(tr("Upload"), &m_upValue, true);
    }
    layout->addWidget(m_metrics);
    connect(m_controller, &ShellController::tick, this, &ShellConnectPanel::refreshMetrics);

    // VPN server and proxy: one card, a row each.
    m_hops = new QFrame(this);
    ShellSetRole(m_hops, "card");
    auto *hopsLayout = new QVBoxLayout(m_hops);
    hopsLayout->setContentsMargins(0, 2, 0, 2);
    hopsLayout->setSpacing(0);
    m_vpnRow = new ShellRowCard(m_hops);
    m_vpnRow->setFlat(true);
    connect(m_vpnRow, &QAbstractButton::clicked, this, [this] {
        if (ShellController::vpnProfiles().isEmpty()) {
            openAddVpnDialog();
        } else {
            openServerPicker();
        }
    });
    hopsLayout->addWidget(m_vpnRow);
    m_hopsDivider = new QFrame(m_hops);
    ShellSetRole(m_hopsDivider, "divider");
    m_hopsDivider->setFixedHeight(1);
    {
        auto *dividerRow = new QHBoxLayout;
        dividerRow->setContentsMargins(14, 0, 14, 0);
        dividerRow->addWidget(m_hopsDivider);
        hopsLayout->addLayout(dividerRow);
    }
    m_proxyRow = new ShellRowCard(m_hops);
    m_proxyRow->setFlat(true);
    connect(m_proxyRow, &QAbstractButton::clicked, this, [this] {
        if (ShellController::proxyProfiles().isEmpty()) {
            openProxyDialog(-1);
        } else {
            openProxyPicker();
        }
    });
    hopsLayout->addWidget(m_proxyRow);
    layout->addWidget(m_hops);

    // Node Proxy banner.
    m_banner = new QFrame(this);
    ShellSetRole(m_banner, "banner");
    m_banner->setFixedHeight(46);
    {
        auto *row = new QHBoxLayout(m_banner);
        row->setContentsMargins(14, 6, 8, 6);
        auto *text = new QLabel(tr("Need a reliable proxy?"), m_banner);
        ShellSetFontPx(text, 13, true);
        auto *go = new QPushButton(Brand::company(), m_banner);
        ShellSetRole(go, "dark");
        ShellNoFocus(go);
        go->setCursor(Qt::PointingHandCursor);
        connect(go, &QPushButton::clicked, this, [] {
            QDesktopServices::openUrl(QUrl(Brand::proxyShopUrl(QStringLiteral("home-banner"))));
        });
        row->addWidget(text, 1);
        row->addWidget(go);
    }
    // The Node Proxy offer stays at the bottom of the window.
    layout->addStretch(1);
    layout->addWidget(m_banner);

    connect(m_controller, &ShellController::stateChanged, this, &ShellConnectPanel::refreshState);
    connect(m_controller, &ShellController::listsChanged, this, &ShellConnectPanel::refreshState);

    setShellPalette(m_palette);
    m_mode->setCurrentIndex(static_cast<int>(m_controller->routeMode()), false);
    refreshState();
}

void ShellConnectPanel::setShellPalette(const ShellPalette &palette) {
    m_palette = palette;
    m_mode->setShellPalette(palette);
    m_button->setShellPalette(palette);
    m_chain->setShellPalette(palette);
    m_vpnRow->setShellPalette(palette);
    m_proxyRow->setShellPalette(palette);
    m_settingsButton->setIcon(ShellGlyphIcon(ShellGlyph::Settings, palette.text, palette.brand, 20));
    m_expandButton->setIcon(ShellGlyphIcon(ShellGlyph::Menu, palette.text, palette.brand, 20));
    refreshState();
}

void ShellConnectPanel::setMetricsVisible(bool visible) {
    m_metrics->setVisible(visible);
}

void ShellConnectPanel::refreshMetrics() {
    if (!m_metrics->isVisible()) return;
    using Status = ShellController::Status;
    const bool on = m_controller->status() == Status::Protected && !m_controller->chainDown();
    const int latency = m_controller->chainLatency();
    QString ping = QStringLiteral("—");
    if (on && latency > 0) ping = tr("%1 ms").arg(latency);
    m_pingValue->setText(ping);
    const auto history = m_controller->rateHistory();
    if (on && !history.isEmpty()) {
        m_downValue->setText(ShellController::rateText(history.last().first));
        m_upValue->setText(ShellController::rateText(history.last().second));
    } else {
        m_downValue->setText(QStringLiteral("—"));
        m_upValue->setText(QStringLiteral("—"));
    }
}

void ShellConnectPanel::setCornerButtonsVisible(bool visible) {
    m_settingsButton->setVisible(visible);
    m_expandButton->setVisible(visible);
}

void ShellConnectPanel::requestStop() {
    auto &settings = Configs::dataManager->settingsRepo;
    if (settings->confirm_disconnect) {
        bool dontAsk = false;
        if (!ShellConfirm(window(), tr("Turn protection off?"),
                          tr("The VPN and the proxy disconnect and the internet works directly: sites and your internet provider "
                             "see your real address."),
                          tr("Turn off"), true, &dontAsk)) {
            return;
        }
        if (dontAsk) {
            // A window preference: saved in place like the other window state.
            settings->confirm_disconnect = false;
            settings->Save();
        }
    }
    m_controller->disconnectVpn();
}

void ShellConnectPanel::openProxyDialog(int profileId) {
    ShellProxyDialog dialog(m_controller, profileId, true, window());
    dialog.exec();
}

void ShellConnectPanel::openAddVpnDialog() {
    ShellAddVpnDialog dialog(m_controller, window());
    dialog.exec();
}

void ShellConnectPanel::openServerPicker() {
    ShellServerPickerDialog dialog(m_controller, window());
    dialog.exec();
}

void ShellConnectPanel::openProxyPicker() {
    ShellProxyPickerDialog dialog(m_controller, window());
    dialog.exec();
}

void ShellConnectPanel::onConnectClicked() {
    using Status = ShellController::Status;
    const auto status = m_controller->status();
    if (status == Status::Protected) {
        // Down: the big button checks again instead of turning the protection off.
        if (m_controller->chainDown() || m_controller->rechecking()) {
            m_controller->recheckChain();
        } else {
            requestStop();
        }
        return;
    }
    switch (m_controller->toggleConnection()) {
        case ShellController::ConnectBlocker::NeedProxy:
            openProxyDialog(-1);
            break;
        case ShellController::ConnectBlocker::NeedVpn:
            openAddVpnDialog();
            break;
        case ShellController::ConnectBlocker::None:
            break;
    }
}

void ShellConnectPanel::onModeChosen(int index) {
    QString error;
    if (!m_controller->setRouteMode(static_cast<ShellController::RouteMode>(index), &error) && !error.isEmpty()) {
        ShellAlert(window(), tr("Could not switch the mode"), error);
    }
    m_mode->setCurrentIndex(static_cast<int>(m_controller->routeMode()));
    refreshState();
}

QString ShellConnectPanel::cachedLocalAddress() {
    if (!m_localAddressAge.isValid() || m_localAddressAge.elapsed() > 15000) {
        m_localAddress = ShellController::localAddress();
        m_localAddressAge.start();
    }
    return m_localAddress;
}

void ShellConnectPanel::refreshState() {
    using Status = ShellController::Status;
    using NodeState = ShellChainView::NodeState;
    using Mode = ShellController::RouteMode;
    const auto status = m_controller->status();
    const bool chainDown = m_controller->chainDown();
    const Mode mode = m_controller->routeMode();
    const Mode shownMode = m_controller->effectiveRouteMode();
    const QString lastError = m_controller->lastError();
    const auto landing = m_controller->landingProxy();
    const auto servers = ShellController::vpnProfiles();
    const auto runningProfile = m_controller->running();
    std::shared_ptr<Configs::Profile> vpn;
    if (runningProfile != nullptr && shownMode != Mode::ProxyOnly) {
        vpn = runningProfile;
    } else {
        vpn = m_controller->selectedVpnProfile();
        if (vpn == nullptr && !servers.isEmpty()) vpn = servers.first();
    }

    // Mode switch and its note.
    if (m_mode->currentIndex() != static_cast<int>(mode)) m_mode->setCurrentIndex(static_cast<int>(mode));
    QString modeNote;
    if (mode == Mode::VpnOnly) {
        modeNote = tr("Without a proxy, sites see the address of your VPN server.");
    } else if (mode == Mode::ProxyOnly) {
        modeNote = tr("Without a VPN, your internet provider sees that you use a proxy.");
    }
    m_modeNote->setText(modeNote);
    m_modeNote->setVisible(!modeNote.isEmpty());

    // Status.
    QString title;
    QString detail;
    auto look = ShellConnectButton::Look::Off;
    NodeState hop = NodeState::Off;
    NodeState internet = NodeState::Off;
    switch (status) {
        case Status::Off:
            if (!lastError.isEmpty()) {
                title = tr("Could not connect");
                detail = lastError;
                look = ShellConnectButton::Look::Error;
            } else {
                title = tr("Not connected");
                if (mode != Mode::VpnOnly && landing == nullptr) {
                    detail = tr("Add your proxy to get started.");
                } else if (mode != Mode::ProxyOnly && servers.isEmpty()) {
                    detail = tr("Add your VPN to get started.");
                }
            }
            break;
        case Status::Connecting:
            title = tr("Connecting…");
            look = ShellConnectButton::Look::Busy;
            hop = NodeState::Pending;
            break;
        case Status::Disconnecting:
            title = tr("Disconnecting…");
            look = ShellConnectButton::Look::Busy;
            hop = NodeState::Pending;
            break;
        case Status::Protected:
            if (m_controller->rechecking()) {
                title = tr("Checking the connection…");
                detail = tr("If it is still down, the app reconnects. The internet stays blocked meanwhile.");
                look = ShellConnectButton::Look::Busy;
                hop = NodeState::Pending;
                internet = NodeState::Pending;
            } else if (chainDown) {
                title = tr("No connection — traffic blocked");
                detail = tr("The VPN or the proxy stopped answering. Nothing leaks. Press the button to check again.");
                look = ShellConnectButton::Look::Warning;
                hop = NodeState::Bad;
                internet = NodeState::Bad;
            } else {
                title = tr("Protected");
                look = ShellConnectButton::Look::On;
                hop = NodeState::Ok;
                internet = NodeState::Ok;
            }
            break;
        case Status::Blocked:
            look = ShellConnectButton::Look::Error;
            hop = NodeState::Bad;
            internet = NodeState::Bad;
            if (lastError.isEmpty()) {
                title = tr("Internet is blocked");
                detail = tr("Nothing leaves your computer until you connect, so nothing can leak.");
            } else {
                title = tr("Proxy or VPN unavailable");
                detail = lastError;
            }
            break;
        case Status::Failed:
            look = ShellConnectButton::Look::Error;
            hop = NodeState::Bad;
            internet = NodeState::Bad;
            title = tr("Protection is not working");
            detail = m_controller->killSwitchProblem();
            break;
    }
    const bool down = status == Status::Protected && (chainDown || m_controller->rechecking());
    m_button->setLook(look);
    m_button->setSymbol(down ? ShellConnectButton::Symbol::Refresh : ShellConnectButton::Symbol::Power);
    m_button->setEnabled(status != Status::Disconnecting && !m_controller->rechecking());
    const bool stops = status == Status::Protected || status == Status::Connecting;
    m_button->setToolTip(down ? tr("Check the connection again") : (stops ? tr("Disconnect") : tr("Connect")));
    m_button->setAccessibleName(m_button->toolTip());
    if (m_statusTitle->text() != title) {
        m_statusTitle->setText(title);
        if (m_lastStatus >= 0) ShellFadeIn(m_statusTitle, 260);
    }
    m_lastStatus = static_cast<int>(status);
    // Two lines at most; the full text is in the tool tip.
    const QFontMetrics detailMetrics(m_statusDetail->font());
    const QString shortDetail = detailMetrics.elidedText(detail, Qt::ElideRight, qMax(220, width() - 44) * 2);
    m_statusDetail->setText(shortDetail);
    m_statusDetail->setToolTip(shortDetail != detail ? detail : QString());
    m_statusDetail->setVisible(!detail.isEmpty());

    // The line under the status.
    const bool failed = status == Status::Blocked || (status == Status::Off && !lastError.isEmpty());
    m_unblock->setVisible(status == Status::Blocked);
    m_stop->setVisible(down);
    m_proxyHelp->setVisible(failed && !lastError.isEmpty() && mode != Mode::VpnOnly);
    QStringList meta;
    if (status == Status::Protected && !down) {
        if (const QString location = m_controller->exitLocation(); !location.isEmpty()) meta << location;
        if (const QString exitIp = m_controller->exitIp(); !exitIp.isEmpty()) meta << exitIp;
    }
    m_meta->setText(meta.join(QStringLiteral("   ")));
    m_meta->setVisible(!m_meta->text().isEmpty());

    // The chain.
    QList<ShellChainView::Node> nodes;
    nodes.append(ShellChainView::Node{ShellGlyph::Device, tr("You"), cachedLocalAddress(),
                  status == Status::Protected && !chainDown ? NodeState::Ok : NodeState::Off, false});
    if (mode != Mode::ProxyOnly) {
        const QString address = vpn != nullptr ? ShellController::vpnDialAddress(vpn) : QString();
        nodes.append(ShellChainView::Node{ShellGlyph::Shield, tr("VPN"), vpn != nullptr ? shellHostOnly(address) : tr("not added"),
                      vpn != nullptr ? hop : NodeState::Off, true});
    }
    if (mode != Mode::VpnOnly) {
        const QString address = landing != nullptr ? shellHostOnly(ShellController::proxyAddress(landing)) : tr("not added");
        nodes.append(ShellChainView::Node{ShellGlyph::Server, tr("Proxy"), address, landing != nullptr ? hop : NodeState::Off, true});
    }
    QString exit;
    if (status == Status::Protected && !chainDown) {
        exit = m_controller->exitIp();
        if (exit.isEmpty()) exit = tr("checking…");
    }
    nodes.append(ShellChainView::Node{ShellGlyph::Globe, tr("Internet"), exit, internet, false});
    m_chain->setNodes(nodes);

    // VPN and proxy rows: the server's country flag, the protocol and transport, the name or address.
    m_vpnRow->setVisible(mode != Mode::ProxyOnly);
    if (servers.isEmpty()) {
        m_vpnRow->setCountry(QString());
        m_vpnRow->setContent(ShellGlyph::Shield, tr("VPN server"), tr("Add your VPN"), {}, {}, true);
    } else if (vpn != nullptr) {
        m_vpnRow->setCountry(vpn->test_country);
        m_vpnRow->setContent(ShellGlyph::Shield, tr("VPN server · %1").arg(ShellController::profileDetails(vpn)), ShellController::plainName(vpn));
    }
    m_proxyRow->setVisible(mode != Mode::VpnOnly);
    if (landing == nullptr) {
        m_proxyRow->setCountry(QString());
        m_proxyRow->setContent(ShellGlyph::Server, tr("Your proxy"),
                               ShellController::proxyProfiles().isEmpty() ? tr("Add your proxy") : tr("Choose your proxy"), {}, {}, true);
    } else {
        QString badge;
        QColor badgeColor;
        switch (m_controller->udpSupport(landing->id)) {
            case ShellController::UdpSupport::Supported:
                badge = tr("UDP");
                badgeColor = m_palette.success;
                break;
            case ShellController::UdpSupport::Checking:
                badge = tr("UDP…");
                badgeColor = m_palette.warning;
                break;
            case ShellController::UdpSupport::NotSupported:
            case ShellController::UdpSupport::Unknown:
            case ShellController::UdpSupport::NeedsConnection:
                break;
        }
        m_proxyRow->setCountry(landing->test_country);
        m_proxyRow->setContent(ShellGlyph::Server, tr("Your proxy · %1").arg(ShellController::profileProtocol(landing)),
                               ShellController::proxyAddress(landing), badge, badgeColor);
    }
    m_hopsDivider->setVisible(m_vpnRow->isVisibleTo(m_hops) && m_proxyRow->isVisibleTo(m_hops));
    // The flags need the countries: looked up once for the server and the proxy shown here.
    QList<int> shown;
    if (vpn != nullptr && vpn->test_country.isEmpty()) shown << vpn->id;
    if (landing != nullptr && landing->test_country.isEmpty()) shown << landing->id;
    if (!shown.isEmpty()) {
        QTimer::singleShot(0, this, [this, shown] { m_controller->checkProfiles(shown); });
    }
    refreshMetrics();

    m_banner->setVisible(!failed && status != Status::Failed);
}
