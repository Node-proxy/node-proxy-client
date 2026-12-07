#include "include/ui/shell/ShellDialogs.h"

#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QHostAddress>
#include <QNetworkProxy>
#include <QRegularExpression>
#include <QTcpSocket>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <functional>
#include <memory>

#include "include/configs/sub/GroupUpdater.hpp"
#include "include/database/ProfilesRepo.h"
#include "include/engine/services/GroupService.h"
#include "include/engine/services/ImportService.h"
#include "include/engine/services/ProfileService.h"
#include "include/global/Brand.hpp"
#include "include/global/Configs.hpp"
#ifdef Q_OS_WIN
#include "include/sys/windows/GuardService.hpp"
#endif
#include "include/ui/shell/ShellController.h"
#include "include/ui/shell/ShellLists.h"
#include "include/ui/shell/ShellTheme.h"
#include "include/ui/shell/ShellWidgets.h"
#include "include/ui/utils/GuiUtils.hpp"

namespace {
    // The outcome of an import or a refresh as one line for the user.
    QString shellOutcomeText(const Subscription::UpdateOutcome &outcome) {
        if (!outcome.error.trimmed().isEmpty()) return outcome.error.trimmed();
        const QString summary = outcome.report.summary().trimmed();
        if (!summary.isEmpty()) return summary;
        return QCoreApplication::translate("ShellDialogs", "Nothing could be read from this text.");
    }

    void shellStyleDialog(QDialog *dialog) {
        dialog->setObjectName(QStringLiteral("ShellDialog"));
        ShellApplyWindowFont(dialog);
        ShellMarkWindow(dialog);
        dialog->setStyleSheet(ShellStyleSheet(ShellPalette::current()));
        ShellBackdrop::install(dialog);
    }

    // Buttons of the shell's dialogs take no keyboard focus (no focus frame after a click); Enter still hits the default one.
    void shellDialogButton(QPushButton *button) {
        ShellNoFocus(button);
        button->setCursor(Qt::PointingHandCursor);
        button->setAutoDefault(false);
    }

    // A server key or a subscription link, by its scheme.
    bool shellLooksLikeVpn(const QString &text) {
        static const QStringList schemes{QStringLiteral("vless://"), QStringLiteral("vmess://"), QStringLiteral("trojan://"),
                                         QStringLiteral("ss://"), QStringLiteral("ssr://"), QStringLiteral("hysteria://"),
                                         QStringLiteral("hysteria2://"), QStringLiteral("hy2://"), QStringLiteral("tuic://"),
                                         QStringLiteral("wireguard://"), QStringLiteral("wg://"), QStringLiteral("anytls://"),
                                         QStringLiteral("https://"), QStringLiteral("sn://"), QStringLiteral("nodeproxy://"),
                                         QStringLiteral("throne://")};
        for (const auto &scheme : schemes) {
            if (text.startsWith(scheme, Qt::CaseInsensitive)) return true;
        }
        return false;
    }
} // namespace

// ---------------------------------------------------------------------------------------------------------------------
// ShellProxyDialog

namespace {
    bool shellIsPort(const QString &text, int *port) {
        bool ok = false;
        const int value = text.trimmed().toInt(&ok);
        if (!ok || value < 1 || value > 65535) return false;
        if (port != nullptr) *port = value;
        return true;
    }

    // An IPv4/IPv6 address, a domain name or localhost.
    bool shellIsHost(const QString &text) {
        if (text.isEmpty() || text.size() > 253) return false;
        if (text.compare(QLatin1String("localhost"), Qt::CaseInsensitive) == 0) return true;
        if (text.contains(QLatin1Char(':'))) return !QHostAddress(text).isNull();
        if (!text.contains(QLatin1Char('.'))) return false;
        static const QRegularExpression ipv4(QStringLiteral("^\\d{1,3}(\\.\\d{1,3}){3}$"));
        if (ipv4.match(text).hasMatch()) return !QHostAddress(text).isNull();
        static const QRegularExpression domain(QStringLiteral("^([A-Za-z0-9_]([A-Za-z0-9_-]{0,61}[A-Za-z0-9_])?\\.)+[A-Za-z][A-Za-z0-9-]{0,62}$"));
        return domain.match(text).hasMatch();
    }

    // "host:port" or "[v6]:port".
    bool shellSplitHostPort(const QString &text, QString *host, int *port) {
        QString h;
        QString p;
        if (text.startsWith(QLatin1Char('['))) {
            const auto end = text.indexOf(QStringLiteral("]:"));
            if (end < 0) return false;
            h = text.mid(1, end - 1);
            p = text.mid(end + 2);
        } else {
            const auto colon = text.lastIndexOf(QLatin1Char(':'));
            if (colon <= 0) return false;
            h = text.left(colon);
            p = text.mid(colon + 1);
        }
        int value = 0;
        if (!shellIsHost(h) || !shellIsPort(p, &value)) return false;
        *host = h;
        *port = value;
        return true;
    }

    void shellSplitCredentials(const QString &text, ShellProxyInput *out) {
        auto colon = text.indexOf(QLatin1Char(':'));
        if (colon < 0) {
            static const QRegularExpression other(QStringLiteral("[;|,\\s]"));
            colon = text.indexOf(other);
        }
        const QString user = colon < 0 ? text : text.left(colon);
        const QString password = colon < 0 ? QString() : text.mid(colon + 1);
        out->user = QUrl::fromPercentEncoding(user.toUtf8());
        out->password = QUrl::fromPercentEncoding(password.toUtf8());
    }

