#include "include/ui/shell/ShellPages.h"

#include <QApplication>
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QStandardPaths>
#include <QUrl>
#include <QVBoxLayout>

#include <functional>

#include "NkrVersion.h"
#include "include/database/SettingsValues.h"
#include "include/engine/services/SettingsService.h"
#include "include/global/Brand.hpp"
#include "include/global/Configs.hpp"
#include "include/sys/AutoRun.hpp"
#include "include/sys/CoreDiagnostics.hpp"
#include "include/sys/KillSwitch.hpp"
#include "include/ui/shell/ShellConnectPanel.h"
#include "include/ui/shell/ShellController.h"
#include "include/ui/shell/ShellDialogs.h"
#include "include/ui/shell/ShellLists.h"
#include "include/ui/shell/ShellSupportReport.h"
#include "include/ui/shell/ShellWidgets.h"
#include "include/ui/utils/GuiUtils.hpp"

namespace {
    // Settings language values (GuiStartup::TranslationLocale).
    constexpr int kShellPagesEnglish = 1;
    constexpr int kShellPagesRussian = 4;

    QLabel *shellPageTitle(const QString &text, QWidget *parent) {
        auto *title = new QLabel(text, parent);
        ShellSetFontPx(title, 24, true);
        return title;
    }

    QVBoxLayout *shellPageLayout(QWidget *page) {
        page->setObjectName(QStringLiteral("ShellPage"));
        auto *layout = new QVBoxLayout(page);
        layout->setContentsMargins(28, 22, 28, 20);
        layout->setSpacing(10);
        return layout;
    }

    QPushButton *shellPageLink(const QString &text, QWidget *parent) {
        auto *link = new QPushButton(text, parent);
        ShellSetRole(link, "link");
        ShellNoFocus(link);
        link->setCursor(Qt::PointingHandCursor);
        link->setFlat(true);
        return link;
    }

    QFrame *shellPageCard(QWidget *parent, int spacing = 8) {
        auto *card = new QFrame(parent);
        ShellSetRole(card, "card");
        auto *layout = new QVBoxLayout(card);
        layout->setContentsMargins(18, 14, 18, 14);
        layout->setSpacing(spacing);
        return card;
    }

    QLabel *shellCardTitle(const QString &text, QWidget *parent) {
        auto *title = new QLabel(text, parent);
        ShellSetFontPx(title, 15, true);
        return title;
    }

    // A switch row: title, optional description, the switch on the right.
    ShellToggle *shellToggleRow(QFrame *card, const QString &title, const QString &description, QLabel **descriptionOut = nullptr) {
        auto *row = new QWidget(card);
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 4, 0, 4);
        layout->setSpacing(14);
        auto *texts = new QVBoxLayout;
        texts->setSpacing(2);
        auto *titleLabel = new QLabel(title, row);
        titleLabel->setWordWrap(true);
        // Plain weight, as in the design: only card titles are bold.
        ShellSetFontPx(titleLabel, 13);
        texts->addWidget(titleLabel);
        auto *descriptionLabel = new QLabel(description, row);
        descriptionLabel->setWordWrap(true);
        ShellSetRole(descriptionLabel, "secondary");
        ShellSetFontPx(descriptionLabel, 12);
        descriptionLabel->setVisible(!description.isEmpty());
        texts->addWidget(descriptionLabel);
        if (descriptionOut != nullptr) *descriptionOut = descriptionLabel;
        layout->addLayout(texts, 1);
        auto *toggle = new ShellToggle(row);
        layout->addWidget(toggle, 0, Qt::AlignVCenter);
        static_cast<QVBoxLayout *>(card->layout())->addWidget(row);
        return toggle;
    }

    QFrame *shellDivider(QWidget *parent) {
        auto *line = new QFrame(parent);
        ShellSetRole(line, "divider");
        line->setFixedHeight(1);
        return line;
    }

    // The chain ping as signal bars.
    class ShellBarsWidget : public QWidget {
    public:
        ShellBarsWidget(ShellController *controller, QWidget *parent) : QWidget(parent), m_controller(controller) {
            setFixedSize(20, 14);
        }

    protected:
        void paintEvent(QPaintEvent *) override {
            QPainter painter(this);
            const bool on = m_controller->status() == ShellController::Status::Protected && !m_controller->chainDown();
            ShellDrawSignalBars(&painter, QRectF(rect()).adjusted(1, 1, -1, -1), on ? m_controller->chainLatency() : 0, ShellPalette::current());
        }

    private:
        ShellController *m_controller;
    };

    QString shellFormatDuration(qint64 seconds) {
        return QStringLiteral("%1:%2:%3")
            .arg(seconds / 3600, 2, 10, QLatin1Char('0'))
            .arg((seconds / 60) % 60, 2, 10, QLatin1Char('0'))
            .arg(seconds % 60, 2, 10, QLatin1Char('0'));
    }

    // A one-off settings commit from a switch; a change that needs a reconnect is applied at once.
    bool shellApplySetting(QWidget *parent, const std::function<void(Configs::SettingsValues &)> &edit, const QString &title) {
        Engine::SettingsService::ApplyResult result;
        if (const auto refusal = Engine::SettingsService::Update(edit, {.interactive = true}, &result)) {
            ShellAlert(parent, title, SettingsApplyErrorText(*refusal));
            return false;
        }
        if (result.restartNeeded) ShellController::applyPendingRestart();
        return true;
    }
} // namespace

