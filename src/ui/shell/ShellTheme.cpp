#include "include/ui/shell/ShellTheme.h"

#include <QApplication>
#include <QFont>
#include <QFontDatabase>
#include <QHash>
#include <QImage>
#include <QList>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmap>
#include <QStyle>
#include <QWidget>

#include <algorithm>
#include <cmath>

namespace {
    constexpr double kShellPi = 3.14159265358979323846;
}

ShellPalette ShellPalette::light() {
    ShellPalette p;
    p.dark = false;
    p.background = QColor(0xF4, 0xF7, 0xFC);
    p.surface = QColor(0xFF, 0xFF, 0xFF);
    p.surfaceAlt = QColor(0xEA, 0xF0, 0xF8);
    p.border = QColor(0xDF, 0xE6, 0xF0);
    p.text = QColor(0x01, 0x1D, 0x33);
    p.textSecondary = QColor(0x5B, 0x6B, 0x7F);
    p.brand = QColor(0x36, 0x7B, 0xEC);
    p.brandHover = QColor(0x1C, 0x55, 0xB3);
    p.accentFrom = QColor(0x00, 0xE8, 0xB5);
    p.accentTo = QColor(0x00, 0xB8, 0xF5);
    p.success = QColor(0x17, 0xB2, 0x6A);
    p.warning = QColor(0xF7, 0x90, 0x09);
    p.warningText = QColor(0x9A, 0x4A, 0x00);
    p.error = QColor(0xF0, 0x44, 0x38);
    p.neutral = QColor(0x9A, 0xA8, 0xBA);
    p.primaryButton = QColor(0x01, 0x1D, 0x33);
    p.primaryButtonHover = QColor(0x0F, 0x3A, 0x60);
    p.primaryButtonText = QColor(0xFF, 0xFF, 0xFF);
    p.selection = QColor(0xE4, 0xED, 0xFD);
    p.shadow = QColor(0x01, 0x1D, 0x33, 26);
    p.glass = QColor(255, 255, 255, 140);
    p.glassBorder = QColor(255, 255, 255, 210);
    p.glassStrong = QColor(255, 255, 255, 215);
    // The accent is the brand blue: the window keeps its colours.
    p.accent = p.brand;
    p.accentText = QColor(0xFF, 0xFF, 0xFF);
    return p;
}

ShellPalette ShellPalette::darkVariant() {
    ShellPalette p;
    p.dark = true;
    p.background = QColor(0x01, 0x16, 0x28);
    p.surface = QColor(0x08, 0x25, 0x3E);
    p.surfaceAlt = QColor(0x0E, 0x2F, 0x4D);
    p.border = QColor(0x1A, 0x3B, 0x5A);
    p.text = QColor(0xF2, 0xF6, 0xFA);
    p.textSecondary = QColor(0x9F, 0xB2, 0xC6);
    p.brand = QColor(0x5A, 0x95, 0xF0);
    p.brandHover = QColor(0x86, 0xB1, 0xF5);
    p.accentFrom = QColor(0x00, 0xE8, 0xB5);
    p.accentTo = QColor(0x00, 0xB8, 0xF5);
    p.success = QColor(0x22, 0xC5, 0x7A);
    p.warning = QColor(0xF7, 0x9A, 0x22);
    p.warningText = QColor(0xFF, 0xC0, 0x6B);
    p.error = QColor(0xF2, 0x5A, 0x50);
    p.neutral = QColor(0x52, 0x68, 0x80);
    p.primaryButton = QColor(0xFF, 0xFF, 0xFF);
    p.primaryButtonHover = QColor(0xDD, 0xE6, 0xF0);
    p.primaryButtonText = QColor(0x01, 0x1D, 0x33);
    p.selection = QColor(0x13, 0x3A, 0x63);
    p.shadow = QColor(0, 0, 0, 70);
    p.glass = QColor(0x12, 0x30, 0x4E, 130);
    p.glassBorder = QColor(255, 255, 255, 34);
    p.glassStrong = QColor(0x16, 0x3A, 0x5E, 205);
    p.accent = p.brand;
    p.accentText = QColor(0xFF, 0xFF, 0xFF);
    return p;
}

ShellPalette ShellPalette::current() {
    const QPalette palette = QApplication::palette();
    const bool dark = palette.color(QPalette::Window).lightness() < palette.color(QPalette::WindowText).lightness();
    return dark ? darkVariant() : light();
}