    enum class ShellProbeResult { Socks5, Http, AuthFailed, NotAProxy, Unreachable };

    // Asks host:port whether it speaks `protocol` ("socks5" or "http") and accepts the credentials. done runs once, on this thread.
    void shellProbeProxy(QObject *context, const ShellProxyInput &input, const QString &protocol,
                         const std::function<void(ShellProbeResult)> &done) {
        auto *socket = new QTcpSocket(context);
        socket->setProxy(QNetworkProxy::NoProxy);
        auto *timer = new QTimer(socket);
        timer->setSingleShot(true);
        timer->setInterval(6000);
        const auto finished = std::make_shared<bool>(false);
        const auto buffer = std::make_shared<QByteArray>();
        const auto stage = std::make_shared<int>(0);
        const bool socks = protocol == QLatin1String("socks5");
        const auto finish = [socket, finished, done](ShellProbeResult result) {
            if (*finished) return;
            *finished = true;
            socket->abort();
            socket->deleteLater();
            done(result);
        };
        QObject::connect(timer, &QTimer::timeout, socket, [finish, stage] {
            finish(*stage == 0 ? ShellProbeResult::Unreachable : ShellProbeResult::NotAProxy);
        });
        QObject::connect(socket, &QAbstractSocket::errorOccurred, socket, [finish, stage](QAbstractSocket::SocketError) {
            finish(*stage == 0 ? ShellProbeResult::Unreachable : ShellProbeResult::NotAProxy);
        });
        QObject::connect(socket, &QAbstractSocket::connected, socket, [socket, stage, socks, input] {
            *stage = 1;
            if (socks) {
                // Greeting: no authentication, or login and password.
                socket->write(QByteArray::fromHex("05020002"));
                return;
            }
            QByteArray request = "CONNECT 1.1.1.1:443 HTTP/1.1\r\nHost: 1.1.1.1:443\r\n";
            if (!input.user.isEmpty()) {
                request += "Proxy-Authorization: Basic " + (input.user + QLatin1Char(':') + input.password).toUtf8().toBase64() + "\r\n";
            }
            request += "\r\n";
            socket->write(request);
        });
        QObject::connect(socket, &QIODevice::readyRead, socket, [socket, buffer, stage, socks, input, finish] {
            buffer->append(socket->readAll());
            if (socks) {
                if (buffer->size() < 2) return;
                const auto first = static_cast<unsigned char>(buffer->at(0));
                const auto second = static_cast<unsigned char>(buffer->at(1));
                if (*stage == 1) {
                    if (first != 0x05) return finish(ShellProbeResult::NotAProxy);
                    if (second == 0x00) return finish(ShellProbeResult::Socks5);
                    if (second != 0x02 || input.user.isEmpty()) return finish(ShellProbeResult::AuthFailed);
                    const QByteArray user = input.user.toUtf8().left(255);
                    const QByteArray password = input.password.toUtf8().left(255);
                    QByteArray auth;
                    auth.append(char(0x01));
                    auth.append(char(user.size()));
                    auth.append(user);
                    auth.append(char(password.size()));
                    auth.append(password);
                    buffer->clear();
                    *stage = 2;
                    socket->write(auth);
                    return;
                }
                return finish(second == 0x00 ? ShellProbeResult::Socks5 : ShellProbeResult::AuthFailed);
            }
            if (!buffer->startsWith("HTTP/")) {
                if (buffer->size() >= 5) finish(ShellProbeResult::NotAProxy);
                return;
            }
            const auto lineEnd = buffer->indexOf("\r\n");
            if (lineEnd < 0) return;
            const QList<QByteArray> parts = buffer->left(lineEnd).split(' ');
            const int code = parts.size() > 1 ? parts[1].toInt() : 0;
            finish(code == 407 ? ShellProbeResult::AuthFailed : ShellProbeResult::Http);
        });
        timer->start();
        socket->connectToHost(input.host, quint16(input.port));
    }
} // namespace

QString ShellProxyInput::link(const QString &linkScheme) const {
    const auto encode = [](const QString &text) { return QString::fromUtf8(QUrl::toPercentEncoding(text)); };
    QString credentials;
    if (!user.isEmpty()) {
        credentials = encode(user);
        if (!password.isEmpty()) credentials += QLatin1Char(':') + encode(password);
        credentials += QLatin1Char('@');
    }
    const QString shownHost = host.contains(QLatin1Char(':')) ? QLatin1Char('[') + host + QLatin1Char(']') : host;
    return linkScheme + QStringLiteral("://") + credentials + shownHost + QLatin1Char(':') + QString::number(port);
}

