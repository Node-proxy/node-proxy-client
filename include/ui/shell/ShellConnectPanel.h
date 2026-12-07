#pragma once

#include <QElapsedTimer>
#include <QList>
#include <QPoint>
#include <QWidget>

#include "include/ui/shell/ShellTheme.h"

class QFrame;
class QLabel;
class QPushButton;
class QToolButton;
class ShellChainView;
class ShellConnectButton;
class ShellController;
class ShellNodeCard;
class ShellRowCard;

// The connect screen: the settings and expand buttons, the round button, the status, the chain with the address of every
// node, the chain ping, the chain's nodes (1 to 3 VPN servers or proxies, reordered by dragging, "Add node" below) and the
// Node Proxy banner. Sized to fit the simple window without scrolling; the expanded mode's Home page shows it next to its
// metrics.
class ShellConnectPanel : public QWidget {
    Q_OBJECT

public:
    explicit ShellConnectPanel(ShellController *controller, QWidget *parent = nullptr);

    void setShellPalette(const ShellPalette &palette);

    void openProxyDialog(int profileId);

    void openAddVpnDialog();

    void openServerPicker();

    void openProxyPicker();

    // The settings and "expanded view" buttons at the top (the simple window has no header).
    void setCornerButtonsVisible(bool visible);

    // The ping / download / upload row (the expanded Home page has its own session card instead).
    void setMetricsVisible(bool visible);

signals:
    void settingsRequested();

    void expandRequested();

private:
    // Turns the protection off after the user confirms it (unless they chose not to be asked).
    void requestStop();

    void refreshState();

    void refreshMetrics();

    void onConnectClicked();

    // The node cards, rebuilt when the chain changes.
    void refreshNodes();

    // A click on node `index`: choose its server or proxy, or take it out of the chain.
    void openNodeMenu(int index);

    // The empty chain's card: VPN or proxy first.
    void openFirstNodeMenu();

    // "Add node": a VPN (before the proxy, if there is one) or a proxy (last).
    void openAddNodeMenu();

    // Picks a VPN server or proxy for node `index` (a new node inserted there when insert) and saves the chain.
    void pickNode(int index, bool proxy, bool insert);

    // A dragged VPN node dropped at position `to`.
    void moveNode(int from, int to);

    bool eventFilter(QObject *watched, QEvent *event) override;

    QString cachedLocalAddress();

    ShellController *m_controller;
    ShellPalette m_palette;

    QToolButton *m_settingsButton = nullptr;
    QToolButton *m_expandButton = nullptr;
    ShellConnectButton *m_button = nullptr;
    QLabel *m_statusTitle = nullptr;
    QLabel *m_statusDetail = nullptr;
    QLabel *m_meta = nullptr;
    QPushButton *m_unblock = nullptr;
    QPushButton *m_stop = nullptr;
    QPushButton *m_proxyHelp = nullptr;
    ShellChainView *m_chain = nullptr;
    QFrame *m_metrics = nullptr;
    QLabel *m_pingValue = nullptr;
    QLabel *m_downValue = nullptr;
    QLabel *m_upValue = nullptr;
    ShellNodeCard *m_nodes = nullptr;
    QList<ShellRowCard *> m_nodeRows;
    QPushButton *m_addNode = nullptr;
    QFrame *m_banner = nullptr;
    // The row a press started on, for dragging it.
    int m_pressIndex = -1;
    QPoint m_pressPos;

    QString m_localAddress;
    QElapsedTimer m_localAddressAge;
    int m_lastStatus = -1;
};
