#include "include/ui/shell/NodeShellWindow.h"

#include <QApplication>
#include <QCloseEvent>
#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QListWidget>
#include <QScreen>
#include <QScrollArea>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
#include <QGuiApplication>
#include <QStyleHints>
#endif

#include "include/global/Brand.hpp"
#include "include/global/Configs.hpp"
#include "include/global/Utils.hpp"
#include "include/ui/mainwindow.h"
#include "include/ui/setting/ThemeManager.hpp"
#include "include/ui/shell/ShellConnectPanel.h"
#include "include/ui/shell/ShellController.h"
#include "include/ui/shell/ShellPages.h"
#include "include/ui/shell/ShellWidgets.h"

namespace {
    // Fixed sizes: the layout is made for them, so the window does not stretch (it shrinks only on a small screen).
    constexpr int kShellSimpleWidth = 400;
    constexpr int kShellExpandedWidth = 1040;
    constexpr int kShellHeight = 680;

    QToolButton *shellHeaderButton(QWidget *parent) {
        auto *button = new QToolButton(parent);
        ShellSetRole(button, "icon");
        ShellNoFocus(button);
        button->setIconSize(QSize(20, 20));
        button->setCursor(Qt::PointingHandCursor);
        button->setAutoRaise(true);
        return button;
    }
} // namespace

NodeShellWindow::NodeShellWindow(MainWindow *mainWindow) : QWidget(nullptr), m_mainWindow(mainWindow) {
    setWindowTitle(Brand::name());
    // No maximize button and no resizing: the layouts are made for fixed sizes.
    setWindowFlags(Qt::Window | Qt::CustomizeWindowHint | Qt::WindowTitleHint | Qt::WindowSystemMenuHint |
                   Qt::WindowMinimizeButtonHint | Qt::WindowCloseButtonHint | Qt::MSWindowsFixedSizeDialogHint);
    ShellApplyWindowFont(this);
    ShellMarkWindow(this);
    ShellToolTip::install();
    m_controller = new ShellController(mainWindow, this);

    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    m_root = new QWidget(this);
    m_root->setObjectName(QStringLiteral("ShellRoot"));
    ShellBackdrop::install(m_root);
    outer->addWidget(m_root);

    auto *rootLayout = new QVBoxLayout(m_root);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    // No header: the simple panel has its own settings and expand buttons, the sidebar its collapse button.
    m_modes = new ShellFadeStack(m_root);

    // Simple mode. The scroll area only matters on a screen too small for the window.
    auto *simpleScroll = new QScrollArea(m_modes);
    simpleScroll->setWidgetResizable(true);
    simpleScroll->setFrameShape(QFrame::NoFrame);
    simpleScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_simplePanel = new ShellConnectPanel(m_controller, simpleScroll);
    simpleScroll->setWidget(m_simplePanel);
    connect(m_simplePanel, &ShellConnectPanel::settingsRequested, this, [this] {
        setExpanded(true);
        showPage(Page::Settings);
    });
    connect(m_simplePanel, &ShellConnectPanel::expandRequested, this, [this] {
        setExpanded(true);
        showPage(Page::Home);
    });
    m_modes->addWidget(simpleScroll);

    // Expanded mode.
    auto *expanded = new QWidget(m_modes);
    expanded->setObjectName(QStringLiteral("ShellPage"));
    auto *expandedLayout = new QHBoxLayout(expanded);
    expandedLayout->setContentsMargins(0, 0, 0, 0);
    expandedLayout->setSpacing(0);

    auto *sidebarFrame = new QFrame(expanded);
    ShellSetRole(sidebarFrame, "sidebar");
    sidebarFrame->setFixedWidth(210);
    auto *sidebarLayout = new QVBoxLayout(sidebarFrame);
    sidebarLayout->setContentsMargins(0, 10, 0, 14);
    sidebarLayout->setSpacing(6);
    auto *sidebarTop = new QHBoxLayout;
    sidebarTop->setContentsMargins(12, 0, 12, 0);
    m_modeButton = shellHeaderButton(sidebarFrame);
    connect(m_modeButton, &QToolButton::clicked, this, [this] { setExpanded(false); });
    sidebarTop->addWidget(m_modeButton);
    sidebarTop->addStretch(1);
    sidebarLayout->addLayout(sidebarTop);
    m_sidebar = new QListWidget(sidebarFrame);
    m_sidebar->setObjectName(QStringLiteral("ShellSidebar"));
    m_sidebar->setFrameShape(QFrame::NoFrame);
    m_sidebar->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_sidebar->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_sidebar->setFocusPolicy(Qt::NoFocus);
    m_sidebar->setIconSize(QSize(18, 18));
    m_sidebar->setCursor(Qt::PointingHandCursor);
    ShellSetFontPx(m_sidebar, 14, true);
    m_sidebar->addItem(tr("Home"));
    m_sidebar->addItem(tr("VPN servers"));
    m_sidebar->addItem(tr("Proxies"));
    m_sidebar->addItem(tr("Settings"));
    m_sidebar->addItem(tr("About"));
    sidebarLayout->addWidget(m_sidebar, 1);
    m_logo = new ShellLogo(18, sidebarFrame);
    auto *logoRow = new QHBoxLayout;
    logoRow->setContentsMargins(22, 0, 12, 0);
    logoRow->addWidget(m_logo);
    logoRow->addStretch(1);
    sidebarLayout->addLayout(logoRow);
    expandedLayout->addWidget(sidebarFrame);

    m_pages = new ShellFadeStack(expanded);
    m_home = new ShellHomePage(m_controller, m_pages);
    m_pages->addWidget(m_home);
    m_servers = new ShellServersPage(m_controller, m_pages);
    m_pages->addWidget(m_servers);
    m_proxies = new ShellProxiesPage(m_controller, m_pages);
    m_pages->addWidget(m_proxies);
    m_settings = new ShellSettingsPage(m_controller, m_pages);
    m_pages->addWidget(m_settings);
    m_about = new ShellAboutPage(m_pages);
    m_pages->addWidget(m_about);
    expandedLayout->addWidget(m_pages, 1);
    connect(m_sidebar, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row >= 0) m_pages->setCurrentIndexAnimated(row);
    });
    m_sidebar->setCurrentRow(0);

    m_modes->addWidget(expanded);
    rootLayout->addWidget(m_modes, 1);

    connect(themeManager(), &ThemeManager::themeChanged, this, [this](const QString &) { applyTheme(false); });
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    // The system theme follows the OS colour scheme; the palette changes after this signal.
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this,
            [this](Qt::ColorScheme) { QTimer::singleShot(0, this, [this] { applyTheme(false); }); });