bool ShellProxyDialog::ParseProxyInput(const QString &input, ShellProxyInput *out) {
    ShellProxyInput result;
    QString text = input.trimmed();
    // Quotes around a copied value.
    while (text.size() >= 2 && QStringLiteral("\"'`").contains(text.front()) && text.back() == text.front()) text = text.mid(1, text.size() - 2).trimmed();
    if (text.isEmpty() || text.size() > 1000 || text.contains(QLatin1Char('\n'))) return false;

    static const QRegularExpression schemeRe(QStringLiteral("^([A-Za-z][A-Za-z0-9+.-]*)://"));
    if (const auto match = schemeRe.match(text); match.hasMatch()) {
        const QString scheme = match.captured(1).toLower();
        if (scheme.startsWith(QLatin1String("socks"))) {
            result.scheme = QStringLiteral("socks5");
        } else if (scheme == QLatin1String("http") || scheme == QLatin1String("https")) {
            result.scheme = QStringLiteral("http");
        } else {
            return false;
        }
        text = text.mid(match.capturedLength());
    }
    while (text.endsWith(QLatin1Char('/'))) text.chop(1);
    if (text.isEmpty()) return false;

    // login:password@host:port, or host:port@login:password.
    if (const auto at = text.lastIndexOf(QLatin1Char('@')); at > 0) {
        const QString left = text.left(at);
        const QString right = text.mid(at + 1);
        if (shellSplitHostPort(right, &result.host, &result.port)) {
            shellSplitCredentials(left, &result);
            *out = result;
            return true;
        }
        if (shellSplitHostPort(left, &result.host, &result.port)) {
            shellSplitCredentials(right, &result);
            *out = result;
            return true;
        }
    }

    // Separated fields: host:port, host:port:login:password, login:password:host:port, with : ; | , or spaces.
    QString rest = text;
    QString v6;
    static const QRegularExpression bracket(QStringLiteral("^\\[([^\\]]+)\\](.*)$"));
    if (const auto match = bracket.match(text); match.hasMatch()) {
        v6 = match.captured(1);
        rest = match.captured(2);
    }
    static const QRegularExpression separators(QStringLiteral("[\\s:;|,]+"));
    QStringList tokens = rest.split(separators, Qt::SkipEmptyParts);
    if (!v6.isEmpty()) {
        if (QHostAddress(v6).isNull()) return false;
        tokens.prepend(v6);
    }
    for (auto &token : tokens) token = token.trimmed();
    if (tokens.size() < 2) return false;
    if (shellIsHost(tokens[0]) && shellIsPort(tokens[1], &result.port)) {
        result.host = tokens[0];
        if (tokens.size() >= 3) result.user = tokens[2];
        // A password with separators in it.
        if (tokens.size() >= 4) result.password = tokens.mid(3).join(QLatin1Char(':'));
        *out = result;
        return true;
    }
    if (tokens.size() == 4 && shellIsHost(tokens[2]) && shellIsPort(tokens[3], &result.port)) {
        result.host = tokens[2];
        result.user = tokens[0];
        result.password = tokens[1];
        *out = result;
        return true;
    }
    return false;
}

ShellProxyDialog::ShellProxyDialog(ShellController *controller, int profileId, bool makeActive, QWidget *parent)
    : QDialog(parent), m_controller(controller), m_profileId(profileId), m_makeActive(makeActive) {
    shellStyleDialog(this);
    setWindowTitle(profileId >= 0 ? tr("Edit proxy") : tr("Add your proxy"));
    setMinimumWidth(470);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(22, 20, 22, 18);
    layout->setSpacing(10);

    auto *title = new QLabel(profileId >= 0 ? tr("Edit proxy") : tr("Add your proxy"), this);
    ShellSetFontPx(title, 18, true);
    layout->addWidget(title);

    auto *hint = new QLabel(tr("All your traffic leaves through this proxy. Paste it in any form: the app recognises it."), this);
    hint->setWordWrap(true);
    ShellSetRole(hint, "secondary");
    layout->addWidget(hint);

    m_input = new QLineEdit(this);
    m_input->setPlaceholderText(QStringLiteral("203.0.113.5:1080:login:password"));
    m_input->setClearButtonEnabled(true);
    connect(m_input, &QLineEdit::textEdited, this, [this] {
        m_error->hide();
        m_status->hide();
    });

    auto *paste = new QPushButton(tr("Paste"), this);
    shellDialogButton(paste);
    connect(paste, &QPushButton::clicked, this, [this] {
        m_input->setText(QApplication::clipboard()->text().trimmed());
        m_error->hide();
        m_input->setFocus();
    });
    auto *inputRow = new QHBoxLayout;
    inputRow->addWidget(m_input, 1);
    inputRow->addWidget(paste);
    layout->addLayout(inputRow);

    m_type = new ShellSegmented({tr("Auto"), QStringLiteral("SOCKS5"), QStringLiteral("HTTP")}, this);
    m_type->setShellPalette(ShellPalette::current());
    m_type->setCurrentIndex(0, false);
    m_type->setFixedWidth(260);
    auto *typeLabel = new QLabel(tr("Proxy type:"), this);
    ShellSetRole(typeLabel, "secondary");
    auto *typeRow = new QHBoxLayout;
    typeRow->addWidget(typeLabel);
    typeRow->addWidget(m_type);
    typeRow->addStretch(1);
    layout->addLayout(typeRow);

    m_error = new QLabel(this);
    m_error->setWordWrap(true);
    m_error->setTextFormat(Qt::PlainText);
    ShellSetRole(m_error, "error");
    m_error->hide();
    layout->addWidget(m_error);

    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    ShellSetRole(m_status, "secondary");
    m_status->hide();
    layout->addWidget(m_status);

    m_formats = new QLabel(tr("Accepted forms:") + QLatin1Char('\n') +
                               QStringLiteral("  host:port\n  host:port:login:password\n  login:password@host:port\n  login:password:host:port\n"
                                              "  socks5://login:password@host:port\n  http://login:password@host:port\n") +
                               tr("Instead of \":\" you may use \";\", \"|\", \",\" or a space."),
                           this);
    m_formats->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_formats->setWordWrap(true);
    ShellSetRole(m_formats, "secondary");
    ShellSetFontPx(m_formats, 12);
    layout->addWidget(m_formats);

    auto *shop = new QPushButton(tr("No proxy yet? Get a reliable one at %1").arg(Brand::company()), this);
    ShellSetRole(shop, "link");
    shellDialogButton(shop);
    connect(shop, &QPushButton::clicked, this, [] {
        QDesktopServices::openUrl(QUrl(Brand::proxyShopUrl(QStringLiteral("onboarding"))));
    });
    layout->addWidget(shop);

    layout->addStretch(1);
    auto *buttons = new QHBoxLayout;
    buttons->addStretch(1);
    m_cancel = new QPushButton(tr("Cancel"), this);
    shellDialogButton(m_cancel);
    connect(m_cancel, &QPushButton::clicked, this, &ShellProxyDialog::reject);
    m_save = new QPushButton(tr("Save"), this);
    ShellSetRole(m_save, "primary");
    shellDialogButton(m_save);
    m_save->setDefault(true);
    connect(m_save, &QPushButton::clicked, this, &ShellProxyDialog::submit);
    connect(m_input, &QLineEdit::returnPressed, this, &ShellProxyDialog::submit);
    buttons->addWidget(m_cancel);
    buttons->addWidget(m_save);
    layout->addLayout(buttons);

    if (profileId >= 0) {
        if (const auto profile = Configs::dataManager->profilesRepo->GetProfile(profileId);
            profile != nullptr && profile->outbound != nullptr) {
            m_input->setText(profile->outbound->ExportToLink());
            m_type->setCurrentIndex(profile->type == QLatin1String("http") ? 2 : 1, false);
        }
    } else {
        // A proxy copied a moment ago is most likely the one to add.
        const QString clip = QApplication::clipboard()->text().trimmed();
        ShellProxyInput parsed;
        if (!clip.isEmpty() && clip.size() < 500 && ParseProxyInput(clip, &parsed)) m_input->setText(clip);
    }
    m_input->setFocus();
}

