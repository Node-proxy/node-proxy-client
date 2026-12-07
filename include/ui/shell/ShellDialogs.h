#pragma once

#include <QDialog>
#include <QSet>
#include <QString>

class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class ShellController;
class ShellSegmented;

// A proxy read from whatever the user pasted.
struct ShellProxyInput {
    // "socks5", "http", or empty when the text does not say.
    QString scheme;
    QString host;
    int port = 0;
    QString user;
    QString password;

    // scheme://user:password@host:port with the given scheme.
    QString link(const QString &scheme) const;
};

// Adds or edits an HTTP/SOCKS5 proxy pasted in any common form (any separator, credentials before or after the address,
// with or without a scheme). Without a scheme and with "Auto" chosen, the proxy is asked whether it speaks SOCKS5, then
// HTTP. Saved through the regular import path, then (optionally) made the landing proxy.
class ShellProxyDialog : public QDialog {
    Q_OBJECT

public:
    // profileId < 0 adds a new proxy.
    ShellProxyDialog(ShellController *controller, int profileId, bool makeActive, QWidget *parent = nullptr);

    // The saved proxy, -1 until accepted.
    int savedProfileId() const { return m_savedId; }

    // Reads a proxy from any common form; false when it cannot.
    static bool ParseProxyInput(const QString &input, ShellProxyInput *out);

    void reject() override;

private:
    void submit();

    // Saves `link` (a share link with its scheme).
    void save(const QString &link, const QString &notice);

    void finish(int profileId);

    void setBusy(bool busy, const QString &status = {});

    void showError(const QString &text, bool showFormats = false);

    ShellController *m_controller;
    int m_profileId;
    bool m_makeActive;
    int m_savedId = -1;
    bool m_busy = false;
    QString m_notice;
    QLineEdit *m_input = nullptr;
    ShellSegmented *m_type = nullptr;
    QLabel *m_formats = nullptr;
    QLabel *m_error = nullptr;
    QLabel *m_status = nullptr;
    QPushButton *m_save = nullptr;
    QPushButton *m_cancel = nullptr;
};

// Adds VPN servers: a subscription address (http/https URL), or one or more server keys / links / a config text.
class ShellAddVpnDialog : public QDialog {
    Q_OBJECT

public:
    explicit ShellAddVpnDialog(ShellController *controller, QWidget *parent = nullptr);

    void reject() override;

private:
    void submit();

    void setBusy(bool busy);

    void showError(const QString &text);

    ShellController *m_controller;
    bool m_busy = false;
    QPlainTextEdit *m_input = nullptr;
    QLabel *m_error = nullptr;
    QPushButton *m_add = nullptr;
    QPushButton *m_cancel = nullptr;
};

// A message in the window's style.
void ShellAlert(QWidget *parent, const QString &title, const QString &text);

// A yes/no question in the window's style; true for yes. destructive paints the yes button red. With dontAskAgain, a
// "Don't ask again" switch is shown and its state returned there (on yes).
bool ShellConfirm(QWidget *parent, const QString &title, const QString &text, const QString &yesText, bool destructive = false,
                  bool *dontAskAgain = nullptr);

// A copy without the guard service (portable), first start only, after the translator is loaded: asks whether to block the
// internet when the VPN or the proxy stops working, and saves the answer (kill_switch, kill_switch_asked).
void ShellAskKillSwitchIfNeeded();

// Chooses the VPN server (and adds, tests, updates).
class ShellServerPickerDialog : public QDialog {
    Q_OBJECT

public:
    explicit ShellServerPickerDialog(ShellController *controller, QWidget *parent = nullptr);

    // For one node of the chain, titled `title`: nothing is selected; chosenId() has the answer after accept, or removed()
    // when the user took the node out (offered with removable).
    ShellServerPickerDialog(ShellController *controller, int currentId, const QSet<int> &excluded, QWidget *parent,
                            const QString &title, bool removable);

    int chosenId() const { return m_chosen; }

    bool removed() const { return m_removed; }

private:
    int m_chosen = -1;
    bool m_removed = false;
};

// Chooses the proxy in use (and adds, edits, deletes, checks UDP).
class ShellProxyPickerDialog : public QDialog {
    Q_OBJECT

public:
    explicit ShellProxyPickerDialog(ShellController *controller, QWidget *parent = nullptr);

    // For the proxy node of the chain: chosenId() has the answer after accept, or removed() (offered with removable).
    ShellProxyPickerDialog(ShellController *controller, int currentId, QWidget *parent, const QString &title, bool removable);

    int chosenId() const { return m_chosen; }

    bool removed() const { return m_removed; }

private:
    int m_chosen = -1;
    bool m_removed = false;
};

// What a new node of the chain is: a VPN server or a proxy (offered only while the chain has none).
class ShellNodeTypeDialog : public QDialog {
    Q_OBJECT

public:
    ShellNodeTypeDialog(const QString &title, bool proxyAllowed, QWidget *parent);

    // After accept.
    bool proxyChosen() const { return m_proxy; }

private:
    bool m_proxy = false;
};

// The language question of the very first start, before the translator is loaded.
class ShellLanguageDialog : public QDialog {
    Q_OBJECT

public:
    // Asks once and saves the answer (settings language and language_chosen); true when it asked (the first start).
    static bool AskIfNeeded();

private:
    ShellLanguageDialog();

    int m_language = 0;
};
