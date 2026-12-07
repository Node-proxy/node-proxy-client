#pragma once

#include <QWidget>

#include "include/ui/shell/ShellTheme.h"

class QLabel;
class QPushButton;
class ShellConnectPanel;
class ShellController;
class ShellLogo;
class ShellProxyBrowser;
class ShellSegmented;
class ShellServerBrowser;
class ShellSparkline;
class ShellToggle;

// Expanded mode, Home: the connect panel, the session card and the protection switches.
class ShellHomePage : public QWidget {
    Q_OBJECT

public:
    ShellHomePage(ShellController *controller, QWidget *parent = nullptr);

    void setShellPalette(const ShellPalette &palette);

private:
    void refreshMetrics();

    void onTick();

    ShellController *m_controller;
    ShellPalette m_palette;
    ShellConnectPanel *m_panel = nullptr;
    // Session: time, chain ping with signal bars, download and upload with their chart, the session totals.
    QLabel *m_sessionTime = nullptr;
    QLabel *m_ping = nullptr;
    QWidget *m_pingBars = nullptr;
    QLabel *m_download = nullptr;
    QLabel *m_upload = nullptr;
    ShellSparkline *m_speedChart = nullptr;
    QLabel *m_totals = nullptr;
    // Protection, as switches.
    ShellToggle *m_killSwitch = nullptr;
    QPushButton *m_dns = nullptr;
    ShellToggle *m_allowUdp = nullptr;
    ShellToggle *m_allowLan = nullptr;
};

// Expanded mode, Servers.
class ShellServersPage : public QWidget {
    Q_OBJECT

public:
    ShellServersPage(ShellController *controller, QWidget *parent = nullptr);

    void setShellPalette(const ShellPalette &palette);

private:
    ShellServerBrowser *m_browser = nullptr;
};

// Expanded mode, Proxies.
class ShellProxiesPage : public QWidget {
    Q_OBJECT

public:
    ShellProxiesPage(ShellController *controller, QWidget *parent = nullptr);

    void setShellPalette(const ShellPalette &palette);

private:
    ShellProxyBrowser *m_browser = nullptr;
};

// Expanded mode, Settings: the few switches a user needs, in plain words.
class ShellSettingsPage : public QWidget {
    Q_OBJECT

public:
    ShellSettingsPage(ShellController *controller, QWidget *parent = nullptr);

    void setShellPalette(const ShellPalette &palette);

private:
    void reload();

    // Asks where to save, writes the support report there and shows it in the file manager.
    void saveSupportReport();

    ShellController *m_controller;
    ShellToggle *m_autoStart = nullptr;
    ShellToggle *m_autoConnect = nullptr;
    ShellToggle *m_startMinimized = nullptr;
    ShellToggle *m_allowLan = nullptr;
    ShellToggle *m_allowUdp = nullptr;
    ShellToggle *m_confirmDisconnect = nullptr;
    QLabel *m_udpNote = nullptr;
    QPushButton *m_checkUdp = nullptr;
    ShellSegmented *m_language = nullptr;
    QLabel *m_languageNote = nullptr;
    ShellToggle *m_killSwitch = nullptr;
};

// Expanded mode, About.
class ShellAboutPage : public QWidget {
    Q_OBJECT

public:
    explicit ShellAboutPage(QWidget *parent = nullptr);

    void setShellPalette(const ShellPalette &palette);

private:
    ShellLogo *m_logo = nullptr;
};