// ---------------------------------------------------------------------------------------------------------------------
// ShellHomePage

ShellHomePage::ShellHomePage(ShellController *controller, QWidget *parent)
    : QWidget(parent), m_controller(controller), m_palette(ShellPalette::current()) {
    setObjectName(QStringLiteral("ShellPage"));
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(12, 0, 24, 0);
    layout->setSpacing(18);

    m_panel = new ShellConnectPanel(controller, this);
    m_panel->setFixedWidth(430);
    // The sidebar has Settings and the collapse button; the session card shows the metrics.
    m_panel->setCornerButtonsVisible(false);
    m_panel->setMetricsVisible(false);
    layout->addWidget(m_panel);

    auto *column = new QVBoxLayout;
    column->setContentsMargins(0, 20, 0, 20);
    column->setSpacing(14);

    // Session.
    {
        auto *card = shellPageCard(this, 8);
        auto *cardLayout = static_cast<QVBoxLayout *>(card->layout());
        auto *head = new QHBoxLayout;
        head->addWidget(shellCardTitle(tr("Session"), card), 1);
        m_sessionTime = new QLabel(QStringLiteral("—"), card);
        ShellSetFontPx(m_sessionTime, 15);
        head->addWidget(m_sessionTime);
        cardLayout->addLayout(head);
        cardLayout->addWidget(shellDivider(card));

        auto *pingRow = new QHBoxLayout;
        pingRow->setSpacing(8);
        auto *pingCaption = new QLabel(tr("Ping"), card);
        ShellSetRole(pingCaption, "secondary");
        m_ping = new QLabel(QStringLiteral("—"), card);
        ShellSetFontPx(m_ping, 15, true);
        m_pingBars = new ShellBarsWidget(m_controller, card);
        pingRow->addWidget(pingCaption, 1);
        pingRow->addWidget(m_ping);
        pingRow->addWidget(m_pingBars);
        cardLayout->addLayout(pingRow);
        cardLayout->addWidget(shellDivider(card));

        auto *rates = new QHBoxLayout;
        const auto rateCell = [card, rates](const QString &caption, const QColor &dot, QLabel **value) {
            auto *cell = new QVBoxLayout;
            cell->setSpacing(2);
            auto *label = new QLabel(QStringLiteral("<span style=\"color:%1\">●</span>&nbsp;%2").arg(dot.name(), caption.toHtmlEscaped()), card);
            label->setTextFormat(Qt::RichText);
            ShellSetRole(label, "secondary");
            ShellSetFontPx(label, 12);
            *value = new QLabel(QStringLiteral("—"), card);
            ShellSetFontPx(*value, 17, true);
            cell->addWidget(label);
            cell->addWidget(*value);
            rates->addLayout(cell, 1);
        };
        rateCell(tr("Download"), m_palette.accent, &m_download);
        rateCell(tr("Upload"), m_palette.neutral, &m_upload);
        cardLayout->addLayout(rates);
        m_speedChart = new ShellSparkline(card);
        m_speedChart->setFixedHeight(86);
        cardLayout->addWidget(m_speedChart);
        cardLayout->addWidget(shellDivider(card));

        auto *totalsRow = new QHBoxLayout;
        auto *totalsCaption = new QLabel(tr("This session"), card);
        ShellSetRole(totalsCaption, "secondary");
        ShellSetFontPx(totalsCaption, 12);
        m_totals = new QLabel(card);
        ShellSetFontPx(m_totals, 12, true);
        totalsRow->addWidget(totalsCaption, 1);
        totalsRow->addWidget(m_totals);
        cardLayout->addLayout(totalsRow);
        column->addWidget(card);
    }

    // Protection.
    {
        auto *card = shellPageCard(this, 2);
        static_cast<QVBoxLayout *>(card->layout())->addWidget(shellCardTitle(tr("Protection"), card));
        m_killSwitch = shellToggleRow(card, tr("Kill switch"), QString());
        connect(m_killSwitch, &ShellToggle::clicked, this, [this](bool checked) {
            if (Configs::dataManager->settingsRepo->secure_chain_mode) {
                // Always on in the secure chain: the switch only shows it.
                m_killSwitch->setCheckedQuiet(true);
                return;
            }
            shellApplySetting(window(), [checked](Configs::SettingsValues &values) { values.kill_switch = checked; }, tr("Kill switch"));
            refreshMetrics();
        });
        {
            auto *row = new QWidget(card);
            auto *rowLayout = new QHBoxLayout(row);
            rowLayout->setContentsMargins(0, 6, 0, 6);
            auto *title = new QLabel(tr("DNS"), row);
            ShellSetFontPx(title, 13);
            m_dns = new QPushButton(row);
            ShellSetRole(m_dns, "ghost");
            ShellNoFocus(m_dns);
            m_dns->setCursor(Qt::PointingHandCursor);
            m_dns->setLayoutDirection(Qt::RightToLeft);
            m_dns->setIconSize(QSize(14, 14));
            connect(m_dns, &QPushButton::clicked, this, [this] { m_controller->showClassicView(); });
            rowLayout->addWidget(title, 1);
            rowLayout->addWidget(m_dns);
            static_cast<QVBoxLayout *>(card->layout())->addWidget(row);
        }
        m_allowUdp = shellToggleRow(card, tr("UDP through the proxy"), QString());
        connect(m_allowUdp, &ShellToggle::clicked, this, [this](bool checked) {
            shellApplySetting(window(), [checked](Configs::SettingsValues &values) { values.secure_allow_udp = checked; }, tr("UDP through the proxy"));
            refreshMetrics();
        });
        m_allowLan = shellToggleRow(card, tr("Local network directly"), QString());
        connect(m_allowLan, &ShellToggle::clicked, this, [this](bool checked) {
            shellApplySetting(window(), [checked](Configs::SettingsValues &values) { values.secure_allow_lan = checked; }, tr("Local network directly"));
            refreshMetrics();
        });
        column->addWidget(card);
    }
    column->addStretch(1);
    layout->addLayout(column, 1);

    connect(controller, &ShellController::tick, this, &ShellHomePage::onTick);
    connect(controller, &ShellController::stateChanged, this, &ShellHomePage::refreshMetrics);
    connect(controller, &ShellController::listsChanged, this, &ShellHomePage::refreshMetrics);
    setShellPalette(m_palette);
}

