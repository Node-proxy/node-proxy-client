#include "include/ui/shell/ShellConnectPanel.h"

#include <QApplication>
#include <QCursor>
#include <QDesktopServices>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPushButton>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <functional>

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

    const QString kShellNodeMime = QStringLiteral("application/x-nodeproxy-node");

    QString shellHostOnly(const QString &address) {
        if (address.startsWith(QLatin1Char('['))) {
            const auto end = address.indexOf(QLatin1Char(']'));
            return end > 0 ? address.mid(1, end - 1) : address;
        }
        if (address.count(QLatin1Char(':')) == 1) return address.section(QLatin1Char(':'), 0, 0);
        return address;
    }
} // namespace

// The card holding the chain's nodes: takes a dragged VPN node and shows where it would land.
class ShellNodeCard : public QFrame {
public:
    explicit ShellNodeCard(QWidget *parent) : QFrame(parent) {
        setAcceptDrops(true);
        m_marker = new QFrame(this);
        ShellSetRole(m_marker, "accent");
        m_marker->setFixedHeight(2);
        m_marker->hide();
    }

    // Rows in order and how many of them (from the top) a VPN may be dropped among: the proxy stays last.
    QList<QWidget *> rows;
    int movable = 0;
    std::function<void(int from, int to)> onMove;

protected:
    void dragEnterEvent(QDragEnterEvent *event) override {
        if (event->mimeData()->hasFormat(kShellNodeMime)) event->acceptProposedAction();
    }

    void dragMoveEvent(QDragMoveEvent *event) override {
        if (!event->mimeData()->hasFormat(kShellNodeMime)) return;
        const int to = targetIndex(event->position().toPoint().y());
        const int y = to < rows.size() ? rows.at(to)->geometry().top() : rows.isEmpty() ? 0 : rows.last()->geometry().bottom();
        m_marker->setGeometry(14, qMax(0, y - 1), width() - 28, 2);
        m_marker->show();
        m_marker->raise();
        event->acceptProposedAction();
    }

    void dragLeaveEvent(QDragLeaveEvent *event) override {
        m_marker->hide();
        QFrame::dragLeaveEvent(event);
    }

    void dropEvent(QDropEvent *event) override {
        m_marker->hide();
        if (!event->mimeData()->hasFormat(kShellNodeMime)) return;
        const int from = event->mimeData()->data(kShellNodeMime).toInt();
        int to = targetIndex(event->position().toPoint().y());
        if (to > from) --to;
        event->acceptProposedAction();
        if (to != from && onMove) onMove(from, to);
    }

private:
    // The gap the pointer is nearest to, among the movable rows.
    int targetIndex(int y) const {
        int index = 0;
        for (int i = 0; i < movable && i < rows.size(); ++i) {
            if (y > rows.at(i)->geometry().center().y()) index = i + 1;
        }
        return index;
    }

    QFrame *m_marker = nullptr;
};