void ShellProxyDialog::submit() {
    if (m_busy) return;
    const QString text = m_input->text().trimmed();
    if (text.isEmpty()) {
        showError(tr("Paste your proxy first."), true);
        return;
    }
    ShellProxyInput input;
    if (!ParseProxyInput(text, &input)) {
        showError(tr("Could not recognise the proxy in this text. Check it and paste it in one of the forms below."), true);
        m_input->setFocus();
        m_input->selectAll();
        return;
    }
    m_error->hide();
    m_notice.clear();

    // A type chosen by hand wins; then the one the text names; else ask the proxy: SOCKS5 first, then HTTP.
    const int manual = m_type->currentIndex();
    if (manual == 1 || manual == 2) {
        save(input.link(manual == 2 ? QStringLiteral("http") : QStringLiteral("socks5")), {});
        return;
    }
    if (!input.scheme.isEmpty()) {
        save(input.link(input.scheme), {});
        return;
    }

    setBusy(true, tr("Checking the proxy type…"));
    QPointer<ShellProxyDialog> self(this);
    shellProbeProxy(this, input, QStringLiteral("socks5"), [self, input](ShellProbeResult socks) {
        if (self.isNull()) return;
        switch (socks) {
            case ShellProbeResult::Socks5:
                self->setBusy(false);
                self->save(input.link(QStringLiteral("socks5")), {});
                return;
            case ShellProbeResult::AuthFailed:
                self->setBusy(false);
                self->showError(tr("The SOCKS5 proxy answered, but did not accept the login or password."));
                return;
            case ShellProbeResult::Unreachable:
                // Nothing answers at this address now (or the internet is blocked): keep the preferred type.
                self->setBusy(false);
                self->save(input.link(QStringLiteral("socks5")),
                           tr("The proxy could not be reached to check its type, so it was saved as SOCKS5. If it does not work, "
                              "edit it and choose HTTP."));
                return;
            case ShellProbeResult::Http:
            case ShellProbeResult::NotAProxy:
                break;
        }
        shellProbeProxy(self.data(), input, QStringLiteral("http"), [self, input](ShellProbeResult http) {
            if (self.isNull()) return;
            self->setBusy(false);
            switch (http) {
                case ShellProbeResult::Http:
                    self->save(input.link(QStringLiteral("http")), {});
                    break;
                case ShellProbeResult::AuthFailed:
                    self->showError(tr("The HTTP proxy answered, but did not accept the login or password."));
                    break;
                case ShellProbeResult::Unreachable:
                    self->save(input.link(QStringLiteral("socks5")),
                               tr("The proxy could not be reached to check its type, so it was saved as SOCKS5. If it does not "
                                  "work, edit it and choose HTTP."));
                    break;
                case ShellProbeResult::Socks5:
                case ShellProbeResult::NotAProxy:
                    self->showError(tr("Something answers at this address, but it is neither a SOCKS5 nor an HTTP proxy. "
                                       "Check the address and the port."),
                                    true);
                    break;
            }
        });
    });
}