void ShellHomePage::setShellPalette(const ShellPalette &palette) {
    m_palette = palette;
    m_panel->setShellPalette(palette);
    m_speedChart->setShellPalette(palette);
    m_speedChart->setColor(palette.accent);
    m_speedChart->setSecondaryColor(palette.neutral);
    for (auto *toggle : findChildren<ShellToggle *>()) toggle->setShellPalette(palette);
    m_pingBars->update();
    m_dns->setIcon(ShellGlyphIcon(ShellGlyph::ChevronRight, palette.textSecondary, palette.text, 14));
    refreshMetrics();
}

void ShellHomePage::onTick() {
    if (!isVisible()) return;
    refreshMetrics();
}

void ShellHomePage::refreshMetrics() {
    using Status = ShellController::Status;
    using Mode = ShellController::RouteMode;
    const bool on = m_controller->status() == Status::Protected;
    const bool down = on && m_controller->chainDown();

    m_sessionTime->setText(on ? shellFormatDuration(m_controller->sessionSeconds()) : QStringLiteral("—"));
    const int latency = m_controller->chainLatency();
    if (!on) {
        m_ping->setText(QStringLiteral("—"));
    } else if (latency > 0 && !down) {
        m_ping->setText(tr("%1 ms").arg(latency));
    } else if (latency < 0 || down) {
        m_ping->setText(tr("no answer"));
    } else {
        m_ping->setText(tr("measuring…"));
    }
    m_pingBars->update();

    const auto history = m_controller->rateHistory();
    m_speedChart->clear();
    if (on) {
        for (const auto &sample : history) m_speedChart->addValues(double(sample.first), double(sample.second));
    }
    if (on && !history.isEmpty()) {
        m_download->setText(ShellController::rateText(history.last().first));
        m_upload->setText(ShellController::rateText(history.last().second));
    } else {
        m_download->setText(QStringLiteral("—"));
        m_upload->setText(QStringLiteral("—"));
    }
    m_totals->setText(on ? QStringLiteral("↓ %1   ↑ %2").arg(ShellController::bytesText(m_controller->sessionDownloaded()),
                                                            ShellController::bytesText(m_controller->sessionUploaded()))
                         : QStringLiteral("—"));

    const auto &settings = Configs::dataManager->settingsRepo;
    m_killSwitch->setCheckedQuiet(settings->secure_chain_mode || settings->kill_switch);
    QString dns;
    if (!settings->secure_chain_mode) {
        dns = tr("as set in the classic view");
    } else {
        dns = m_controller->routeMode() == Mode::VpnOnly ? tr("through the VPN") : tr("through the proxy");
    }
    m_dns->setText(dns);
    m_allowUdp->setCheckedQuiet(settings->secure_allow_udp);
    m_allowLan->setCheckedQuiet(settings->secure_allow_lan);
}

