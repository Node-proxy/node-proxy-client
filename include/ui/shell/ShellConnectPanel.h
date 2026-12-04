#pragma once

#include <QElapsedTimer>
#include <QWidget>

#include "include/ui/shell/ShellTheme.h"

class QFrame;
class QLabel;
class QPushButton;
class QToolButton;
class ShellChainView;
class ShellConnectButton;
class ShellController;
class ShellRowCard;
class ShellSegmented;

// The connect screen: the route mode switch (with the settings and expand buttons), the round button, the status, the chain
// with the address of every hop, the chain ping, the VPN server and proxy cards and the Node Proxy banner. Sized to fit the simple
// window without scrolling; the expanded mode's Home page shows it next to its metrics.
class ShellConnectPanel : public QWidget {
    Q_OBJECT

public:
    explicit ShellConnectPanel(ShellController *controller, QWidget *parent = nullptr);

    void setShellPalette(const ShellPalette &palette);

    void openProxyDialog(int profileId);

    void openAddVpnDialog();

    void openServerPicker();

    void openProxyPicker();

    // The settings and "expanded view" buttons beside the mode switch (the simple window has no header).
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

    void onModeChosen(int index);

    QString cachedLocalAddress();

    ShellController *m_controller;
    ShellPalette m_palette;

    QToolButton *m_settingsButton = nullptr;
    QToolButton *m_expandButton = nullptr;
    ShellSegmented *m_mode = nullptr;
    QLabel *m_modeNote = nullptr;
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
    QFrame *m_hops = nullptr;
    QFrame *m_hopsDivider = nullptr;
    ShellRowCard *m_vpnRow = nullptr;
    ShellRowCard *m_proxyRow = nullptr;
    QFrame *m_banner = nullptr;

    QString m_localAddress;
    QElapsedTimer m_localAddressAge;
    int m_lastStatus = -1;
};