void ShellProxyDialog::save(const QString &link, const QString &notice) {
    m_notice = notice;
    const QString newType = link.startsWith(QLatin1String("http")) ? QStringLiteral("http") : QStringLiteral("socks");

    if (m_profileId >= 0) {
        const auto profile = Configs::dataManager->profilesRepo->GetProfile(m_profileId);
        if (profile != nullptr && profile->type == newType) {
            Engine::ProfileService::ConfigInput configInput;
            configInput.link = link;
            Engine::ProfileService::ConfigApplied applied;
            if (const auto refusal = Engine::ProfileService::ApplyConfig(m_profileId, configInput, &applied)) {
                showError(refusal->message);
                return;
            }
            finish(m_profileId);
            return;
        }
    }

    QString groupError;
    const int gid = ShellController::localGroupId(&groupError);
    if (gid < 0) {
        showError(groupError);
        return;
    }
    setBusy(true, tr("Saving…"));
    QPointer<ShellProxyDialog> self(this);
    Engine::ImportService::Request request;
    request.source = Engine::ImportService::Source::Text;
    request.payload = link;
    request.groupId = gid;
    const auto refusal = Engine::ImportService::Import(request, [self](const Subscription::UpdateOutcome &outcome) {
        if (self.isNull()) return;
        self->setBusy(false);
        if (!outcome.ok() || outcome.addedIds.isEmpty()) {
            self->showError(shellOutcomeText(outcome));
            return;
        }
        self->finish(outcome.addedIds.first());
    });
    if (refusal) {
        setBusy(false);
        showError(ImportTargetRefusalText(*refusal));
    }
}

void ShellProxyDialog::finish(int profileId) {
    m_savedId = profileId;
    if (m_makeActive && m_controller != nullptr) {
        QString error;
        if (!m_controller->setLandingProxy(profileId, &error)) {
            showError(tr("The proxy was saved, but could not be selected: %1").arg(error));
            return;
        }
    }
    if (!m_notice.isEmpty()) ShellAlert(this, tr("Proxy saved"), m_notice);
    accept();
}

void ShellProxyDialog::setBusy(bool busy, const QString &status) {
    m_busy = busy;
    m_save->setEnabled(!busy);
    m_cancel->setEnabled(!busy);
    m_input->setEnabled(!busy);
    m_type->setEnabled(!busy);
    m_status->setText(status);
    m_status->setVisible(busy && !status.isEmpty());
}

void ShellProxyDialog::showError(const QString &text, bool showFormats) {
    m_error->setText(text);
    m_error->setVisible(!text.isEmpty());
    if (showFormats) {
        m_formats->show();
        ShellFadeIn(m_formats, 300);
    }
}

void ShellProxyDialog::reject() {
    // A check or an import in flight reports back into this dialog.
    if (m_busy) return;
    QDialog::reject();
}

// ---------------------------------------------------------------------------------------------------------------------
// ShellAddVpnDialog

ShellAddVpnDialog::ShellAddVpnDialog(ShellController *controller, QWidget *parent) : QDialog(parent), m_controller(controller) {
    shellStyleDialog(this);
    setWindowTitle(tr("Add your VPN"));
    setMinimumWidth(460);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 20, 20, 20);
    layout->setSpacing(10);

    auto *title = new QLabel(tr("Add your VPN"), this);
    ShellSetFontPx(title, 18, true);
    layout->addWidget(title);

    auto *hint = new QLabel(tr("Paste the subscription link or the server key you got from your VPN provider "
                               "(it starts with https://, vless://, vmess://, trojan://, ss:// and so on)."),
                            this);
    hint->setWordWrap(true);
    ShellSetRole(hint, "secondary");
    layout->addWidget(hint);

    m_input = new QPlainTextEdit(this);
    m_input->setPlaceholderText(QStringLiteral("https://…  /  vless://…"));
    m_input->setMinimumHeight(110);
    layout->addWidget(m_input, 1);

    auto *paste = new QPushButton(tr("Paste"), this);
    shellDialogButton(paste);
    connect(paste, &QPushButton::clicked, this, [this] {
        m_input->setPlainText(QApplication::clipboard()->text().trimmed());
        m_input->setFocus();
    });
    auto *pasteRow = new QHBoxLayout;
    pasteRow->addWidget(paste);
    pasteRow->addStretch(1);
    layout->addLayout(pasteRow);

    m_error = new QLabel(this);
    m_error->setWordWrap(true);
    m_error->setTextFormat(Qt::PlainText);
    ShellSetRole(m_error, "error");
    m_error->hide();
    layout->addWidget(m_error);

    if (Brand::hasVpnRecommendation()) {
        auto *shop = new QPushButton(tr("No VPN yet? Get one here"), this);
        ShellSetRole(shop, "link");
        shellDialogButton(shop);
        connect(shop, &QPushButton::clicked, this, [] { QDesktopServices::openUrl(QUrl(Brand::vpnShopUrl())); });
        layout->addWidget(shop);
    }

    auto *buttons = new QHBoxLayout;
    buttons->addStretch(1);
    m_cancel = new QPushButton(tr("Cancel"), this);
    shellDialogButton(m_cancel);
    connect(m_cancel, &QPushButton::clicked, this, &ShellAddVpnDialog::reject);
    m_add = new QPushButton(tr("Add"), this);
    ShellSetRole(m_add, "primary");
    shellDialogButton(m_add);
    m_add->setDefault(true);
    connect(m_add, &QPushButton::clicked, this, &ShellAddVpnDialog::submit);
    buttons->addWidget(m_cancel);
    buttons->addWidget(m_add);
    layout->addLayout(buttons);

    // A key or a subscription link copied a moment ago is most likely the one to add.
    const QString clip = QApplication::clipboard()->text().trimmed();
    if (!clip.isEmpty() && clip.size() < 100000 && shellLooksLikeVpn(clip)) m_input->setPlainText(clip);
    m_input->setFocus();
}

