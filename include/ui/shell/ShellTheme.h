#pragma once

#include <QColor>
#include <QIcon>
#include <QString>

class QPainter;
class QRectF;
class QWidget;

// Colours of the Node Proxy window, light or dark after the application palette.
struct ShellPalette {
    bool dark = false;
    QColor background;
    QColor surface;
    QColor surfaceAlt;
    QColor border;
    QColor text;
    QColor textSecondary;
    QColor brand;
    QColor brandHover;
    QColor accentFrom;
    QColor accentTo;
    QColor success;
    QColor warning;
    // Warning text on the light glass (readable, unlike the bright warning colour).
    QColor warningText;
    QColor error;
    QColor neutral;
    QColor primaryButton;
    QColor primaryButtonHover;
    QColor primaryButtonText;
    QColor selection;
    QColor shadow;
    // Translucent tiles over the gradient background, their border, and the stronger fill of inputs and selections.
    QColor glass;
    QColor glassBorder;
    QColor glassStrong;
    // The accent of the switches, the radio marks and the chosen menu item (the brand blue).
    QColor accent;
    QColor accentText;

    static ShellPalette light();
    static ShellPalette darkVariant();
    // Dark when the installed application palette is (system theme or the theme chosen in the settings).
    static ShellPalette current();
};

// The style sheet of the window's central widget and of the shell's own dialogs.
QString ShellStyleSheet(const ShellPalette &palette);

// The window font: Segoe UI Variable on Windows 11, else the application font. Set on a top-level widget before its children
// are created, so they inherit it.
void ShellApplyWindowFont(QWidget *window);

// Marks a top-level widget as part of the Node Proxy window: it gets the shell's tool tips (ShellToolTip).
void ShellMarkWindow(QWidget *window);

// Sets a pixel font size (and optionally bold) on one widget, leaving the family to the application font.
void ShellSetFontPx(QWidget *widget, int px, bool bold = false);

// Marks a widget for the style sheet's role rules ("card", "primary", "link", "secondary", ...).
void ShellSetRole(QWidget *widget, const char *role);

// Mouse-only controls of the window: no keyboard focus, so no focus frame after a click.
void ShellNoFocus(QWidget *widget);

// Small line icons drawn with QPainter, so they follow the palette and stay sharp at any scale.
enum class ShellGlyph {
    Device,
    Shield,
    Server,
    Globe,
    Home,
    Settings,
    Info,
    Menu,
    Collapse,
    Plus,
    Refresh,
    Speed,
    Search,
    Edit,
    Delete,
    Check,
    ChevronRight,
    Language,
};

// Draws `glyph` centred in `rect` with `color`; the stroke scales with the rect.
void ShellDrawGlyph(QPainter *painter, ShellGlyph glyph, const QRectF &rect, const QColor &color);

// Country flags of the language choice.
enum class ShellFlag { None, Russia, UnitedKingdom };

// Draws `flag` as a small rounded rectangle filling `rect`.
void ShellDrawFlag(QPainter *painter, ShellFlag flag, const QRectF &rect);

// The window background, the same as node-proxy.com: its "pearl satin" (light) or its dark panel bands (dark). phase is
// the animation time in seconds.
void ShellPaintBackdrop(QPainter *painter, const QRect &rect, const ShellPalette &palette, qreal phase);

// A country (ISO code) as a round flag from the colour emoji font; false (nothing drawn) when there is no such flag.
bool ShellDrawCountryFlag(QPainter *painter, const QString &countryCode, const QRectF &circle);

// Four signal bars for a ping: more and greener bars for a faster answer.
void ShellDrawSignalBars(QPainter *painter, const QRectF &rect, int latencyMs, const ShellPalette &palette);

// The glyph as an icon (normal and selected colours).
QIcon ShellGlyphIcon(ShellGlyph glyph, const QColor &color, const QColor &selectedColor, int size = 20);