// ---------------------------------------------------------------------------------------------------------------------
// ShellServersPage

ShellServersPage::ShellServersPage(ShellController *controller, QWidget *parent) : QWidget(parent) {
    auto *layout = shellPageLayout(this);
    m_browser = new ShellServerBrowser(controller, false, this, tr("VPN servers"));
    layout->addWidget(m_browser, 1);
}

void ShellServersPage::setShellPalette(const ShellPalette &palette) {
    m_browser->setShellPalette(palette);
}

// ---------------------------------------------------------------------------------------------------------------------
// ShellProxiesPage

ShellProxiesPage::ShellProxiesPage(ShellController *controller, QWidget *parent) : QWidget(parent) {
    auto *layout = shellPageLayout(this);
    m_browser = new ShellProxyBrowser(controller, false, this, tr("Proxies"));
    layout->addWidget(m_browser, 1);
}

void ShellProxiesPage::setShellPalette(const ShellPalette &palette) {
    m_browser->setShellPalette(palette);
}

// ---------------------------------------------------------------------------------------------------------------------
// ShellSettingsPage

ShellSettingsPage::ShellSettingsPage(ShellController *controller, QWidget *parent) : QWidget(parent), m_controller(controller) {
    setObjectName(QStringLiteral("ShellPage"));
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *content = new QWidget(scroll);
    auto *layout = shellPageLayout(content);
    scroll->setWidget(content);
    outer->addWidget(scroll);

    layout->addWidget(shellPageTitle(tr("Settings"), content));

    // General.
    auto *general = shellPageCard(content, 2);
    {
        static_cast<QVBoxLayout *>(general->layout())->addWidget(shellCardTitle(tr("Start"), general));
#ifdef Q_OS_WIN
        m_autoStart = shellToggleRow(general, tr("Start with Windows"), QString());
#else
        m_autoStart = shellToggleRow(general, tr("Start with the system"), QString());
#endif
        connect(m_autoStart, &ShellToggle::clicked, this, [this](bool checked) {
            if (QString error; !AutoRun_SetEnabled(checked, &error)) {
                ShellAlert(window(), tr("Start with Windows"), tr("Could not update the autostart entry:") + QLatin1Char('\n') + error);
            }
            reload();
        });
        m_autoConnect = shellToggleRow(general, tr("Connect automatically"), QString());
        connect(m_autoConnect, &ShellToggle::clicked, this, [this](bool checked) {
            shellApplySetting(window(), [checked](Configs::SettingsValues &values) { values.remember_enable = checked; }, tr("Connect automatically"));
            reload();
        });
        m_startMinimized = shellToggleRow(general, tr("Start minimized"), QString());
        connect(m_startMinimized, &ShellToggle::clicked, this, [this](bool checked) {
            shellApplySetting(window(), [checked](Configs::SettingsValues &values) { values.start_minimal = checked; }, tr("Start minimized"));
            reload();
        });
    }
    layout->addWidget(general);

    // Language.
    auto *language = shellPageCard(content);
    {
        auto *cardLayout = static_cast<QVBoxLayout *>(language->layout());
        cardLayout->addWidget(shellCardTitle(tr("Language"), language));
        m_language = new ShellSegmented({QStringLiteral("Русский"), QStringLiteral("English")}, language);
        m_language->setFixedWidth(260);
        connect(m_language, &ShellSegmented::activated, this, [this](int index) {
            const int value = index == 0 ? kShellPagesRussian : kShellPagesEnglish;
            if (value == Configs::dataManager->settingsRepo->language) return;
            if (shellApplySetting(window(), [value](Configs::SettingsValues &values) { values.language = value; }, tr("Language"))) {
                m_languageNote->setVisible(true);
            }
            reload();
        });
        m_languageNote = new QLabel(tr("The new language is used after the app restarts."), language);
        ShellSetRole(m_languageNote, "secondary");
        m_languageNote->hide();
        cardLayout->addWidget(m_language);
        cardLayout->addWidget(m_languageNote);
    }
    layout->addWidget(language);

    // Protection.
    auto *protection = shellPageCard(content, 2);
    {
        auto *cardLayout = static_cast<QVBoxLayout *>(protection->layout());
        cardLayout->addWidget(shellCardTitle(tr("Protection"), protection));
        m_killSwitch = new QLabel(protection);
        m_killSwitch->setWordWrap(true);
        ShellSetRole(m_killSwitch, "secondary");
        cardLayout->addWidget(m_killSwitch);
        cardLayout->addSpacing(4);
        m_allowLan = shellToggleRow(protection, tr("Local network"), QString());
        connect(m_allowLan, &ShellToggle::clicked, this, [this](bool checked) {
            shellApplySetting(window(), [checked](Configs::SettingsValues &values) { values.secure_allow_lan = checked; }, tr("Local network"));
            reload();
        });
        m_allowUdp = shellToggleRow(protection, tr("UDP through the proxy"), QString(), &m_udpNote);
        connect(m_allowUdp, &ShellToggle::clicked, this, [this](bool checked) {
            shellApplySetting(window(), [checked](Configs::SettingsValues &values) { values.secure_allow_udp = checked; }, tr("UDP through the proxy"));
            reload();
        });
        m_confirmDisconnect = shellToggleRow(protection, tr("Ask before turning protection off"), QString());
        connect(m_confirmDisconnect, &ShellToggle::clicked, this, [this](bool checked) {
            auto &settings = Configs::dataManager->settingsRepo;
            // A window preference: saved in place like the other window state.
            settings->confirm_disconnect = checked;
            settings->Save();
            reload();
        });
        m_checkUdp = shellPageLink(tr("Check whether my proxy supports UDP"), protection);
        connect(m_checkUdp, &QPushButton::clicked, this, [this] {
            m_controller->checkUdp();
            reload();
        });
        cardLayout->addWidget(m_checkUdp);
    }
    layout->addWidget(protection);

    // Help.
    auto *help = shellPageCard(content);
    {
        auto *cardLayout = static_cast<QVBoxLayout *>(help->layout());
        cardLayout->addWidget(shellCardTitle(tr("If the internet stays blocked"), help));
#ifdef Q_OS_WIN
        const QString text = tr("Open the app and press the button to disconnect: that lifts the block. If the app does not start, run "
                                "\"Remove network block\" from the Start menu (it asks for administrator rights).");
#else
        const QString text = tr("Open the app and press the button to disconnect: that lifts the block.");
#endif
        auto *body = new QLabel(text, help);
        body->setWordWrap(true);
        ShellSetRole(body, "secondary");
        cardLayout->addWidget(body);
    }
    layout->addWidget(help);

    // Support: the logs in one zip, secrets taken out.
    auto *support = shellPageCard(content);
    {
        auto *cardLayout = static_cast<QVBoxLayout *>(support->layout());
        auto *row = new QHBoxLayout;
        row->setSpacing(12);
        auto *texts = new QVBoxLayout;
        texts->setSpacing(2);
        texts->addWidget(shellCardTitle(tr("Support"), support));
        auto *body = new QLabel(tr("Something does not work? Save a report and send it to support."), support);
        body->setWordWrap(true);
        ShellSetRole(body, "secondary");
        texts->addWidget(body);
        row->addLayout(texts, 1);
        auto *save = new QPushButton(tr("Save report"), support);
        ShellNoFocus(save);
        save->setCursor(Qt::PointingHandCursor);
        connect(save, &QPushButton::clicked, this, &ShellSettingsPage::saveSupportReport);
        row->addWidget(save, 0, Qt::AlignVCenter);
        cardLayout->addLayout(row);
    }
    layout->addWidget(support);

    // Advanced.
    auto *advanced = shellPageCard(content);
    {
        auto *cardLayout = static_cast<QVBoxLayout *>(advanced->layout());
        cardLayout->addWidget(shellCardTitle(tr("For experienced users"), advanced));
        auto *body = new QLabel(tr("The classic view has every setting and tool of the original client: routing, DNS, logs, "
                                   "connections and profile editors."),
                                advanced);
        body->setWordWrap(true);
        ShellSetRole(body, "secondary");
        auto *classic = new QPushButton(tr("Open the classic view"), advanced);
        ShellNoFocus(classic);
        classic->setCursor(Qt::PointingHandCursor);
        connect(classic, &QPushButton::clicked, this, [this] { m_controller->showClassicView(); });
        auto *row = new QHBoxLayout;
        row->addWidget(classic);
        row->addStretch(1);
        cardLayout->addWidget(body);
        cardLayout->addLayout(row);
    }
    layout->addWidget(advanced);
    layout->addStretch(1);

    connect(controller, &ShellController::listsChanged, this, &ShellSettingsPage::reload);
    connect(controller, &ShellController::stateChanged, this, &ShellSettingsPage::reload);
    setShellPalette(ShellPalette::current());
}