QString ShellStyleSheet(const ShellPalette &p) {
    QString sheet = QString::fromUtf8(R"(
QWidget#ShellRoot, QDialog#ShellDialog { color: @text@; }
QWidget#ShellPage { background: transparent; }
QLabel { color: @text@; background: transparent; }
QLabel[shellRole="secondary"] { color: @secondary@; }
QLabel[shellRole="warning"] { color: @warningText@; }
QLabel[shellRole="notice"] { color: @warningText@; background: @glassStrong@; border: 1px solid @glassBorder@; border-radius: 10px; padding: 4px 10px; }
QLabel[shellRole="success"] { color: @success@; }
QLabel[shellRole="error"] { color: @error@; }
QLabel[shellRole="caption"] { color: @secondary@; font-weight: 600; }
QFrame[shellRole="card"] { background: @glass@; border: 1px solid @glassBorder@; border-radius: 16px; }
QFrame[shellRole="banner"] { border: none; border-radius: 14px;
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 @accentFrom@, stop:1 @accentTo@); }
QFrame[shellRole="banner"] QLabel { color: #011D33; }
QFrame[shellRole="divider"] { background: @divider@; border: none; }
QFrame[shellRole="sidebar"] { background: @glass@; border: none; border-right: 1px solid @glassBorder@; }
QFrame[shellRole="header"] { background: transparent; border: none; }
QPushButton { background: @glassStrong@; color: @text@; border: 1px solid @glassBorder@; border-radius: 10px; padding: 7px 16px; outline: none; }
QPushButton:hover { border-color: @brand@; color: @brand@; }
QPushButton:pressed { background: @glass@; }
QPushButton:disabled { color: @neutral@; border-color: @glassBorder@; background: @glass@; }
QPushButton:focus { outline: none; }
QPushButton[shellRole="primary"] { background: @primary@; color: @primaryText@; border: none; border-radius: 10px; padding: 8px 20px; font-weight: 600; }
QPushButton[shellRole="primary"]:hover { background: @primaryHover@; color: @primaryText@; }
QPushButton[shellRole="primary"]:disabled { background: @neutral@; color: @primaryText@; }
QPushButton[shellRole="danger"] { background: @error@; color: #FFFFFF; border: none; border-radius: 10px; padding: 8px 20px; font-weight: 600; }
QPushButton[shellRole="danger"]:hover { background: @errorHover@; color: #FFFFFF; }
QPushButton[shellRole="dark"] { background: #011D33; color: #FFFFFF; border: none; border-radius: 10px; padding: 7px 16px; font-weight: 600; }
QPushButton[shellRole="dark"]:hover { background: #0F3A60; color: #FFFFFF; }
QPushButton[shellRole="ghost"] { background: transparent; border: none; color: @secondary@; padding: 6px 10px; border-radius: 8px; }
QPushButton[shellRole="ghost"]:hover { background: @glass@; color: @text@; }
QPushButton[shellRole="stop"] { background: @glassStrong@; color: @error@; border: 1px solid @glassBorder@; border-radius: 14px; padding: 5px 16px; font-weight: 600; }
QPushButton[shellRole="stop"]:hover { border-color: @error@; color: @error@; }
QPushButton[shellRole="accent"] { background: @accent@; color: @accentText@; border: none; border-radius: 16px; padding: 7px 18px; font-weight: 600; }
QPushButton[shellRole="accent"]:hover { background: @accentHover@; color: @accentText@; }
QPushButton[shellRole="pill"] { background: @glassStrong@; color: @text@; border: 1px solid @glassBorder@; border-radius: 16px; padding: 7px 16px; font-weight: 600; }
QPushButton[shellRole="pill"]:hover { border-color: @brand@; color: @brand@; }
QPushButton[shellRole="link"] { background: transparent; border: none; color: @brand@; padding: 0px; text-align: left; }
QPushButton[shellRole="link"]:hover { color: @brandHover@; text-decoration: underline; }
QToolButton { outline: none; }
QToolButton[shellRole="icon"] { background: transparent; border: none; border-radius: 10px; padding: 7px; color: @text@; }
QToolButton[shellRole="icon"]:hover { background: @glass@; }
QToolButton[shellRole="icon"]:pressed { background: @glassStrong@; }
QLineEdit, QPlainTextEdit { background: @glassStrong@; color: @text@; border: 1px solid @glassBorder@; border-radius: 10px;
    padding: 8px 12px; selection-background-color: @brand@; selection-color: #FFFFFF; }
QLineEdit:hover, QPlainTextEdit:hover { border-color: @neutral@; }
QLineEdit:focus, QPlainTextEdit:focus { border: 1px solid @brand@; }
QListWidget#ShellSidebar { background: transparent; border: none; outline: 0; }
QListWidget#ShellSidebar::item { padding: 10px 12px; margin: 2px 10px; border-radius: 12px; color: @secondary@; font-weight: 600; }
QListWidget#ShellSidebar::item:hover { background: @glass@; color: @text@; }
QListWidget#ShellSidebar::item:selected { background: @glassStrong@; color: @text@; font-weight: 600; }
QAbstractItemView { outline: 0; }
QListWidget[shellRole="list"] { background: transparent; border: none; }
QAbstractItemView > QWidget#qt_scrollarea_viewport { background: transparent; }
QScrollArea { background: transparent; border: none; }
QScrollArea > QWidget#qt_scrollarea_viewport { background: transparent; }
QScrollArea > QWidget#qt_scrollarea_viewport > QWidget { background: transparent; }
QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }
QScrollBar::handle:vertical { background: @scroll@; border-radius: 3px; min-height: 30px; margin: 0px 1px; }
QScrollBar::handle:vertical:hover { background: @neutral@; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; border: none; background: none; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: none; }
QScrollBar:horizontal { height: 0px; }
QMenu { background: @surface@; color: @text@; border: 1px solid @border@; border-radius: 10px; padding: 6px; }
QMenu::item { padding: 7px 18px; border-radius: 6px; }
QMenu::item:selected { background: @selection@; }
)");
    const auto name = [](const QColor &color) { return color.name(QColor::HexRgb); };
    const auto rgba = [](const QColor &color) {
        return QStringLiteral("rgba(%1, %2, %3, %4)").arg(color.red()).arg(color.green()).arg(color.blue()).arg(color.alpha());
    };
    sheet.replace(QStringLiteral("@glassStrong@"), rgba(p.glassStrong));
    sheet.replace(QStringLiteral("@glassBorder@"), rgba(p.glassBorder));
    sheet.replace(QStringLiteral("@glass@"), rgba(p.glass));
    QColor divider = p.textSecondary;
    divider.setAlpha(p.dark ? 60 : 40);
    sheet.replace(QStringLiteral("@divider@"), rgba(divider));
    sheet.replace(QStringLiteral("@accentHover@"), name(p.accent.darker(108)));
    sheet.replace(QStringLiteral("@accentText@"), name(p.accentText));
    sheet.replace(QStringLiteral("@accent@"), name(p.accent));
    QColor scroll = p.textSecondary;
    scroll.setAlphaF(0.35);
    sheet.replace(QStringLiteral("@scroll@"), scroll.name(QColor::HexArgb));
    sheet.replace(QStringLiteral("@bg@"), name(p.background));
    sheet.replace(QStringLiteral("@surface@"), name(p.surface));
    sheet.replace(QStringLiteral("@surfaceAlt@"), name(p.surfaceAlt));
    sheet.replace(QStringLiteral("@border@"), name(p.border));
    sheet.replace(QStringLiteral("@text@"), name(p.text));
    sheet.replace(QStringLiteral("@secondary@"), name(p.textSecondary));
    sheet.replace(QStringLiteral("@brandHover@"), name(p.brandHover));
    sheet.replace(QStringLiteral("@brand@"), name(p.brand));
    sheet.replace(QStringLiteral("@accentFrom@"), name(p.accentFrom));
    sheet.replace(QStringLiteral("@accentTo@"), name(p.accentTo));
    sheet.replace(QStringLiteral("@warningText@"), name(p.warningText));
    sheet.replace(QStringLiteral("@warning@"), name(p.warning));
    sheet.replace(QStringLiteral("@success@"), name(p.success));
    sheet.replace(QStringLiteral("@errorHover@"), name(p.error.darker(115)));
    sheet.replace(QStringLiteral("@error@"), name(p.error));
    sheet.replace(QStringLiteral("@neutral@"), name(p.neutral));
    sheet.replace(QStringLiteral("@primaryHover@"), name(p.primaryButtonHover));
    sheet.replace(QStringLiteral("@primaryText@"), name(p.primaryButtonText));
    sheet.replace(QStringLiteral("@primary@"), name(p.primaryButton));
    sheet.replace(QStringLiteral("@selection@"), name(p.selection));
    return sheet;
}

void ShellApplyWindowFont(QWidget *window) {
    if (window == nullptr) return;
    QFont font = QApplication::font();
    static const QString family = [] {
        const QStringList families = QFontDatabase::families();
        for (const auto &candidate : {QStringLiteral("Segoe UI Variable Text"), QStringLiteral("Segoe UI")}) {
            if (families.contains(candidate)) return QString(candidate);
        }
        return QString();
    }();
    if (!family.isEmpty()) font.setFamily(family);
    font.setPixelSize(13);
    window->setFont(font);
}

void ShellMarkWindow(QWidget *window) {
    if (window != nullptr) window->setProperty("shellWindow", true);
}

void ShellSetFontPx(QWidget *widget, int px, bool bold) {
    if (widget == nullptr) return;
    QFont font = widget->font();
    font.setPixelSize(px);
    font.setBold(bold);
    widget->setFont(font);
}

void ShellSetRole(QWidget *widget, const char *role) {
    if (widget == nullptr) return;
    widget->setProperty("shellRole", QString::fromLatin1(role));
    // A role changed after the style sheet was applied takes effect only after a re-polish.
    if (QStyle *style = widget->style(); style != nullptr) {
        style->unpolish(widget);
        style->polish(widget);
    }
}

void ShellNoFocus(QWidget *widget) {
    if (widget != nullptr) widget->setFocusPolicy(Qt::NoFocus);
}

void ShellDrawGlyph(QPainter *painter, ShellGlyph glyph, const QRectF &rect, const QColor &color) {
    if (painter == nullptr || rect.isEmpty()) return;
    const qreal side = qMin(rect.width(), rect.height());
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->translate(rect.center().x() - side / 2.0, rect.center().y() - side / 2.0);
    painter->scale(side / 24.0, side / 24.0);
    QPen pen(color, 1.9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter->setPen(pen);
    painter->setBrush(Qt::NoBrush);
    const auto dot = [painter, &color](qreal x, qreal y, qreal r) {
        painter->save();
        painter->setPen(Qt::NoPen);
        painter->setBrush(color);
        painter->drawEllipse(QPointF(x, y), r, r);
        painter->restore();
    };
    switch (glyph) {
        case ShellGlyph::Device:
            painter->drawRoundedRect(QRectF(4, 5, 16, 11), 2, 2);
            painter->drawLine(QPointF(2.5, 19.5), QPointF(21.5, 19.5));
            break;
        case ShellGlyph::Shield: {
            QPainterPath path;
            path.moveTo(12, 3);
            path.lineTo(19, 6);
            path.lineTo(19, 11);
            path.cubicTo(19, 15.5, 16, 19, 12, 21);
            path.cubicTo(8, 19, 5, 15.5, 5, 11);
            path.lineTo(5, 6);
            path.closeSubpath();
            painter->drawPath(path);
            break;
        }
        case ShellGlyph::Server:
            painter->drawRoundedRect(QRectF(4, 4, 16, 7), 2, 2);
            painter->drawRoundedRect(QRectF(4, 13, 16, 7), 2, 2);
            dot(8, 7.5, 1.1);
            dot(8, 16.5, 1.1);
            break;
        case ShellGlyph::Globe:
            painter->drawEllipse(QPointF(12, 12), 9, 9);
            painter->drawEllipse(QPointF(12, 12), 4, 9);
            painter->drawLine(QPointF(3, 12), QPointF(21, 12));
            break;
        case ShellGlyph::Home: {
            QPainterPath roof;
            roof.moveTo(3.5, 11.5);
            roof.lineTo(12, 4);
            roof.lineTo(20.5, 11.5);
            painter->drawPath(roof);
            QPainterPath body;
            body.moveTo(6, 10);
            body.lineTo(6, 20);
            body.lineTo(18, 20);
            body.lineTo(18, 10);
            painter->drawPath(body);
            break;
        }
        case ShellGlyph::Settings:
            painter->drawEllipse(QPointF(12, 12), 3, 3);
            painter->drawEllipse(QPointF(12, 12), 6.5, 6.5);
            for (int i = 0; i < 8; ++i) {
                const qreal angle = i * kShellPi / 4.0;
                painter->drawLine(QPointF(12 + 6.5 * std::cos(angle), 12 + 6.5 * std::sin(angle)),
                                  QPointF(12 + 9.2 * std::cos(angle), 12 + 9.2 * std::sin(angle)));
            }
            break;
        case ShellGlyph::Info:
            painter->drawEllipse(QPointF(12, 12), 9, 9);
            painter->drawLine(QPointF(12, 11), QPointF(12, 16.5));
            dot(12, 7.8, 1.2);
            break;
        case ShellGlyph::Menu:
            painter->drawLine(QPointF(4, 7), QPointF(20, 7));
            painter->drawLine(QPointF(4, 12), QPointF(20, 12));
            painter->drawLine(QPointF(4, 17), QPointF(20, 17));
            break;
        case ShellGlyph::Collapse:
            painter->drawRoundedRect(QRectF(7, 3.5, 10, 17), 2.5, 2.5);
            painter->drawLine(QPointF(10.5, 17.5), QPointF(13.5, 17.5));
            break;
        case ShellGlyph::Plus:
            painter->drawLine(QPointF(12, 5), QPointF(12, 19));
            painter->drawLine(QPointF(5, 12), QPointF(19, 12));
            break;
        case ShellGlyph::Refresh: {
            painter->drawArc(QRectF(5, 5, 14, 14), 60 * 16, 290 * 16);
            const QPointF tip(12 + 7 * std::cos(kShellPi / 3.0), 12 - 7 * std::sin(kShellPi / 3.0));
            painter->drawLine(tip, tip + QPointF(-3.6, -0.6));
            painter->drawLine(tip, tip + QPointF(0.4, 3.6));
            break;
        }
        case ShellGlyph::Speed:
            painter->drawArc(QRectF(4, 6, 16, 16), 0, 180 * 16);
            painter->drawLine(QPointF(12, 14), QPointF(16, 9.5));
            dot(12, 14, 1.3);
            break;
        case ShellGlyph::Search:
            painter->drawEllipse(QPointF(10.5, 10.5), 6, 6);
            painter->drawLine(QPointF(15, 15), QPointF(20, 20));
            break;
        case ShellGlyph::Edit: {
            QPainterPath path;
            path.moveTo(4, 20);
            path.lineTo(4.5, 16);
            path.lineTo(15, 5.5);
            path.lineTo(18.5, 9);
            path.lineTo(8, 19.5);
            path.closeSubpath();
            painter->drawPath(path);
            painter->drawLine(QPointF(13, 7.5), QPointF(16.5, 11));
            break;
        }
        case ShellGlyph::Delete: {
            painter->drawLine(QPointF(4, 7), QPointF(20, 7));
            QPainterPath bin;
            bin.moveTo(6, 7);
            bin.lineTo(7, 20);
            bin.lineTo(17, 20);
            bin.lineTo(18, 7);
            painter->drawPath(bin);
            QPainterPath lid;
            lid.moveTo(9, 7);
            lid.lineTo(9, 4);
            lid.lineTo(15, 4);
            lid.lineTo(15, 7);
            painter->drawPath(lid);
            break;
        }
        case ShellGlyph::Check: {
            QPainterPath path;
            path.moveTo(5, 12.5);
            path.lineTo(10, 17);
            path.lineTo(19, 7);
            painter->drawPath(path);
            break;
        }
        case ShellGlyph::ChevronRight: {
            QPainterPath path;
            path.moveTo(9, 6);
            path.lineTo(15, 12);
            path.lineTo(9, 18);
            painter->drawPath(path);
            break;
        }
        case ShellGlyph::Language: {
            QPainterPath path;
            path.moveTo(4, 20);
            path.lineTo(10, 5);
            path.lineTo(16, 20);
            painter->drawPath(path);
            painter->drawLine(QPointF(6.4, 14), QPointF(13.6, 14));
            painter->drawLine(QPointF(17, 6), QPointF(21, 6));
            painter->drawLine(QPointF(19, 4), QPointF(19, 6));
            break;
        }
    }
    painter->restore();
}

void ShellDrawFlag(QPainter *painter, ShellFlag flag, const QRectF &rect) {
    if (painter == nullptr || rect.isEmpty() || flag == ShellFlag::None) return;
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    QPainterPath clip;
    clip.addRoundedRect(rect, 4, 4);
    painter->setClipPath(clip);
    painter->setPen(Qt::NoPen);
    const qreal w = rect.width();
    const qreal h = rect.height();
    if (flag == ShellFlag::Russia) {
        painter->setBrush(QColor(0xFF, 0xFF, 0xFF));
        painter->drawRect(QRectF(rect.left(), rect.top(), w, h / 3.0 + 0.5));
        painter->setBrush(QColor(0x00, 0x39, 0xA6));
        painter->drawRect(QRectF(rect.left(), rect.top() + h / 3.0, w, h / 3.0 + 0.5));
        painter->setBrush(QColor(0xD5, 0x2B, 0x1E));
        painter->drawRect(QRectF(rect.left(), rect.top() + h * 2.0 / 3.0, w, h / 3.0 + 0.5));
    } else {
        // Union flag on a 60 x 30 grid.
        painter->translate(rect.topLeft());
        painter->scale(w / 60.0, h / 30.0);
        painter->setBrush(QColor(0x01, 0x21, 0x69));
        painter->drawRect(QRectF(0, 0, 60, 30));
        painter->setBrush(Qt::NoBrush);
        painter->setPen(QPen(Qt::white, 6));
        painter->drawLine(QPointF(0, 0), QPointF(60, 30));
        painter->drawLine(QPointF(60, 0), QPointF(0, 30));
        painter->setPen(QPen(QColor(0xC8, 0x10, 0x2E), 2));
        painter->drawLine(QPointF(0, 0), QPointF(60, 30));
        painter->drawLine(QPointF(60, 0), QPointF(0, 30));
        painter->setPen(Qt::NoPen);
        painter->setBrush(Qt::white);
        painter->drawRect(QRectF(25, 0, 10, 30));
        painter->drawRect(QRectF(0, 10, 60, 10));
        painter->setBrush(QColor(0xC8, 0x10, 0x2E));
        painter->drawRect(QRectF(27, 0, 6, 30));
        painter->drawRect(QRectF(0, 12, 60, 6));
    }
    painter->restore();
    // A hairline so the white stripe does not melt into a light background.
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setPen(QPen(QColor(0, 0, 0, 40), 1));
    painter->setBrush(Qt::NoBrush);
    painter->drawRoundedRect(rect.adjusted(0.5, 0.5, -0.5, -0.5), 4, 4);
    painter->restore();
}

namespace {
    // The node-proxy.com background shaders (the page's "pearl satin" and the footer panel's dark bands), ported to the CPU
    // with the same formulas and constants.
    struct ShellVec3 {
        float r, g, b;
    };

    ShellVec3 shellMix(const ShellVec3 &a, const ShellVec3 &b, float t) {
        return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
    }

    float shellSmooth(float edge0, float edge1, float x) {
        const float t = qBound(0.0f, (x - edge0) / (edge1 - edge0), 1.0f);
        return t * t * (3.0f - 2.0f * t);
    }

    // Lilac, pale blue, the brand mint and aqua, a touch of pink-lilac, in a loop.
    ShellVec3 shellPearlTint(float x) {
        const float k = (x - std::floor(x)) * 5.0f;
        ShellVec3 color = shellMix({0.87f, 0.85f, 1.0f}, {0.8f, 0.9f, 1.0f}, shellSmooth(0.0f, 1.0f, k));
        color = shellMix(color, {0.74f, 0.98f, 0.9f}, shellSmooth(1.0f, 2.0f, k));
        color = shellMix(color, {0.74f, 0.95f, 0.98f}, shellSmooth(2.0f, 3.0f, k));
        color = shellMix(color, {0.94f, 0.88f, 1.0f}, shellSmooth(3.0f, 4.0f, k));
        return shellMix(color, {0.87f, 0.85f, 1.0f}, shellSmooth(4.0f, 5.0f, k));
    }

    float shellFolds(float px, float py, float t) {
        float qx = px + 0.42f * std::sin(py * 1.3f + t * 0.21f);
        float qy = py + 0.42f * std::sin(px * 1.1f - t * 0.17f + 1.2f);
        const float bx = 0.22f * std::sin(qy * 2.6f - t * 0.15f + 2.3f);
        const float by = 0.22f * std::sin(qx * 2.2f + t * 0.13f + 0.7f);
        qx += bx;
        qy += by;
        return std::sin(qx * 1.9f + qy * 0.7f + t * 0.12f) + 0.45f * std::sin(qx * 3.3f - qy * 1.4f - t * 0.09f + 1.1f);
    }

    // Light: the page shader with its look (tint 1, sheen 0.85, calm middle 0.3, luminance floor 0.835), vignette 0.07 and the
    // soft mint spot, here behind the connect button. u, v: GL coordinates (v grows upwards).
    ShellVec3 shellPearlPixel(float u, float v, float aspect, float time, float spotX, float spotY) {
        constexpr float tint = 1.0f, sheen = 0.85f, calm = 0.3f, floorLum = 0.835f, vignette = 0.07f;
        constexpr float spotWidth = 0.24f, spotStrength = 1.0f;
        const float px = u * aspect * 1.9f;
        const float py = (1.0f - v) * 0.8f;
        const float h = shellFolds(px, py, time);
        const float sx = (shellFolds(px + 0.04f, py, time) - h) / 0.04f;
        const float sy = (shellFolds(px, py + 0.04f, time) - h) / 0.04f;
        float nx = -0.35f * sx, ny = -0.35f * sy, nz = 1.0f;
        const float nl = std::sqrt(nx * nx + ny * ny + nz * nz);
        nx /= nl;
        ny /= nl;
        nz /= nl;
        constexpr float lx = -0.35f, ly = 0.45f, lz = 1.0f;
        const float ll = std::sqrt(lx * lx + ly * ly + lz * lz);
        const float facing = std::max((nx * lx + ny * ly + nz * lz) / ll, 0.0f);
        const float middle = 1.0f - calm * (1.0f - shellSmooth(0.16f, 0.42f, std::abs(u - 0.5f)));
        const float phase = 0.55f * h + 1.6f * (1.0f - nz) + v * 0.35f + time * 0.015f;
        ShellVec3 color = shellMix({0.945f, 0.938f, 1.0f}, shellPearlTint(phase * 0.5f), tint * middle);
        const float shade = 0.96f + 0.06f * facing;
        color = {color.r * shade, color.g * shade, color.b * shade};
        const float f2 = facing * facing;
        const float f6 = f2 * f2 * f2;
        const float f40 = std::pow(facing, 40.0f);
        color = shellMix(color, {1.0f, 1.0f, 1.0f}, std::min(1.0f, (f40 + 0.25f * f6) * sheen * middle));
        const float fx = (u - spotX + 0.035f * std::sin(v * 2.6f + time * 0.29f)) / spotWidth;
        const float fy = ((1.0f - v) - spotY) / 1.1f;
        const float inSpot = 1.0f - shellSmooth(0.0f, 1.0f, std::sqrt(fx * fx + fy * fy));
        color = shellMix(color, {0.8f, 0.97f, 0.93f}, 0.6f * spotStrength * inSpot);
        const float ex = (u - 0.5f) * 1.38f, ey = (v - 0.5f) * 1.38f;
        const float dim = 1.0f - vignette * shellSmooth(0.66f, 1.0f, std::sqrt(ex * ex + ey * ey));
        color = {color.r * dim, color.g * dim, color.b * dim};
        const float lum = 0.2126f * color.r + 0.7152f * color.g + 0.0722f * color.b;
        return shellMix(color, {1.0f, 1.0f, 1.0f}, qBound(0.0f, (floorLum - lum) / std::max(1.0f - lum, 0.001f), 1.0f));
    }

    // Dark: the footer panel's variant (dark slate to teal bands, scale 0.42, skew 0.55, tone 0.62 / 0.6).
    ShellVec3 shellPanelPixel(float u, float v, float aspect, float time) {
        constexpr ShellVec3 colorA{0.34f, 0.42f, 0.45f}, colorB{0.16f, 0.157f, 0.2f}, colorC{0.13f, 0.55f, 0.53f};
        constexpr float stopX = 0.27f, stopY = 1.0f, scale = 0.42f, skew = 0.55f, toneX = 0.62f, toneY = 0.6f;
        const float px = (u * aspect + (1.0f - v) * skew) * scale;
        const float py = (1.0f - v) * scale;
        const float warpY = std::sin(py * 1.1f + time * 0.23f + 1.3f) + 0.5f * std::sin(py * 1.9f - time * 0.17f + 4.0f);
        const float warpX = std::sin(px * 1.4f - time * 0.19f + py * 0.6f);
        const float x = px + 0.12f * warpY + 0.04f * warpX;
        float field = 0.62f * std::sin(x * 3.4f + time * 0.31f + 0.8f * std::sin(py * 1.0f + time * 0.11f) - 1.9f);
        field += 0.38f * std::sin(x * 5.7f - time * 0.21f + 2.1f + 0.5f * warpY);
        const float t = qBound(0.0f, field * toneX + toneY, 1.0f);
        const ShellVec3 color = shellMix(colorA, colorB, shellSmooth(0.0f, stopX, t));
        return shellMix(color, colorC, shellSmooth(stopX, stopY, t));
    }
} // namespace

void ShellPaintBackdrop(QPainter *painter, const QRect &rect, const ShellPalette &palette, qreal phase) {
    if (painter == nullptr || rect.isEmpty()) return;
    // Computed at a third of the size and scaled up (the site draws at half size); the folds are soft enough for that.
    constexpr int kScale = 3;
    const int w = qMax(2, rect.width() / kScale + 1);
    const int h = qMax(2, rect.height() / kScale + 1);
    QImage image(w, h, QImage::Format_RGB32);
    // Relative to the height like on the site, whose canvas is wider than tall: the folds keep their size in a narrow window.
    const float aspect = float(rect.width()) / float(qMax(1, rect.height()));
    // The site starts its clock at 40 and runs the page at speed 1, the panel at 0.24.
    const float time = palette.dark ? 40.0f + float(phase) * 0.24f : 40.0f + float(phase);
    // The mint spot behind the connect button: centred in the simple window, over the panel in the wide one.
    const float spotX = aspect > 1.0f ? 0.31f : 0.5f;
    constexpr float spotY = 0.24f;
    const auto toByte = [](float c) { return int(qBound(0.0f, c, 1.0f) * 255.0f + 0.5f); };
    for (int y = 0; y < h; ++y) {
        auto *line = reinterpret_cast<QRgb *>(image.scanLine(y));
        const float v = 1.0f - (float(y) + 0.5f) / float(h);
        for (int x = 0; x < w; ++x) {
            const float u = (float(x) + 0.5f) / float(w);
            const ShellVec3 c = palette.dark ? shellPanelPixel(u, v, aspect, time) : shellPearlPixel(u, v, aspect, time, spotX, spotY);
            line[x] = qRgb(toByte(c.r), toByte(c.g), toByte(c.b));
        }
    }
    painter->save();
    painter->setRenderHint(QPainter::SmoothPixmapTransform);
    painter->drawImage(QRectF(rect.topLeft(), QSizeF(w * kScale, h * kScale)), image);
    painter->restore();
}

bool ShellDrawCountryFlag(QPainter *painter, const QString &countryCode, const QRectF &circle) {
    if (painter == nullptr || circle.isEmpty() || countryCode.size() != 2) return false;
    // The flag emoji rendered once per country, cropped to its coloured area; a null image when the font has no such flag.
    static QHash<QString, QImage> cache;
    const QString code = countryCode.toUpper();
    auto it = cache.find(code);
    if (it == cache.end()) {
        QImage cropped;
        QString emoji;
        for (const QChar c : code) {
            if (c < QLatin1Char('A') || c > QLatin1Char('Z')) break;
            const char32_t point = 0x1F1E6 + (c.unicode() - 'A');
            emoji += QString::fromUcs4(&point, 1);
        }
        if (emoji.size() == 4) {
            QImage image(200, 200, QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
            QPainter p(&image);
            QFont font = QApplication::font();
            font.setPixelSize(128);
            p.setFont(font);
            p.setPen(Qt::black);
            p.drawText(image.rect(), Qt::AlignCenter, emoji);
            p.end();
            // A font without the flag draws two letters in black: only a coloured result counts.
            int left = image.width(), top = image.height(), right = -1, bottom = -1;
            int coloured = 0;
            for (int y = 0; y < image.height(); ++y) {
                const auto *line = reinterpret_cast<const QRgb *>(image.constScanLine(y));
                for (int x = 0; x < image.width(); ++x) {
                    if (qAlpha(line[x]) < 200) continue;
                    left = qMin(left, x);
                    right = qMax(right, x);
                    top = qMin(top, y);
                    bottom = qMax(bottom, y);
                    const QColor c = QColor::fromRgba(line[x]);
                    if (c.hsvSaturation() > 60 || c.value() > 200) ++coloured;
                }
            }
            if (right > left && bottom > top && coloured > 400) cropped = image.copy(left, top, right - left + 1, bottom - top + 1);
        }
        it = cache.insert(code, cropped);
    }
    const QImage &flag = it.value();
    if (flag.isNull()) {
        // No colour flag in the font: the code in a soft circle, still telling the country.
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setPen(Qt::NoPen);
        painter->setBrush(QColor(0x9A, 0xA8, 0xBA, 60));
        painter->drawEllipse(circle);
        QFont font = QApplication::font();
        font.setPixelSize(qMax(8, int(circle.height() * 0.36)));
        font.setBold(true);
        painter->setFont(font);
        painter->setPen(QColor(0x5B, 0x6B, 0x7F));
        painter->drawText(circle, Qt::AlignCenter, code);
        painter->restore();
        return true;
    }
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setRenderHint(QPainter::SmoothPixmapTransform);
    QPainterPath clip;
    clip.addEllipse(circle);
    painter->setClipPath(clip);
    // Cover the circle: the flag's height fills it, the sides are cut.
    const qreal scale = qMax(circle.width() / flag.width(), circle.height() / flag.height());
    const QSizeF size(flag.width() * scale, flag.height() * scale);
    painter->drawImage(QRectF(circle.center().x() - size.width() / 2.0, circle.center().y() - size.height() / 2.0, size.width(), size.height()), flag);
    painter->setClipping(false);
    painter->setPen(QPen(QColor(0, 0, 0, 28), 1));
    painter->setBrush(Qt::NoBrush);
    painter->drawEllipse(circle.adjusted(0.5, 0.5, -0.5, -0.5));
    painter->restore();
    return true;
}

void ShellDrawSignalBars(QPainter *painter, const QRectF &rect, int latencyMs, const ShellPalette &palette) {
    if (painter == nullptr || rect.isEmpty()) return;
    int bars = 0;
    QColor color = palette.success;
    if (latencyMs > 0) {
        bars = latencyMs <= 80 ? 4 : (latencyMs <= 150 ? 3 : (latencyMs <= 250 ? 2 : 1));
        if (latencyMs > 150) color = latencyMs <= 250 ? palette.warning : palette.error;
    }
    QColor off = palette.neutral;
    off.setAlphaF(0.35f);
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setPen(Qt::NoPen);
    const qreal gap = rect.width() * 0.1;
    const qreal barWidth = (rect.width() - gap * 3) / 4.0;
    for (int i = 0; i < 4; ++i) {
        const qreal height = rect.height() * (0.4 + 0.2 * i);
        const QRectF bar(rect.left() + i * (barWidth + gap), rect.bottom() - height, barWidth, height);
        painter->setBrush(i < bars ? color : off);
        painter->drawRoundedRect(bar, barWidth / 2.0, barWidth / 2.0);
    }
    painter->restore();
}

QIcon ShellGlyphIcon(ShellGlyph glyph, const QColor &color, const QColor &selectedColor, int size) {
    QIcon icon;
    const auto render = [glyph, size](const QColor &c) {
        constexpr qreal scale = 2.0;
        QPixmap pixmap(int(size * scale), int(size * scale));
        pixmap.fill(Qt::transparent);
        pixmap.setDevicePixelRatio(scale);
        QPainter painter(&pixmap);
        ShellDrawGlyph(&painter, glyph, QRectF(0, 0, size, size), c);
        painter.end();
        return pixmap;
    };
    icon.addPixmap(render(color), QIcon::Normal);
    icon.addPixmap(render(color), QIcon::Active);
    icon.addPixmap(render(selectedColor), QIcon::Selected);
    return icon;
}
