#pragma once

#include <QAbstractButton>
#include <QColor>
#include <QElapsedTimer>
#include <QList>
#include <QPointer>
#include <QStackedWidget>
#include <QString>
#include <QStringList>
#include <QWidget>

#include "include/ui/shell/ShellTheme.h"

class QLabel;
class QTimer;
class QVariantAnimation;

// The big round connect button: colour tells the state, it breathes while protected and spins while connecting.
class ShellConnectButton : public QAbstractButton {
    Q_OBJECT

public:
    enum class Look { Off, Busy, On, Warning, Error };

    // Power: connect or disconnect. Refresh: check the connection again (after a failure).
    enum class Symbol { Power, Refresh };

    explicit ShellConnectButton(int diameter, QWidget *parent = nullptr);

    // A smaller button leaves room for a longer chain.
    void setDiameter(int diameter);

    void setLook(Look look);

    void setSymbol(Symbol symbol);

    void setShellPalette(const ShellPalette &palette);

    QSize sizeHint() const override;

    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;

    void enterEvent(QEnterEvent *event) override;

    void leaveEvent(QEvent *event) override;

    void showEvent(QShowEvent *event) override;

    void hideEvent(QHideEvent *event) override;

private:
    QColor lookColor(Look look) const;

    void updateTimer();

    int m_diameter;
    Look m_look = Look::Off;
    Symbol m_symbol = Symbol::Power;
    ShellPalette m_palette;
    QColor m_color;
    // 1 while protected: the disc shows the brand gradient (mint to blue) instead of a flat colour.
    qreal m_brandMix = 0.0;
    qreal m_hover = 0.0;
    QVariantAnimation *m_colorAnimation = nullptr;
    QVariantAnimation *m_hoverAnimation = nullptr;
    QTimer *m_frame = nullptr;
    QElapsedTimer m_clock;
};

// "You → VPN → Proxy → Internet" after the Node Proxy mark: filled circles with white glyphs, joined by tubes that flare
// softly into them, one brand gradient over the whole chain (grey while not working). While protected one bubble at a time
// swells the tubes from circle to circle; each circle pulses as it passes.
class ShellChainView : public QWidget {
    Q_OBJECT

public:
    enum class NodeState { Neutral, Pending, Ok, Bad, Off };

    struct Node {
        ShellGlyph glyph = ShellGlyph::Device;
        QString title;
        QString subtitle;
        NodeState state = NodeState::Neutral;
        // Clickable nodes show a hand cursor and emit nodeClicked.
        bool clickable = false;
    };

    explicit ShellChainView(QWidget *parent = nullptr);

    void setNodes(const QList<Node> &nodes);

    void setShellPalette(const ShellPalette &palette);

    QSize sizeHint() const override;

    QSize minimumSizeHint() const override;

signals:
    void nodeClicked(int index);

protected:
    void paintEvent(QPaintEvent *event) override;

    void mouseMoveEvent(QMouseEvent *event) override;

    void mouseReleaseEvent(QMouseEvent *event) override;

    void leaveEvent(QEvent *event) override;

    void showEvent(QShowEvent *event) override;

    void hideEvent(QHideEvent *event) override;

private:
    QColor stateColor(NodeState state) const;

    QRectF nodeRect(int index) const;

    int nodeAt(const QPoint &pos) const;

    void updateTimer();

    QList<Node> m_nodes;
    ShellPalette m_palette;
    QTimer *m_frame = nullptr;
    QElapsedTimer m_clock;
    int m_hovered = -1;
};

// An on/off switch with a sliding knob.
class ShellToggle : public QAbstractButton {
    Q_OBJECT

public:
    explicit ShellToggle(QWidget *parent = nullptr);

    void setShellPalette(const ShellPalette &palette);

    // Without the animation (initial state, reloads).
    void setCheckedQuiet(bool checked);

    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;

    void checkStateSet() override;

    void nextCheckState() override;

private:
    void animateTo(bool checked);

    ShellPalette m_palette;
    qreal m_position = 0.0;
    QVariantAnimation *m_animation = nullptr;
};

// A row of choices with a sliding highlight (like a segmented control).
class ShellSegmented : public QWidget {
    Q_OBJECT

public:
    explicit ShellSegmented(const QStringList &options, QWidget *parent = nullptr);

    void setShellPalette(const ShellPalette &palette);

    int currentIndex() const { return m_current; }

    // -1 shows no choice.
    void setCurrentIndex(int index, bool animate = true);

    QSize sizeHint() const override;