void ShellAddVpnDialog::submit() {
    if (m_busy) return;
    const QString text = m_input->toPlainText().trimmed();
    if (text.isEmpty()) {
        showError(tr("Paste a subscription link or a server key first."));
        return;
    }
    bool oneLine = true;
    for (const QChar c : text) {
        if (c.isSpace()) {
            oneLine = false;
            break;
        }
    }
    const QUrl url(text);
    const bool web = oneLine && (text.startsWith(QLatin1String("https://"), Qt::CaseInsensitive) ||
                                 text.startsWith(QLatin1String("http://"), Qt::CaseInsensitive));
    // http://user:pass@host:port is a proxy link, not a subscription.
    const bool proxyLink = web && !url.userName().isEmpty() && (url.path().isEmpty() || url.path() == QLatin1String("/"));
    QPointer<ShellAddVpnDialog> self(this);

    if (web && !proxyLink) {
        Engine::GroupService::NewGroup spec;
        spec.name = url.host().isEmpty() ? tr("Subscription") : url.host();
        spec.url = text;
        int gid = -1;
        if (const auto refusal = Engine::GroupService::Add(spec, &gid)) {
            showError(refusal->message);
            return;
        }
        setBusy(true);
        const auto refusal = Engine::GroupService::Update(gid, [self](const Subscription::UpdateOutcome &outcome) {
            if (self.isNull()) return;
            self->setBusy(false);
            if (!outcome.ok()) {
                self->showError(tr("The subscription was saved, but its servers could not be loaded: %1").arg(shellOutcomeText(outcome)));
                return;
            }
            self->accept();
        });
        if (refusal) {
            setBusy(false);
            showError(refusal->message);
        }
        return;
    }

    QString groupError;
    const int gid = ShellController::localGroupId(&groupError);
    if (gid < 0) {
        showError(groupError);
        return;
    }
    setBusy(true);
    Engine::ImportService::Request request;
    request.source = Engine::ImportService::Source::Text;
    request.payload = text;
    request.groupId = gid;
    const auto refusal = Engine::ImportService::Import(request, [self](const Subscription::UpdateOutcome &outcome) {
        if (self.isNull()) return;
        self->setBusy(false);
        if (!outcome.ok() || outcome.addedIds.isEmpty()) {
            self->showError(shellOutcomeText(outcome));
            return;
        }
        self->accept();
    });
    if (refusal) {
        setBusy(false);
        showError(ImportTargetRefusalText(*refusal));
    }
}

void ShellAddVpnDialog::setBusy(bool busy) {
    m_busy = busy;
    m_add->setEnabled(!busy);
    m_cancel->setEnabled(!busy);
    m_input->setReadOnly(busy);
    m_add->setText(busy ? tr("Adding…") : tr("Add"));
}

void ShellAddVpnDialog::showError(const QString &text) {
    m_error->setText(text);
    m_error->setVisible(!text.isEmpty());
}

void ShellAddVpnDialog::reject() {
    if (m_busy) return;
    QDialog::reject();
}

// ---------------------------------------------------------------------------------------------------------------------
// ShellAlert, ShellConfirm

namespace {
    bool shellAsk(QWidget *parent, const QString &title, const QString &text, const QString &yesText, const QString &noText, bool destructive,
                  bool *dontAskAgain = nullptr) {
        QDialog dialog(parent);
        shellStyleDialog(&dialog);
        dialog.setWindowTitle(title);
        dialog.setMinimumWidth(380);
        dialog.setMaximumWidth(520);
        auto *layout = new QVBoxLayout(&dialog);
        layout->setContentsMargins(22, 20, 22, 18);
        layout->setSpacing(10);
        auto *heading = new QLabel(title, &dialog);
        ShellSetFontPx(heading, 17, true);
        heading->setWordWrap(true);
        auto *body = new QLabel(text, &dialog);
        body->setWordWrap(true);
        body->setTextFormat(Qt::PlainText);
        ShellSetRole(body, "secondary");
        ShellSetFontPx(body, 13);
        layout->addWidget(heading);
        layout->addWidget(body);
        ShellToggle *dontAsk = nullptr;
        if (dontAskAgain != nullptr) {
            auto *row = new QHBoxLayout;
            row->setSpacing(10);
            dontAsk = new ShellToggle(&dialog);
            dontAsk->setShellPalette(ShellPalette::current());
            auto *label = new QLabel(QCoreApplication::translate("ShellDialogs", "Don't ask again (can be changed in the settings)"), &dialog);
            label->setWordWrap(true);
            ShellSetFontPx(label, 12);
            row->addWidget(dontAsk, 0, Qt::AlignVCenter);
            row->addWidget(label, 1);
            layout->addSpacing(4);
            layout->addLayout(row);
        }
        layout->addSpacing(6);
        auto *buttons = new QHBoxLayout;
        buttons->addStretch(1);
        if (!noText.isEmpty()) {
            auto *no = new QPushButton(noText, &dialog);
            shellDialogButton(no);
            QObject::connect(no, &QPushButton::clicked, &dialog, &QDialog::reject);
            buttons->addWidget(no);
        }
        auto *yes = new QPushButton(yesText, &dialog);
        ShellSetRole(yes, destructive ? "danger" : "primary");
        shellDialogButton(yes);
        yes->setDefault(true);
        QObject::connect(yes, &QPushButton::clicked, &dialog, &QDialog::accept);
        buttons->addWidget(yes);
        layout->addLayout(buttons);
        const bool accepted = dialog.exec() == QDialog::Accepted;
        if (dontAskAgain != nullptr) *dontAskAgain = accepted && dontAsk->isChecked();
        return accepted;
    }
} // namespace