#endif
    applyTheme(true);
    setExpanded(Configs::dataManager->settingsRepo->ui_expanded_mode, false);
}

bool NodeShellWindow::wasRecentlyActive() const {
    constexpr qint64 recentlyActiveMs = 350;
    return isActiveWindow() || (m_sinceDeactivated.isValid() && m_sinceDeactivated.elapsed() <= recentlyActiveMs);
}

void NodeShellWindow::applyFixedSize() {
    QSize target(m_expanded ? kShellExpandedWidth : kShellSimpleWidth, kShellHeight);
    if (const QScreen *screen = this->screen(); screen != nullptr) {
        // Room for the title bar and the taskbar.
        const QRect area = screen->availableGeometry();
        target.setHeight(qMin(target.height(), area.height() - 48));
        target.setWidth(qMin(target.width(), area.width() - 16));
    }
    setFixedSize(target);
    // Keep the window on screen after growing.
    if (const QScreen *screen = this->screen(); screen != nullptr && isVisible()) {
        const QRect area = screen->availableGeometry();
        QRect frame = frameGeometry();
        if (frame.right() > area.right()) frame.moveRight(area.right());
        if (frame.bottom() > area.bottom()) frame.moveBottom(area.bottom());
        if (frame.left() < area.left()) frame.moveLeft(area.left());
        if (frame.top() < area.top()) frame.moveTop(area.top());
        if (frame.topLeft() != frameGeometry().topLeft()) move(frame.topLeft());
    }
}

void NodeShellWindow::setExpanded(bool expanded, bool remember) {
    const bool changed = expanded != m_expanded;
    m_expanded = expanded;
    if (changed && isVisible()) {
        m_modes->setCurrentIndexAnimated(expanded ? 1 : 0);
    } else {
        m_modes->setCurrentIndex(expanded ? 1 : 0);
    }
    m_modeButton->setToolTip(tr("Simple view"));
    m_modeButton->setAccessibleName(m_modeButton->toolTip());
    updateHeaderIcons();
    applyFixedSize();
    if (remember) {
        auto &settings = Configs::dataManager->settingsRepo;
        if (settings->ui_expanded_mode != expanded) {
            // A view preference with no effects: saved in place like the other window state.
            settings->ui_expanded_mode = expanded;
            settings->Save();
        }
    }
}

void NodeShellWindow::showPage(Page page) {
    m_sidebar->setCurrentRow(static_cast<int>(page));
}

void NodeShellWindow::closeEvent(QCloseEvent *event) {
    event->ignore();
    const bool trayShown = !Configs::dataManager->settingsRepo->disable_tray && QSystemTrayIcon::isSystemTrayAvailable();
    // With a tray icon (or the classic view open) the app keeps running; otherwise closing the window quits, as before.
    if (trayShown || m_mainWindow->isVisible()) {
        HideWindow(this);
        return;
    }
    m_mainWindow->on_menu_exit_triggered();
}

void NodeShellWindow::changeEvent(QEvent *event) {
    if (event->type() == QEvent::ActivationChange && !isActiveWindow()) m_sinceDeactivated.restart();
    QWidget::changeEvent(event);
}

void NodeShellWindow::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    // The screen is known now (a small one shrinks the window).
    applyFixedSize();
}

void NodeShellWindow::updateHeaderIcons() {
    m_modeButton->setIcon(ShellGlyphIcon(ShellGlyph::Collapse, m_palette.text, m_palette.brand, 20));
    const ShellGlyph glyphs[] = {ShellGlyph::Home, ShellGlyph::Shield, ShellGlyph::Server, ShellGlyph::Settings, ShellGlyph::Info};
    for (int i = 0; i < m_sidebar->count() && i < 5; ++i) {
        m_sidebar->item(i)->setIcon(ShellGlyphIcon(glyphs[i], m_palette.textSecondary, m_palette.accent, 18));
    }
}

void NodeShellWindow::applyTheme(bool force) {
    const ShellPalette palette = ShellPalette::current();
    if (!force && palette.dark == m_dark) return;
    m_dark = palette.dark;
    m_palette = palette;
    m_root->setStyleSheet(ShellStyleSheet(palette));
    m_logo->setDark(palette.dark);
    m_simplePanel->setShellPalette(palette);
    m_home->setShellPalette(palette);
    m_servers->setShellPalette(palette);
    m_proxies->setShellPalette(palette);
    m_settings->setShellPalette(palette);
    m_about->setShellPalette(palette);
    updateHeaderIcons();
}