void ShellSettingsPage::saveSupportReport() {
    const QString name = tr("NodeProxyClient-report") + QDateTime::currentDateTime().toString(QStringLiteral("-yyyy-MM-dd-HHmm")) +
                         QStringLiteral(".zip");
    const QString folder = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
    const QString path = QFileDialog::getSaveFileName(window(), tr("Save report"), QDir(folder).absoluteFilePath(name),
                                                      tr("Zip archive (*.zip)"));
    if (path.isEmpty()) return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QString error;
    const bool saved = ShellSupportReport::Write(path, &error);
    QApplication::restoreOverrideCursor();
    if (!saved) {
        ShellAlert(window(), tr("Save report"), tr("Could not save the report: %1").arg(error));
        return;
    }
    Sys::CoreDiagnostics::showInFolder(path);
}

void ShellSettingsPage::setShellPalette(const ShellPalette &palette) {
    for (auto *toggle : findChildren<ShellToggle *>()) toggle->setShellPalette(palette);
    m_language->setShellPalette(palette);
    reload();
}

void ShellSettingsPage::reload() {
    using Udp = ShellController::UdpSupport;
    const auto &settings = Configs::dataManager->settingsRepo;
    m_autoStart->setCheckedQuiet(AutoRun_IsEnabled());
    m_autoConnect->setCheckedQuiet(settings->remember_enable);
    m_startMinimized->setCheckedQuiet(settings->start_minimal);
    m_allowLan->setCheckedQuiet(settings->secure_allow_lan);
    m_allowUdp->setCheckedQuiet(settings->secure_allow_udp);
    m_confirmDisconnect->setCheckedQuiet(settings->confirm_disconnect);
    const int language = settings->language;
    m_language->setCurrentIndex(language == kShellPagesRussian ? 0 : (language == kShellPagesEnglish ? 1 : -1), false);

    const auto landing = m_controller->landingProxy();
    const Udp udp = landing != nullptr ? m_controller->udpSupport(landing->id) : Udp::Unknown;
    // Only the check result: no general explanation.
    QString note;
    switch (udp) {
        case Udp::Supported:
            note = tr("Your proxy supports UDP: you can turn this on for games and calls.");
            break;
        case Udp::NotSupported:
            note = tr("Your proxy does not support UDP, so turning this on changes nothing.");
            break;
        case Udp::Checking:
            note = tr("Checking your proxy…");
            break;
        case Udp::NeedsConnection:
            note = tr("Connect first to check your proxy.");
            break;
        case Udp::Unknown:
            break;
    }
    m_udpNote->setText(note);
    m_udpNote->setVisible(!note.isEmpty());
    m_checkUdp->setVisible(landing != nullptr && landing->type == QLatin1String("socks") && udp != Udp::Checking);

    if (settings->secure_chain_mode) {
        m_killSwitch->setText(tr("Kill switch is always on."));
    } else {
        m_killSwitch->setText(settings->kill_switch ? tr("Kill switch: on.") : tr("Kill switch: off."));
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// ShellAboutPage

ShellAboutPage::ShellAboutPage(QWidget *parent) : QWidget(parent) {
    auto *layout = shellPageLayout(this);
    layout->setSpacing(12);

    m_logo = new ShellLogo(44, this);
    layout->addWidget(m_logo);
    layout->addSpacing(6);

    auto *name = new QLabel(Brand::name(), this);
    ShellSetFontPx(name, 22, true);
    layout->addWidget(name);

    auto *version = new QLabel(tr("Version %1").arg(QStringLiteral(NKR_VERSION)), this);
    version->setTextInteractionFlags(Qt::TextSelectableByMouse);
    ShellSetRole(version, "secondary");
    layout->addWidget(version);

    auto *description = new QLabel(tr("A VPN client that sends all of your traffic through your own proxy, and blocks the "
                                      "internet whenever the VPN or the proxy is down so nothing leaks."),
                                   this);
    description->setWordWrap(true);
    layout->addWidget(description);

    const auto addLink = [this, layout](const QString &text, const QString &url) {
        auto *link = shellPageLink(text, this);
        connect(link, &QPushButton::clicked, this, [url] { QDesktopServices::openUrl(QUrl(url)); });
        layout->addWidget(link);
    };
    addLink(tr("Website: %1").arg(Brand::website()), Brand::website());
    addLink(tr("Get a reliable proxy at %1").arg(Brand::company()), Brand::proxyShopUrl(QStringLiteral("about")));
    addLink(tr("Source code"), Brand::sourceUrl());

    auto *license = new QLabel(tr("Free software under the GNU General Public License v3.0.") + QLatin1Char('\n') +
                                   QStringLiteral(BRAND_COPYRIGHT),
                               this);
    license->setWordWrap(true);
    ShellSetRole(license, "secondary");
    layout->addWidget(license);
    layout->addStretch(1);
}

void ShellAboutPage::setShellPalette(const ShellPalette &palette) {
    m_logo->setDark(palette.dark);
}