void ShellAlert(QWidget *parent, const QString &title, const QString &text) {
    shellAsk(parent, title, text, QCoreApplication::translate("ShellDialogs", "OK"), {}, false);
}

bool ShellConfirm(QWidget *parent, const QString &title, const QString &text, const QString &yesText, bool destructive,
                  bool *dontAskAgain) {
    return shellAsk(parent, title, text, yesText, QCoreApplication::translate("ShellDialogs", "Cancel"), destructive, dontAskAgain);
}

// ---------------------------------------------------------------------------------------------------------------------
// ShellServerPickerDialog, ShellProxyPickerDialog

namespace {
    QVBoxLayout *shellPickerLayout(QDialog *dialog, const QString &title, const QString &hint) {
        shellStyleDialog(dialog);
        dialog->setWindowTitle(title);
        dialog->setFixedSize(440, 580);
        auto *layout = new QVBoxLayout(dialog);
        layout->setContentsMargins(20, 18, 20, 16);
        layout->setSpacing(6);
        auto *heading = new QLabel(title, dialog);
        ShellSetFontPx(heading, 19, true);
        // A hint only where it says something the list does not.
        auto *sub = new QLabel(hint, dialog);
        sub->setVisible(!hint.isEmpty());
        sub->setWordWrap(true);
        ShellSetRole(sub, "secondary");
        layout->addWidget(heading);
        layout->addWidget(sub);
        layout->addSpacing(6);
        return layout;
    }
} // namespace

ShellServerPickerDialog::ShellServerPickerDialog(ShellController *controller, QWidget *parent) : QDialog(parent) {
    auto *layout = shellPickerLayout(this, tr("VPN server"), QString());
    auto *browser = new ShellServerBrowser(controller, true, this);
    layout->addWidget(browser, 1);
    connect(browser, &ShellServerBrowser::serverChosen, this, [this](int) {
        // A moment to see the check mark move.
        QTimer::singleShot(160, this, &QDialog::accept);
    });
}

namespace {
    // "Remove node" at the bottom of a node's picker.
    void shellAddRemoveNode(QDialog *dialog, QVBoxLayout *layout, bool *removed) {
        auto *remove = new QPushButton(QCoreApplication::translate("ShellDialogs", "Remove node"), dialog);
        ShellSetRole(remove, "stop");
        shellDialogButton(remove);
        QObject::connect(remove, &QPushButton::clicked, dialog, [dialog, removed] {
            *removed = true;
            dialog->accept();
        });
        auto *row = new QHBoxLayout;
        row->addStretch(1);
        row->addWidget(remove);
        row->addStretch(1);
        layout->addLayout(row);
    }
} // namespace

ShellServerPickerDialog::ShellServerPickerDialog(ShellController *controller, int currentId, const QSet<int> &excluded, QWidget *parent,
                                                 const QString &title, bool removable)
    : QDialog(parent) {
    auto *layout = shellPickerLayout(this, title, QString());
    auto *browser = new ShellServerBrowser(controller, true, this);
    browser->setPickMode(currentId, excluded);
    layout->addWidget(browser, 1);
    connect(browser, &ShellServerBrowser::serverChosen, this, [this](int id) {
        m_chosen = id;
        QTimer::singleShot(160, this, &QDialog::accept);
    });
    if (removable) shellAddRemoveNode(this, layout, &m_removed);
}

ShellProxyPickerDialog::ShellProxyPickerDialog(ShellController *controller, int currentId, QWidget *parent, const QString &title,
                                               bool removable)
    : QDialog(parent) {
    auto *layout = shellPickerLayout(this, title, QString());
    auto *browser = new ShellProxyBrowser(controller, true, this);
    browser->setPickMode(currentId);
    layout->addWidget(browser, 1);
    connect(browser, &ShellProxyBrowser::proxyChosen, this, [this](int id) {
        m_chosen = id;
        QTimer::singleShot(160, this, &QDialog::accept);
    });
    if (removable) shellAddRemoveNode(this, layout, &m_removed);
}

