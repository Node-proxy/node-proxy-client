#pragma once

#include <QElapsedTimer>
#include <QWidget>

#include "include/ui/shell/ShellTheme.h"

class MainWindow;
class QListWidget;
class QToolButton;
class ShellAboutPage;
class ShellConnectPanel;
class ShellController;
class ShellHomePage;
class ShellFadeStack;
class ShellLogo;
class ShellProxiesPage;
class ShellServersPage;
class ShellSettingsPage;

// The window users see, without a header: simple mode (one compact screen, its settings and expand buttons beside the mode
// switch) or expanded mode (sidebar with Home, VPN servers, Proxies, Settings, About). MainWindow stays alive but hidden as the "classic view"; it owns the tray, the engine policy and the dialogs.
class NodeShellWindow : public QWidget {
    Q_OBJECT

public:
    enum class Page { Home = 0, Servers, Proxies, Settings, About };

    // Top-level (no parent), so it gets its own taskbar entry; MainWindow deletes it.
    explicit NodeShellWindow(MainWindow *mainWindow);

    // For the tray click: true while active or deactivated just now (the click itself deactivates it).
    bool wasRecentlyActive() const;

    void setExpanded(bool expanded, bool remember = true);

    bool isExpanded() const { return m_expanded; }

    void showPage(Page page);

protected:
    void closeEvent(QCloseEvent *event) override;

    void changeEvent(QEvent *event) override;

    void showEvent(QShowEvent *event) override;

private:
    void applyTheme(bool force);

    void applyFixedSize();

    void updateHeaderIcons();

    MainWindow *m_mainWindow;
    ShellController *m_controller = nullptr;
    bool m_expanded = false;
    bool m_dark = false;
    ShellPalette m_palette;
    QElapsedTimer m_sinceDeactivated;

    QWidget *m_root = nullptr;
    ShellLogo *m_logo = nullptr;
    // Back to the simple view, at the top of the sidebar.
    QToolButton *m_modeButton = nullptr;
    ShellFadeStack *m_modes = nullptr;
    ShellConnectPanel *m_simplePanel = nullptr;
    QListWidget *m_sidebar = nullptr;
    ShellFadeStack *m_pages = nullptr;
    ShellHomePage *m_home = nullptr;
    ShellServersPage *m_servers = nullptr;
    ShellProxiesPage *m_proxies = nullptr;
    ShellSettingsPage *m_settings = nullptr;
    ShellAboutPage *m_about = nullptr;
};