ShellConnectPanel::ShellConnectPanel(ShellController *controller, QWidget *parent)
    : QWidget(parent), m_controller(controller), m_palette(ShellPalette::current()) {
    setObjectName(QStringLiteral("ShellPage"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(6);

    // Settings and expanded view.
    auto *topRow = new QHBoxLayout;
    topRow->setSpacing(6);
    m_settingsButton = shellCornerButton(this);
    m_settingsButton->setToolTip(tr("Settings"));
    m_settingsButton->setAccessibleName(tr("Settings"));
    connect(m_settingsButton, &QToolButton::clicked, this, &ShellConnectPanel::settingsRequested);
    m_expandButton = shellCornerButton(this);
    m_expandButton->setToolTip(tr("Expanded view"));
    m_expandButton->setAccessibleName(tr("Expanded view"));
    connect(m_expandButton, &QToolButton::clicked, this, &ShellConnectPanel::expandRequested);
    topRow->addWidget(m_settingsButton);
    topRow->addStretch(1);
    topRow->addWidget(m_expandButton);
    layout->addLayout(topRow);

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
        // Nodes: You, the chain's nodes, Internet.
        const auto nodes = m_controller->chainNodes();
        if (index >= 1 && index <= nodes.size()) pickNode(index - 1, nodes.at(index - 1).kind == ShellController::NodeKind::Proxy, false);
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

    // The chain's nodes: one card, a row each, "Add node" under it.
    m_nodes = new ShellNodeCard(this);
    ShellSetRole(m_nodes, "card");
    auto *nodesLayout = new QVBoxLayout(m_nodes);
    nodesLayout->setContentsMargins(0, 2, 0, 2);
    nodesLayout->setSpacing(0);
    m_nodes->onMove = [this](int from, int to) { moveNode(from, to); };
    layout->addWidget(m_nodes);
    m_addNode = shellPanelLink(tr("+ Add node"), this);
    connect(m_addNode, &QPushButton::clicked, this, &ShellConnectPanel::openAddNodeMenu);
    auto *addRow = new QHBoxLayout;
    addRow->addStretch(1);
    addRow->addWidget(m_addNode);
    addRow->addStretch(1);
    layout->addLayout(addRow);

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
    refreshState();
}

void ShellConnectPanel::setShellPalette(const ShellPalette &palette) {
    m_palette = palette;
    m_button->setShellPalette(palette);
    m_chain->setShellPalette(palette);
    for (auto *row : m_nodeRows) row->setShellPalette(palette);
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
    if (m_controller->toggleConnection() == ShellController::ConnectBlocker::None) return;
    // A node without its server or proxy: choose it now.
    const auto nodes = m_controller->chainNodes();
    bool empty = true;
    for (const auto &node : nodes) empty = empty && node.profileId < 0;
    if (empty) {
        openFirstNodeMenu();
        return;
    }
    for (int i = 0; i < nodes.size(); ++i) {
        if (nodes.at(i).profileId < 0) {
            pickNode(i, nodes.at(i).kind == ShellController::NodeKind::Proxy, false);
            return;
        }
    }
}

void ShellConnectPanel::openFirstNodeMenu() {
    QMenu menu(this);
    menu.addAction(tr("VPN server"), this, [this] { pickNode(0, false, false); });
    menu.addAction(tr("Proxy"), this, [this] { pickNode(0, true, false); });
    menu.exec(QCursor::pos());
}

void ShellConnectPanel::openNodeMenu(int index) {
    const auto nodes = m_controller->chainNodes();
    if (index < 0 || index >= nodes.size()) return;
    const bool proxy = nodes.at(index).kind == ShellController::NodeKind::Proxy;
    QMenu menu(this);
    menu.addAction(proxy ? tr("Choose a proxy") : tr("Choose a VPN server"), this, [this, index, proxy] { pickNode(index, proxy, false); });
    if (nodes.size() > 1) {
        menu.addAction(tr("Remove node"), this, [this, index] {
            auto chain = m_controller->chainNodes();
            if (index >= chain.size()) return;
            chain.removeAt(index);
            chain.removeIf([](const ShellController::ChainNode &node) { return node.profileId < 0; });
            if (chain.isEmpty()) return;
            QString error;
            if (!m_controller->setChainNodes(chain, &error)) ShellAlert(window(), tr("Remove node"), error);
        });
    }
    menu.exec(QCursor::pos());
}

void ShellConnectPanel::openAddNodeMenu() {
    const auto nodes = m_controller->chainNodes();
    if (nodes.size() >= ShellController::kMaxChainNodes) return;
    const bool hasProxy = nodes.last().kind == ShellController::NodeKind::Proxy;
    QMenu menu(this);
    // A VPN goes in front of the proxy; a proxy only at the end, and only one.
    menu.addAction(tr("VPN server"), this, [this, hasProxy] {
        const int count = m_controller->chainNodes().size();
        pickNode(hasProxy ? count - 1 : count, false, true);
    });
    auto *proxy = menu.addAction(tr("Proxy"), this, [this] { pickNode(m_controller->chainNodes().size(), true, true); });
    proxy->setEnabled(!hasProxy);
    menu.exec(QCursor::pos());
}

void ShellConnectPanel::pickNode(int index, bool proxy, bool insert) {
    auto nodes = m_controller->chainNodes();
    // The empty chain: its first choice is the whole chain.
    bool empty = true;
    for (const auto &node : nodes) empty = empty && node.profileId < 0;
    if (empty) {
        nodes.clear();
        index = 0;
        insert = true;
    }
    const int current = !insert && index < nodes.size() ? nodes.at(index).profileId : -1;
    int chosen = -1;
    if (proxy) {
        ShellProxyPickerDialog dialog(m_controller, current, window());
        if (dialog.exec() != QDialog::Accepted) return;
        chosen = dialog.chosenId();
    } else {
        QSet<int> excluded;
        for (int i = 0; i < nodes.size(); ++i) {
            if ((insert || i != index) && nodes.at(i).profileId >= 0) excluded.insert(nodes.at(i).profileId);
        }
        ShellServerPickerDialog dialog(m_controller, current, excluded, window());
        if (dialog.exec() != QDialog::Accepted) return;
        chosen = dialog.chosenId();
    }
    if (chosen < 0) return;
    const ShellController::ChainNode node{proxy ? ShellController::NodeKind::Proxy : ShellController::NodeKind::Vpn, chosen};
    if (insert) {
        nodes.insert(qBound(0, index, int(nodes.size())), node);
    } else if (index < nodes.size()) {
        nodes[index] = node;
    }
    // Nodes still without a server are dropped, so the chain that is saved is complete.
    nodes.removeIf([](const ShellController::ChainNode &each) { return each.profileId < 0; });
    QString error;
    if (!m_controller->setChainNodes(nodes, &error)) ShellAlert(window(), tr("Could not change the chain"), error);
}

void ShellConnectPanel::moveNode(int from, int to) {
    auto nodes = m_controller->chainNodes();
    if (from < 0 || from >= nodes.size() || to < 0 || to >= nodes.size() || from == to) return;
    nodes.move(from, to);
    QString error;
    if (!m_controller->setChainNodes(nodes, &error)) ShellAlert(window(), tr("Could not change the chain"), error);
}

bool ShellConnectPanel::eventFilter(QObject *watched, QEvent *event) {
    const int index = m_nodeRows.indexOf(qobject_cast<ShellRowCard *>(watched));
    if (index < 0) return QWidget::eventFilter(watched, event);
    if (event->type() == QEvent::MouseButtonPress) {
        const auto *mouse = static_cast<QMouseEvent *>(event);
        if (mouse->button() == Qt::LeftButton) {
            m_pressIndex = index;
            m_pressPos = mouse->position().toPoint();
        }
    } else if (event->type() == QEvent::MouseMove && m_pressIndex == index) {
        const auto *mouse = static_cast<QMouseEvent *>(event);
        if ((mouse->buttons() & Qt::LeftButton) == 0 || index >= m_nodes->movable || m_nodes->movable < 2) return false;
        if ((mouse->position().toPoint() - m_pressPos).manhattanLength() < QApplication::startDragDistance()) return false;
        auto *row = m_nodeRows.at(index);
        m_pressIndex = -1;
        auto *drag = new QDrag(row);
        auto *mime = new QMimeData;
        mime->setData(kShellNodeMime, QByteArray::number(index));
        drag->setMimeData(mime);
        drag->setPixmap(row->grab());
        drag->setHotSpot(m_pressPos);
        row->setDown(false);
        drag->exec(Qt::MoveAction);
        return true;
    } else if (event->type() == QEvent::MouseButtonRelease) {
        m_pressIndex = -1;
    }
    return QWidget::eventFilter(watched, event);
}

void ShellConnectPanel::refreshNodes() {
    using Kind = ShellController::NodeKind;
    const auto nodes = m_controller->chainNodes();
    bool empty = true;
    for (const auto &node : nodes) empty = empty && node.profileId < 0;
    const int count = empty ? 1 : int(nodes.size());

    auto *nodesLayout = static_cast<QVBoxLayout *>(m_nodes->layout());
    while (m_nodeRows.size() > count) {
        auto *row = m_nodeRows.takeLast();
        QWidget *doomed = row->parentWidget() != m_nodes ? row->parentWidget() : row;
        delete doomed;
    }
    // Rows sit with a divider above each but the first.
    while (m_nodeRows.size() < count) {
        auto *holder = new QWidget(m_nodes);
        auto *holderLayout = new QVBoxLayout(holder);
        holderLayout->setContentsMargins(0, 0, 0, 0);
        holderLayout->setSpacing(0);
        if (!m_nodeRows.isEmpty()) {
            auto *divider = new QFrame(holder);
            ShellSetRole(divider, "divider");
            divider->setFixedHeight(1);
            auto *dividerRow = new QHBoxLayout;
            dividerRow->setContentsMargins(14, 0, 14, 0);
            dividerRow->addWidget(divider);
            holderLayout->addLayout(dividerRow);
        }
        auto *row = new ShellRowCard(holder);
        row->setFlat(true);
        row->setShellPalette(m_palette);
        row->installEventFilter(this);
        const int rowIndex = int(m_nodeRows.size());
        connect(row, &QAbstractButton::clicked, this, [this, rowIndex] {
            bool blank = true;
            for (const auto &node : m_controller->chainNodes()) blank = blank && node.profileId < 0;
            if (blank) {
                openFirstNodeMenu();
            } else {
                openNodeMenu(rowIndex);
            }
        });
        holderLayout->addWidget(row);
        nodesLayout->addWidget(holder);
        m_nodeRows.append(row);
    }
    m_nodes->rows.clear();
    for (auto *row : m_nodeRows) m_nodes->rows.append(row->parentWidget());

    int movable = 0;
    if (!empty) {
        for (const auto &node : nodes) {
            if (node.kind == Kind::Vpn) ++movable;
        }
    }
    m_nodes->movable = movable;

    QList<int> unknownCountries;
    if (empty) {
        auto *row = m_nodeRows.first();
        row->setCountry(QString());
        row->setContent(ShellGlyph::Plus, tr("Node 1"), tr("Choose a VPN or a proxy"), {}, {}, true);
        row->setToolTip(QString());
    } else {
        for (int i = 0; i < count; ++i) {
            const auto &node = nodes.at(i);
            auto *row = m_nodeRows.at(i);
            const auto profile = node.profileId >= 0 ? Configs::dataManager->profilesRepo->GetProfile(node.profileId) : nullptr;
            const bool proxy = node.kind == Kind::Proxy;
            const QString number = tr("Node %1").arg(i + 1);
            row->setToolTip(!proxy && movable > 1 ? tr("Drag to change the order") : QString());
            if (profile == nullptr) {
                row->setCountry(QString());
                row->setContent(proxy ? ShellGlyph::Server : ShellGlyph::Shield, number + QStringLiteral(" · ") + (proxy ? tr("Proxy") : tr("VPN")),
                                proxy ? tr("Choose a proxy") : tr("Choose a VPN server"), {}, {}, true);
                continue;
            }
            if (profile->test_country.isEmpty()) unknownCountries << profile->id;
            row->setCountry(profile->test_country);
            if (proxy) {
                QString badge;
                QColor badgeColor;
                switch (m_controller->udpSupport(profile->id)) {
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
                row->setContent(ShellGlyph::Server,
                                number + QStringLiteral(" · ") + tr("Proxy · %1").arg(ShellController::profileProtocol(profile)),
                                ShellController::proxyAddress(profile), badge, badgeColor);
            } else {
                row->setContent(ShellGlyph::Shield,
                                number + QStringLiteral(" · ") + tr("VPN · %1").arg(ShellController::profileDetails(profile)),
                                ShellController::plainName(profile));
            }
        }
    }
    m_addNode->setVisible(!empty && count < ShellController::kMaxChainNodes);
    // The flags need the countries: looked up once for the nodes shown here.
    if (!unknownCountries.isEmpty()) {
        QTimer::singleShot(0, this, [this, unknownCountries] { m_controller->checkProfiles(unknownCountries); });
    }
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
    using Kind = ShellController::NodeKind;
    const auto status = m_controller->status();
    const bool chainDown = m_controller->chainDown();
    const QString lastError = m_controller->lastError();
    const auto nodes = m_controller->chainNodes();
    bool missingNode = false;
    bool hasProxy = false;
    for (const auto &node : nodes) {
        missingNode = missingNode || node.profileId < 0;
        hasProxy = hasProxy || node.kind == Kind::Proxy;
    }
    refreshNodes();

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
                if (missingNode) detail = tr("Choose a VPN or a proxy for every node to get started.");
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
                detail = tr("A node of the chain stopped answering. Nothing leaks. Press the button to check again.");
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
    m_proxyHelp->setVisible(failed && !lastError.isEmpty() && hasProxy);
    QStringList meta;
    if (status == Status::Protected && !down) {
        if (const QString location = m_controller->exitLocation(); !location.isEmpty()) meta << location;
        if (const QString exitIp = m_controller->exitIp(); !exitIp.isEmpty()) meta << exitIp;
    }
    m_meta->setText(meta.join(QStringLiteral("   ")));
    m_meta->setVisible(!m_meta->text().isEmpty());

    // The chain.
    QList<ShellChainView::Node> nodesShown;
    nodesShown.append(ShellChainView::Node{ShellGlyph::Device, tr("You"), cachedLocalAddress(),
                  status == Status::Protected && !chainDown ? NodeState::Ok : NodeState::Off, false});
    for (const auto &node : nodes) {
        const auto profile = node.profileId >= 0 ? Configs::dataManager->profilesRepo->GetProfile(node.profileId) : nullptr;
        const bool proxy = node.kind == Kind::Proxy;
        QString address = tr("not chosen");
        if (profile != nullptr) {
            address = shellHostOnly(proxy ? ShellController::proxyAddress(profile) : ShellController::vpnDialAddress(profile));
        }
        nodesShown.append(ShellChainView::Node{proxy ? ShellGlyph::Server : ShellGlyph::Shield, proxy ? tr("Proxy") : tr("VPN"), address,
                                               profile != nullptr ? hop : NodeState::Off, true});
    }
    QString exit;
    if (status == Status::Protected && !chainDown) {
        exit = m_controller->exitIp();
        if (exit.isEmpty()) exit = tr("checking…");
    }
    nodesShown.append(ShellChainView::Node{ShellGlyph::Globe, tr("Internet"), exit, internet, false});
    m_chain->setNodes(nodesShown);

    refreshMetrics();

    m_banner->setVisible(!failed && status != Status::Failed);
}