ShellNodeTypeDialog::ShellNodeTypeDialog(const QString &title, bool proxyAllowed, QWidget *parent) : QDialog(parent) {
    shellStyleDialog(this);
    setWindowTitle(title);
    setFixedSize(400, 290);
    const ShellPalette palette = ShellPalette::current();
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 18, 20, 16);
    layout->setSpacing(10);
    auto *heading = new QLabel(title, this);
    ShellSetFontPx(heading, 19, true);
    layout->addWidget(heading);
    layout->addSpacing(4);

    auto *vpn = new ShellRowCard(this);
    vpn->setShellPalette(palette);
    vpn->setContent(ShellGlyph::Shield, tr("From a subscription or by a key"), tr("VPN server"));
    connect(vpn, &QAbstractButton::clicked, this, [this] {
        m_proxy = false;
        accept();
    });
    layout->addWidget(vpn);

    auto *proxy = new ShellRowCard(this);
    proxy->setShellPalette(palette);
    proxy->setContent(ShellGlyph::Server,
                      proxyAllowed ? tr("HTTP or SOCKS5, always the last node") : tr("Already in the chain: a chain has only one proxy"),
                      tr("Proxy"));
    proxy->setEnabled(proxyAllowed);
    connect(proxy, &QAbstractButton::clicked, this, [this] {
        m_proxy = true;
        accept();
    });
    layout->addWidget(proxy);
    layout->addStretch(1);

    auto *cancel = new QPushButton(tr("Cancel"), this);
    shellDialogButton(cancel);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    auto *row = new QHBoxLayout;
    row->addStretch(1);
    row->addWidget(cancel);
    layout->addLayout(row);
}

ShellProxyPickerDialog::ShellProxyPickerDialog(ShellController *controller, QWidget *parent) : QDialog(parent) {
    auto *layout = shellPickerLayout(this, tr("Your proxy"), QString());
    auto *browser = new ShellProxyBrowser(controller, true, this);
    layout->addWidget(browser, 1);
    connect(browser, &ShellProxyBrowser::proxyChosen, this, [this](int) { QTimer::singleShot(160, this, &QDialog::accept); });
}

void ShellAskKillSwitchIfNeeded() {
#ifdef Q_OS_WIN
    auto &settings = Configs::dataManager->settingsRepo;
    if (settings->kill_switch_asked || Sys::GuardService::IsInstalledCopy()) return;
    const bool block = shellAsk(nullptr, QCoreApplication::translate("ShellDialogs", "Protection against leaks"),
                                QCoreApplication::translate("ShellDialogs",
                                                            "If the VPN or the proxy stops working while you are connected, block the "
                                                            "internet so nothing goes out directly?\n\nWhile you are not connected, the "
                                                            "internet always works. You can change this in Settings."),
                                QCoreApplication::translate("ShellDialogs", "Block"),
                                QCoreApplication::translate("ShellDialogs", "Don't block"), false, nullptr);
    settings->kill_switch = block;
    settings->kill_switch_asked = true;
    settings->Save();
#endif
}

// ---------------------------------------------------------------------------------------------------------------------
// ShellLanguageDialog

namespace {
    // Settings language values (GuiStartup::TranslationLocale).
    constexpr int kShellLanguageEnglish = 1;
    constexpr int kShellLanguageRussian = 4;
} // namespace

ShellLanguageDialog::ShellLanguageDialog() : QDialog(nullptr) {
    shellStyleDialog(this);
    // Not translated: the translator is not loaded yet.
    setWindowTitle(Brand::name());
    setFixedSize(380, 330);
    const ShellPalette palette = ShellPalette::current();
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(26, 24, 26, 22);
    layout->setSpacing(10);
    auto *logo = new ShellLogo(30, this);
    logo->setDark(palette.dark);
    auto *logoRow = new QHBoxLayout;
    logoRow->addStretch(1);
    logoRow->addWidget(logo);
    logoRow->addStretch(1);
    layout->addLayout(logoRow);
    layout->addSpacing(6);
    auto *heading = new QLabel(QStringLiteral("Выберите язык  ·  Choose your language"), this);
    heading->setAlignment(Qt::AlignCenter);
    ShellSetFontPx(heading, 15, true);
    layout->addWidget(heading);
    layout->addSpacing(4);

    const auto addChoice = [this, layout, &palette](const QString &title, const QString &caption, int language, ShellFlag flag) {
        auto *card = new ShellRowCard(this);
        card->setShellPalette(palette);
        card->setContent(ShellGlyph::Language, caption, title);
        card->setFlag(flag);
        connect(card, &QAbstractButton::clicked, this, [this, language] {
            m_language = language;
            accept();
        });
        layout->addWidget(card);
    };
    addChoice(QStringLiteral("Русский"), QStringLiteral("Russian"), kShellLanguageRussian, ShellFlag::Russia);
    addChoice(QStringLiteral("English"), QStringLiteral("Английский"), kShellLanguageEnglish, ShellFlag::UnitedKingdom);
    layout->addStretch(1);
    auto *note = new QLabel(QStringLiteral("Можно изменить в настройках  ·  You can change it in the settings"), this);
    note->setAlignment(Qt::AlignCenter);
    note->setWordWrap(true);
    ShellSetRole(note, "secondary");
    ShellSetFontPx(note, 11);
    layout->addWidget(note);
}

bool ShellLanguageDialog::AskIfNeeded() {
    auto &settings = Configs::dataManager->settingsRepo;
    if (settings->language_chosen) return false;
    ShellLanguageDialog dialog;
    dialog.exec();
    int language = dialog.m_language;
    if (language == 0) {
        // Closed without a choice: the system language when it is Russian, else English.
        language = QLocale::system().language() == QLocale::Russian ? kShellLanguageRussian : kShellLanguageEnglish;
    }
    settings->language = language;
    settings->language_chosen = true;
    settings->Save();
    return true;
}
