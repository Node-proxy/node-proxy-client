#pragma once

#include <QColor>
#include <QList>
#include <QListWidget>
#include <QString>
#include <QSet>
#include <QWidget>

#include "include/ui/shell/ShellTheme.h"

class QLabel;
class QLineEdit;
class QPushButton;
class ShellController;

// One row of a ShellItemList: a group header, or an item with a round country flag, a title, a subtitle, the ping (text and
// signal bars), a badge and a radio mark.
struct ShellListRow {
    // Edit is always shown, Delete on hover; Refresh is a header's button.
    enum Action { NoActions = 0, EditAction = 1, DeleteAction = 2, RefreshAction = 4, DeleteGroupAction = 8 };

    // A profile id; a group id for a header.
    int id = -1;
    bool header = false;
    QString title;
    QString subtitle;
    // ISO code for the flag; empty shows `glyph`.
    QString country;
    ShellGlyph glyph = ShellGlyph::Server;
    QString right;
    QColor rightColor;
    // > 0 draws signal bars next to `right`.
    int latency = 0;
    QString badge;
    QColor badgeColor;
    // Headers: a note on the right ("updated today at 09:12").
    QString headerNote;
    // The chosen one: a filled radio mark.
    bool current = false;
    int actions = NoActions;
};

// A painted list: items of a group form one card with dividers, headers sit between the cards. A click on an item chooses
// it; edit is always shown, delete on hover.
class ShellItemList : public QListWidget {
    Q_OBJECT

public:
    explicit ShellItemList(QWidget *parent = nullptr);

    void setShellPalette(const ShellPalette &palette);

    const ShellPalette &shellPalette() const { return m_palette; }

    // Keeps the scroll position.
    void setRows(const QList<ShellListRow> &rows);

    // Hides the items whose title and subtitle do not contain `text`, and the headers left without items.
    void setFilter(const QString &text);

    int hoveredRow() const { return m_hovered; }

    int visibleItemCount() const;

    // The rectangle of an action button inside a row's rectangle (`actions`: the row's Action flags).
    static QRect actionRect(const QRect &itemRect, ShellListRow::Action action, int actions);

    // Tall enough for all rows and no taller (the page puts more under the list).
    void setFitContent(bool fit);

    QSize sizeHint() const override;

signals:
    void chosen(int id);

    void actionTriggered(int id, int action);

protected:
    void mouseMoveEvent(QMouseEvent *event) override;

    void mousePressEvent(QMouseEvent *event) override;

    void mouseReleaseEvent(QMouseEvent *event) override;

    void leaveEvent(QEvent *event) override;

private:
    ShellPalette m_palette;
    QString m_filter;
    int m_hovered = -1;
    bool m_fitContent = false;
};

// VPN servers by subscription with their ping: search, test, update subscriptions, add. A click chooses the server.
class ShellServerBrowser : public QWidget {
    Q_OBJECT

public:
    // The picker is the compact dialog; the page is the expanded mode's VPN servers page, whose title goes in the toolbar row.
    ShellServerBrowser(ShellController *controller, bool picker, QWidget *parent = nullptr, const QString &title = {});

    void setShellPalette(const ShellPalette &palette);

    void reload();

    // For one node of the chain: marks currentId, keeps the other nodes' servers out, and only reports the choice
    // (serverChosen) instead of selecting the server itself.
    void setPickMode(int currentId, const QSet<int> &excluded);

signals:
    void serverChosen(int profileId);

protected:
    // Looks up the countries (flags) the list does not know yet.
    void showEvent(QShowEvent *event) override;

private:
    void testAll();

    void updateSubscriptions();

    void addServers();

    void deleteServer(int profileId);

    // Deletes a subscription group with all its servers.
    void deleteSubscription(int groupId);

    ShellController *m_controller;
    bool m_picker;
    ShellPalette m_palette;
    QLineEdit *m_search = nullptr;
    QPushButton *m_test = nullptr;
    QPushButton *m_add = nullptr;
    ShellItemList *m_list = nullptr;
    QWidget *m_empty = nullptr;
    QLabel *m_note = nullptr;
    bool m_testing = false;
    bool m_updating = false;
    bool m_pickMode = false;
    int m_pickCurrent = -1;
    QSet<int> m_pickExcluded;
};

// HTTP/SOCKS5 proxies: the one in use is checked; a click makes a proxy the one in use. Add, edit, delete, check UDP.
class ShellProxyBrowser : public QWidget {
    Q_OBJECT

public:
    ShellProxyBrowser(ShellController *controller, bool picker, QWidget *parent = nullptr, const QString &title = {});

    void setShellPalette(const ShellPalette &palette);

    void reload();

    // For the proxy node of the chain: marks currentId and only reports the choice (proxyChosen).
    void setPickMode(int currentId);

signals:
    void proxyChosen(int profileId);

protected:
    // Pings the proxies without a result and looks up their countries.
    void showEvent(QShowEvent *event) override;

private:
    void addProxy();

    void editProxy(int profileId);

    void deleteProxy(int profileId);

    void useProxy(int profileId);

    ShellController *m_controller;
    bool m_picker;
    ShellPalette m_palette;
    QPushButton *m_add = nullptr;
    QPushButton *m_checkUdp = nullptr;
    ShellItemList *m_list = nullptr;
    QWidget *m_empty = nullptr;
    QLabel *m_note = nullptr;
    bool m_pickMode = false;
    int m_pickCurrent = -1;
};