    QSize minimumSizeHint() const override;

signals:
    // Only on a click.
    void activated(int index);

protected:
    void paintEvent(QPaintEvent *event) override;

    void mouseMoveEvent(QMouseEvent *event) override;

    void mouseReleaseEvent(QMouseEvent *event) override;

    void leaveEvent(QEvent *event) override;

private:
    QRectF segmentRect(int index) const;

    int segmentAt(const QPoint &pos) const;

    QStringList m_options;
    ShellPalette m_palette;
    int m_current = 0;
    int m_hovered = -1;
    qreal m_highlight = 0.0;
    QVariantAnimation *m_animation = nullptr;
};

// A clickable card row: a glyph, a caption, a title, an optional badge and a chevron. The "accent" look invites to add
// something (dashed border, plus glyph).
class ShellRowCard : public QAbstractButton {
    Q_OBJECT

public:
    explicit ShellRowCard(QWidget *parent = nullptr);

    void setShellPalette(const ShellPalette &palette);

    void setContent(ShellGlyph glyph, const QString &caption, const QString &title, const QString &badge = {},
                    const QColor &badgeColor = {}, bool accent = false);

    // A flag instead of the glyph.
    void setFlag(ShellFlag flag);

    // A round country flag (ISO code) instead of the glyph; the glyph stays when there is no such flag.
    void setCountry(const QString &countryCode);

    // Without its own card: a row inside a group card (ShellCardGroup), only the hover is painted.
    void setFlat(bool flat);

    // A lower row (50 px instead of 62) when many rows must fit.
    void setCompact(bool compact);

    QSize sizeHint() const override;

    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;

    void enterEvent(QEnterEvent *event) override;

    void leaveEvent(QEvent *event) override;

private:
    void animateHover(qreal to);

    ShellPalette m_palette;
    ShellGlyph m_glyph = ShellGlyph::Server;
    ShellFlag m_flag = ShellFlag::None;
    QString m_country;
    bool m_flat = false;
    bool m_compact = false;
    QString m_caption;
    QString m_title;
    QString m_badge;
    QColor m_badgeColor;
    bool m_accent = false;
    qreal m_hover = 0.0;
    QVariantAnimation *m_hoverAnimation = nullptr;
};

// A small line chart of the latest values (ping, speed).
class ShellSparkline : public QWidget {
    Q_OBJECT

public:
    explicit ShellSparkline(QWidget *parent = nullptr);

    void setShellPalette(const ShellPalette &palette);

    void setColor(const QColor &color);

    // Keeps the latest `capacity` values; a negative value is drawn as a gap.
    void addValue(double value);

    // A second series drawn as a thin line without fill (the upload under the download).
    void addValues(double value, double secondary);

    void setSecondaryColor(const QColor &color);

    void clear();

    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    ShellPalette m_palette;
    QColor m_color;
    QColor m_secondaryColor;
    QList<double> m_values;
    QList<double> m_secondary;
    int m_capacity = 40;
};

// A stack that fades the new page in.
class ShellFadeStack : public QStackedWidget {
    Q_OBJECT

public:
    explicit ShellFadeStack(QWidget *parent = nullptr);

    void setCurrentIndexAnimated(int index);
};

// Fades a widget in once (for content that appears or changes).
void ShellFadeIn(QWidget *widget, int durationMs = 220);

// Rounded tool tips in the window's style instead of the system ones, for widgets in windows marked with ShellMarkWindow.
class ShellToolTip : public QObject {
    Q_OBJECT

public:
    // Installs the application-wide filter once.
    static void install();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    explicit ShellToolTip(QObject *parent);

    void showFor(QWidget *widget, const QPoint &globalPos);

    void hideTip();

    QPointer<QWidget> m_bubble;
    QPointer<QWidget> m_source;
};

// Paints the slowly moving colour clouds (ShellPaintBackdrop) behind a widget: the window's root or a dialog.
class ShellBackdrop : public QObject {
    Q_OBJECT

public:
    static void install(QWidget *target);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    explicit ShellBackdrop(QWidget *target);

    QWidget *m_target;
    QTimer *m_frame = nullptr;
    QElapsedTimer m_clock;
};

// The Node Proxy logo (SVG when Qt SVG is linked, else the PNG mark with the company name).
class ShellLogo : public QWidget {
    Q_OBJECT

public:
    explicit ShellLogo(int logoHeight, QWidget *parent = nullptr);

    void setDark(bool dark);

    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    int m_height;
    bool m_dark = false;
};
