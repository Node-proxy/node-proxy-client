#include "include/ui/shell/ShellWidgets.h"

#include <QApplication>
#include <QEnterEvent>
#include <QFontMetrics>
#include <QGraphicsOpacityEffect>
#include <QHelpEvent>
#include <QLabel>
#include <QVector>
#include <QPolygonF>
#include <QImage>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPropertyAnimation>
#include <QScreen>
#include <QSignalBlocker>
#include <QTimer>
#include <QVariantAnimation>

#include <cmath>
#include <functional>

#ifdef NKR_HAS_QTSVG
#include <QSvgRenderer>
#endif

#include "include/global/Brand.hpp"

namespace {
    constexpr double kShellWidgetsPi = 3.14159265358979323846;

    QColor shellBlend(const QColor &from, const QColor &to, qreal t) {
        t = qBound<qreal>(0.0, t, 1.0);
        return QColor::fromRgbF(float(from.redF() + (to.redF() - from.redF()) * t), float(from.greenF() + (to.greenF() - from.greenF()) * t),
                                float(from.blueF() + (to.blueF() - from.blueF()) * t),
                                float(from.alphaF() + (to.alphaF() - from.alphaF()) * t));
    }

    QColor shellAlpha(QColor color, qreal alpha) {
        color.setAlphaF(float(qBound<qreal>(0.0, alpha, 1.0)));
        return color;
    }

    QVariantAnimation *shellRealAnimation(QObject *parent, int durationMs, const std::function<void(qreal)> &apply) {
        auto *animation = new QVariantAnimation(parent);
        animation->setDuration(durationMs);
        animation->setEasingCurve(QEasingCurve::OutCubic);
        QObject::connect(animation, &QVariantAnimation::valueChanged, parent, [apply](const QVariant &value) { apply(value.toReal()); });
        return animation;
    }

    void shellAnimateReal(QVariantAnimation *animation, qreal from, qreal to) {
        animation->stop();
        animation->setStartValue(from);
        animation->setEndValue(to);
        animation->start();
    }
} // namespace

// ---------------------------------------------------------------------------------------------------------------------
// ShellConnectButton

void ShellConnectButton::setDiameter(int diameter) {
    if (m_diameter == diameter) return;
    m_diameter = diameter;
    updateGeometry();
    update();
}

ShellConnectButton::ShellConnectButton(int diameter, QWidget *parent)
    : QAbstractButton(parent), m_diameter(diameter), m_palette(ShellPalette::light()) {
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setFocusPolicy(Qt::NoFocus);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    m_color = lookColor(m_look);

    // The colour slides from the old state's to the new one's.
    m_colorAnimation = new QVariantAnimation(this);
    m_colorAnimation->setDuration(360);
    m_colorAnimation->setEasingCurve(QEasingCurve::InOutCubic);
    m_colorAnimation->setStartValue(0.0);
    m_colorAnimation->setEndValue(1.0);
    m_hoverAnimation = shellRealAnimation(this, 160, [this](qreal value) {
        m_hover = value;
        update();
    });

    m_frame = new QTimer(this);
    m_frame->setInterval(33);
    connect(m_frame, &QTimer::timeout, this, qOverload<>(&QWidget::update));
    m_clock.start();
}

void ShellConnectButton::setLook(Look look) {
    if (m_look == look) return;
    m_look = look;
    const QColor from = m_color;
    const QColor to = lookColor(look);
    const qreal mixFrom = m_brandMix;
    const qreal mixTo = look == Look::On ? 1.0 : 0.0;
    m_colorAnimation->stop();
    m_colorAnimation->disconnect(this);
    connect(m_colorAnimation, &QVariantAnimation::valueChanged, this, [this, from, to, mixFrom, mixTo](const QVariant &value) {
        m_color = shellBlend(from, to, value.toReal());
        m_brandMix = mixFrom + (mixTo - mixFrom) * value.toReal();
        update();
    });
    m_colorAnimation->start();
    updateTimer();
    update();
}

void ShellConnectButton::setSymbol(Symbol symbol) {
    if (m_symbol == symbol) return;
    m_symbol = symbol;
    update();
}

void ShellConnectButton::setShellPalette(const ShellPalette &palette) {
    m_palette = palette;
    m_colorAnimation->stop();
    m_color = lookColor(m_look);
    m_brandMix = m_look == Look::On ? 1.0 : 0.0;
    update();
}

QSize ShellConnectButton::sizeHint() const {
    return {m_diameter, m_diameter};
}

QSize ShellConnectButton::minimumSizeHint() const {
    return sizeHint();
}

QColor ShellConnectButton::lookColor(Look look) const {
    switch (look) {
        case Look::Busy:
        case Look::Warning:
            return m_palette.warning;
        case Look::On:
            // The middle of the brand gradient, for the ripples and the spinner.
            return QColor(0x00, 0xE0, 0xE1);
        case Look::Error:
            return m_palette.error;
        case Look::Off:
            break;
    }
    return m_palette.neutral;
}

void ShellConnectButton::updateTimer() {
    const bool animated = isVisible() && (m_look == Look::Busy || m_look == Look::On || m_look == Look::Warning);
    if (animated && !m_frame->isActive()) {
        m_frame->start();
    } else if (!animated && m_frame->isActive()) {
        m_frame->stop();
    }
}

void ShellConnectButton::enterEvent(QEnterEvent *event) {
    shellAnimateReal(m_hoverAnimation, m_hover, 1.0);
    QAbstractButton::enterEvent(event);
}

void ShellConnectButton::leaveEvent(QEvent *event) {
    shellAnimateReal(m_hoverAnimation, m_hover, 0.0);
    QAbstractButton::leaveEvent(event);
}

void ShellConnectButton::showEvent(QShowEvent *event) {
    QAbstractButton::showEvent(event);
    updateTimer();
}

void ShellConnectButton::hideEvent(QHideEvent *event) {
    QAbstractButton::hideEvent(event);
    updateTimer();
}

void ShellConnectButton::paintEvent(QPaintEvent *) {
    // The symbol is near-black, like the text on the site's gradient buttons.
    static const QColor kSymbolColor(0x19, 0x19, 0x19);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    const qreal outer = qMin(width(), height()) / 2.0 - 1.0;
    if (outer <= 4) return;
    const QPointF center(width() / 2.0, height() / 2.0);
    const qreal discRadius = outer * 0.74;
    const double seconds = m_clock.elapsed() / 1000.0;
    const QColor base = isEnabled() ? m_color : m_palette.neutral;
    painter.setPen(Qt::NoPen);

    // Ripples while protected: rings leave the disc and fade out.
    if (m_look == Look::On) {
        for (int k = 0; k < 2; ++k) {
            const double phase = std::fmod(seconds / 2.8 + k * 0.5, 1.0);
            const qreal radius = discRadius + (outer - discRadius) * phase;
            painter.setPen(QPen(shellAlpha(base, 0.38 * (1.0 - phase)), 2.0));
            painter.setBrush(Qt::NoBrush);
            painter.drawEllipse(center, radius, radius);
        }
        painter.setPen(Qt::NoPen);
    }

    // A frosted glass ring around the disc; it breathes while protected.
    qreal haloRadius = discRadius + (outer - discRadius) * 0.5;
    if (m_look == Look::On || m_look == Look::Warning) haloRadius += std::sin(seconds * 2.2) * 2.0;
    painter.setBrush(m_palette.dark ? QColor(255, 255, 255, int(16 + 10 * m_hover)) : QColor(255, 255, 255, int(120 + 40 * m_hover)));
    painter.drawEllipse(center, haloRadius, haloRadius);

    // Soft shadow under the disc.
    const qreal scale = isDown() ? 0.965 : 1.0 + 0.025 * m_hover;
    const qreal radius = discRadius * scale;
    for (int i = 0; i < 4; ++i) {
        painter.setBrush(shellAlpha(m_palette.shadow, m_palette.shadow.alphaF() * (0.9 - i * 0.2)));
        painter.drawEllipse(center + QPointF(0, 3.0 + i), radius + i * 1.2, radius + i * 1.2);
    }

    // Disc.
    QColor fill = base;
    if (isDown()) fill = fill.darker(108);
    QLinearGradient gradient(center - QPointF(0, radius), center + QPointF(0, radius));
    gradient.setColorAt(0.0, fill.lighter(int(118 + 6 * m_hover)));
    gradient.setColorAt(1.0, fill.darker(104));
    painter.setBrush(gradient);
    painter.drawEllipse(center, radius, radius);

    // Protected: the bright brand gradient of node-proxy.com, mint to blue.
    if (m_brandMix > 0.001 && isEnabled()) {
        QLinearGradient brand(center - QPointF(radius, 0), center + QPointF(radius, 0));
        brand.setColorAt(0.0, QColor(0x00, 0xFF, 0xC3));
        brand.setColorAt(1.0, QColor(0x00, 0xC2, 0xFF));
        painter.setOpacity(m_brandMix);
        painter.setBrush(brand);
        painter.drawEllipse(center, radius, radius);
        painter.setOpacity(1.0);
    }

    // Gloss.
    QLinearGradient gloss(center - QPointF(0, radius), center);
    gloss.setColorAt(0.0, QColor(255, 255, 255, 46));
    gloss.setColorAt(1.0, QColor(255, 255, 255, 0));
    painter.setBrush(gloss);
    painter.drawEllipse(center, radius * 0.96, radius * 0.96);

    // Spinner while connecting.
    if (m_look == Look::Busy) {
        const qreal ring = haloRadius - 1.5;
        const QRectF arcRect(center.x() - ring, center.y() - ring, ring * 2, ring * 2);
        const int angle = int(std::fmod(seconds * 300.0, 360.0));
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(base, 3.2, Qt::SolidLine, Qt::RoundCap));
        painter.drawArc(arcRect, -angle * 16, 100 * 16);
        painter.setPen(QPen(shellAlpha(base, 0.45), 3.2, Qt::SolidLine, Qt::RoundCap));
        painter.drawArc(arcRect, (-angle + 180) * 16, 50 * 16);
    }

    if (m_symbol == Symbol::Refresh) {
        const qreal side = radius * 0.9;
        ShellDrawGlyph(&painter, ShellGlyph::Refresh, QRectF(center.x() - side / 2.0, center.y() - side / 2.0, side, side), kSymbolColor);
        return;
    }

    // Power symbol.
    const qreal iconRadius = radius * 0.36;
    QPen iconPen(kSymbolColor, qMax<qreal>(2.5, radius * 0.1), Qt::SolidLine, Qt::RoundCap);
    painter.setPen(iconPen);
    painter.setBrush(Qt::NoBrush);
    const QRectF iconRect(center.x() - iconRadius, center.y() - iconRadius + radius * 0.04, iconRadius * 2.0, iconRadius * 2.0);
    painter.drawArc(iconRect, 128 * 16, 284 * 16);
    painter.drawLine(QPointF(center.x(), center.y() - iconRadius * 1.25), QPointF(center.x(), center.y() - iconRadius * 0.15));
}

// ---------------------------------------------------------------------------------------------------------------------
// ShellChainView

namespace {
    // The chain after the Node Proxy mark: filled circles joined by tubes that flare softly into them, one brand gradient
    // across the whole chain, and one bubble at a time swelling the tubes from circle to circle.
    constexpr qreal kChainRadius = 21.0;
    constexpr qreal kChainDiameter = kChainRadius * 2.0;
    // Room above for the circles' pulse.
    constexpr qreal kChainTop = 5.0;
    constexpr qreal kChainTube = 3.2;
    constexpr qreal kChainNeck = 11.5;
    constexpr qreal kChainFlare = 25.0;
    constexpr qreal kChainBulge = 5.6;
    constexpr qreal kChainBulgeWidth = 8.5;
    // Seconds for the bubble to cross one tube.
    constexpr double kChainLeg = 1.1;

    // Three box passes ~ a gaussian: softens the joins before the threshold, as the SVG "goo" filter does.
    void shellChainBlur(QImage &image, int radius) {
        if (radius <= 0) return;
        const int w = image.width();
        const int h = image.height();
        QVector<int> line(qMax(w, h));
        QVector<uchar> copy(qMax(w, h));
        const int span = radius * 2 + 1;
        for (int pass = 0; pass < 3; ++pass) {
            for (int y = 0; y < h; ++y) {
                uchar *row = image.scanLine(y);
                for (int x = 0; x < w; ++x) copy[x] = row[x];
                int sum = 0;
                for (int k = -radius; k <= radius; ++k) sum += copy[qBound(0, k, w - 1)];
                for (int x = 0; x < w; ++x) {
                    line[x] = sum / span;
                    sum += copy[qMin(w - 1, x + radius + 1)] - copy[qMax(0, x - radius)];
                }
                for (int x = 0; x < w; ++x) row[x] = uchar(line[x]);
            }
            for (int x = 0; x < w; ++x) {
                for (int y = 0; y < h; ++y) copy[y] = image.scanLine(y)[x];
                int sum = 0;
                for (int k = -radius; k <= radius; ++k) sum += copy[qBound(0, k, h - 1)];
                for (int y = 0; y < h; ++y) {
                    line[y] = sum / span;
                    sum += copy[qMin(h - 1, y + radius + 1)] - copy[qMax(0, y - radius)];
                }
                for (int y = 0; y < h; ++y) image.scanLine(y)[x] = uchar(line[y]);
            }
        }
    }

    double shellChainEase(double x) {
        return x < 0.5 ? 2.0 * x * x : 1.0 - std::pow(-2.0 * x + 2.0, 2.0) / 2.0;
    }
} // namespace

ShellChainView::ShellChainView(QWidget *parent) : QWidget(parent), m_palette(ShellPalette::light()) {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setMouseTracking(true);
    m_frame = new QTimer(this);
    m_frame->setInterval(33);
    connect(m_frame, &QTimer::timeout, this, qOverload<>(&QWidget::update));
    m_clock.start();
}

void ShellChainView::setNodes(const QList<Node> &nodes) {
    m_nodes = nodes;
    updateTimer();
    update();
}

void ShellChainView::setShellPalette(const ShellPalette &palette) {
    m_palette = palette;
    update();
}

QSize ShellChainView::sizeHint() const {
    return {320, int(kChainTop + kChainDiameter + 44)};
}

QSize ShellChainView::minimumSizeHint() const {
    return {200, sizeHint().height()};
}

void ShellChainView::updateTimer() {
    bool moving = false;
    for (const auto &node : m_nodes) moving = moving || node.state == NodeState::Ok || node.state == NodeState::Pending;
    const bool animated = moving && isVisible();
    if (animated && !m_frame->isActive()) {
        m_frame->start();
    } else if (!animated && m_frame->isActive()) {
        m_frame->stop();
    }
}

void ShellChainView::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    updateTimer();
}

void ShellChainView::hideEvent(QHideEvent *event) {
    QWidget::hideEvent(event);
    updateTimer();
}

QColor ShellChainView::stateColor(NodeState state) const {
    switch (state) {
        case NodeState::Pending:
            return m_palette.warning;
        case NodeState::Ok:
            return m_palette.success;
        case NodeState::Bad:
            return m_palette.error;
        case NodeState::Off:
            return m_palette.neutral;
        case NodeState::Neutral:
            break;
    }
    return m_palette.brand;
}

QRectF ShellChainView::nodeRect(int index) const {
    if (m_nodes.isEmpty()) return {};
    const qreal slot = width() / qreal(m_nodes.size());
    const qreal cx = slot * (index + 0.5);
    return {cx - kChainDiameter / 2.0, kChainTop, kChainDiameter, kChainDiameter};
}

int ShellChainView::nodeAt(const QPoint &pos) const {
    for (int i = 0; i < m_nodes.size(); ++i) {
        const QRectF circle = nodeRect(i);
        const qreal slot = width() / qreal(m_nodes.size());
        // The node and its labels.
        const QRectF area(circle.center().x() - slot / 2.0, 0, slot, height());
        if (area.contains(pos)) return i;
    }
    return -1;
}

void ShellChainView::mouseMoveEvent(QMouseEvent *event) {
    const int index = nodeAt(event->position().toPoint());
    // The labels are cut to fit: the tool tip has them in full.
    QString tip;
    if (index >= 0) {
        tip = m_nodes[index].title;
        if (!m_nodes[index].subtitle.isEmpty()) tip += QLatin1Char('\n') + m_nodes[index].subtitle;
    }
    if (toolTip() != tip) setToolTip(tip);
    const int hovered = index >= 0 && m_nodes[index].clickable ? index : -1;
    if (hovered != m_hovered) {
        m_hovered = hovered;
        setCursor(hovered >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
    QWidget::mouseMoveEvent(event);
}

void ShellChainView::mouseReleaseEvent(QMouseEvent *event) {
    const int index = nodeAt(event->position().toPoint());
    if (event->button() == Qt::LeftButton && index >= 0 && m_nodes[index].clickable) emit nodeClicked(index);
    QWidget::mouseReleaseEvent(event);
}

void ShellChainView::leaveEvent(QEvent *event) {
    if (m_hovered >= 0) {
        m_hovered = -1;
        setCursor(Qt::ArrowCursor);
        update();
    }
    QWidget::leaveEvent(event);
}

void ShellChainView::paintEvent(QPaintEvent *) {
    if (m_nodes.isEmpty()) return;
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const int count = int(m_nodes.size());
    const double seconds = m_clock.elapsed() / 1000.0;

    // One state for the whole chain: broken, setting up, working, or off.
    bool bad = false;
    bool pending = false;
    for (const auto &node : m_nodes) {
        bad = bad || node.state == NodeState::Bad;
        pending = pending || node.state == NodeState::Pending;
    }
    const bool working = !bad && (pending || m_nodes.last().state == NodeState::Ok);

    QList<QPointF> centers;
    for (int i = 0; i < count; ++i) centers << nodeRect(i).center();
    const qreal cy = centers.first().y();

    // The bubble: one tube at a time, from the first circle to the last; quicker while connecting.
    const int tubes = count - 1;
    QList<qreal> bubbleX(tubes, -1e6);
    QList<qreal> bubbleAmp(tubes, 0.0);
    QList<qreal> pulse(count, 0.0);
    if (working && tubes > 0) {
        const double leg = pending ? kChainLeg / 1.6 : kChainLeg;
        const double period = leg * tubes;
        for (int i = 0; i < tubes; ++i) {
            const double phase = std::fmod(std::fmod(seconds - i * leg, period) + period, period);
            if (phase > leg) continue;
            const double k = shellChainEase(phase / leg);
            const qreal x = centers[i].x() + (centers[i + 1].x() - centers[i].x()) * k;
            bubbleX[i] = x;
            const qreal inLeft = (x - (centers[i].x() + kChainRadius + 4.0)) / 14.0;
            const qreal inRight = ((centers[i + 1].x() - kChainRadius - 4.0) - x) / 14.0;
            bubbleAmp[i] = kChainBulge * qBound<qreal>(0.0, qMin(inLeft, inRight), 1.0);
            if (k > 0.8) pulse[i + 1] = qMax(pulse[i + 1], (k - 0.8) / 0.2);
            if (k < 0.15) pulse[i] = qMax(pulse[i], 1.0 - k / 0.15);
        }
    }
    QList<qreal> radii;
    for (int i = 0; i < count; ++i) radii << kChainRadius + 2.2 * pulse[i] + (i == m_hovered ? 2.0 : 0.0);

    // The shape as an alpha mask: circles and tubes, blurred and thresholded into one smooth body.
    const qreal dpr = qMax<qreal>(1.0, devicePixelRatioF());
    const qreal shapeHeight = cy + kChainRadius + 6.0;
    const int maskWidth = qMax(1, int(std::ceil(width() * dpr)));
    const int maskHeight = qMax(1, int(std::ceil(shapeHeight * dpr)));
    QImage mask(maskWidth, maskHeight, QImage::Format_Alpha8);
    mask.fill(0);
    {
        QPainter shape(&mask);
        shape.setRenderHint(QPainter::Antialiasing);
        shape.scale(dpr, dpr);
        shape.setPen(Qt::NoPen);
        shape.setBrush(Qt::white);
        const qreal tube = working ? kChainTube : kChainTube * 0.75;
        const auto neck = [](qreal distance) {
            if (distance >= kChainFlare) return 0.0;
            const qreal t = 1.0 - distance / kChainFlare;
            return (kChainNeck - kChainTube) * t * t * t;
        };
        for (int i = 0; i < tubes; ++i) {
            const qreal left = centers[i].x();
            const qreal right = centers[i + 1].x();
            const qreal x1 = left + radii[i] * 0.55;
            const qreal x2 = right - radii[i + 1] * 0.55;
            const qreal e1 = left + radii[i] - 1.0;
            const qreal e2 = right - radii[i + 1] + 1.0;
            constexpr int steps = 48;
            QPolygonF top;
            QPolygonF bottom;
            for (int k = 0; k <= steps; ++k) {
                const qreal x = x1 + (x2 - x1) * k / steps;
                qreal w = tube + neck(qMax<qreal>(0.0, x - e1)) + neck(qMax<qreal>(0.0, e2 - x));
                if (x < e1) w = kChainNeck + (e1 - x) * 0.9;
                if (x > e2) w = kChainNeck + (x - e2) * 0.9;
                w += bubbleAmp[i] * std::exp(-std::pow((x - bubbleX[i]) / kChainBulgeWidth, 2.0));
                top << QPointF(x, cy - w);
                bottom.prepend(QPointF(x, cy + w));
            }
            top += bottom;
            shape.drawPolygon(top);
        }
        for (int i = 0; i < count; ++i) shape.drawEllipse(centers[i], radii[i], radii[i]);
    }
    shellChainBlur(mask, qMax(1, int(std::lround(2.0 * dpr))));

    // Fill: one gradient across the chain (brand mint to blue), grey while not working.
    const QColor from = working ? QColor(0x00, 0xFF, 0xC3) : (m_palette.dark ? QColor(0x52, 0x68, 0x80) : QColor(0x9A, 0xA8, 0xBA));
    const QColor to = working ? QColor(0x00, 0xC2, 0xFF) : (m_palette.dark ? QColor(0x6A, 0x80, 0x98) : QColor(0xB9, 0xC3, 0xD0));
    const qreal gradientLeft = (centers.first().x() - kChainRadius) * dpr;
    const qreal gradientSpan = qMax<qreal>(1.0, (centers.last().x() - centers.first().x() + kChainDiameter) * dpr);
    QVector<QRgb> columns(maskWidth);
    for (int x = 0; x < maskWidth; ++x) {
        const qreal t = qBound<qreal>(0.0, (x - gradientLeft) / gradientSpan, 1.0);
        columns[x] = qRgb(int(from.red() + (to.red() - from.red()) * t), int(from.green() + (to.green() - from.green()) * t),
                          int(from.blue() + (to.blue() - from.blue()) * t));
    }
    QImage body(maskWidth, maskHeight, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < maskHeight; ++y) {
        const uchar *in = mask.constScanLine(y);
        auto *out = reinterpret_cast<QRgb *>(body.scanLine(y));
        for (int x = 0; x < maskWidth; ++x) {
            // The goo threshold: a steep ramp around half coverage keeps the edge smooth and antialiased.
            const int alpha = qBound(0, (int(in[x]) * 18 - 8 * 255), 255);
            const QRgb c = columns[x];
            out[x] = qRgba(qRed(c) * alpha / 255, qGreen(c) * alpha / 255, qBlue(c) * alpha / 255, alpha);
        }
    }
    body.setDevicePixelRatio(dpr);
    painter.drawImage(QPointF(0, 0), body);

    // White glyphs inside the circles.
    for (int i = 0; i < count; ++i) {
        const qreal inset = radii[i] * 0.48;
        const QRectF glyph(centers[i].x() - inset, cy - inset, inset * 2.0, inset * 2.0);
        ShellDrawGlyph(&painter, m_nodes[i].glyph, glyph, Qt::white);
    }

    // A broken hop: a red cross on the tube leading to it.
    for (int i = 0; i < tubes; ++i) {
        if (m_nodes[i + 1].state != NodeState::Bad) continue;
        const QPointF mid((centers[i].x() + centers[i + 1].x()) / 2.0, cy);
        painter.setPen(Qt::NoPen);
        painter.setBrush(m_palette.dark ? m_palette.surface : QColor(Qt::white));
        painter.drawEllipse(mid, 7.5, 7.5);
        painter.setPen(QPen(m_palette.error, 2.0, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(mid + QPointF(-3.2, -3.2), mid + QPointF(3.2, 3.2));
        painter.drawLine(mid + QPointF(-3.2, 3.2), mid + QPointF(3.2, -3.2));
    }

    // Titles and addresses.
    const qreal slot = width() / qreal(count);
    QFont titleFont = font();
    titleFont.setPixelSize(12);
    titleFont.setBold(true);
    QFont subtitleFont = font();
    subtitleFont.setPixelSize(11);
    subtitleFont.setBold(false);
    const QFontMetrics titleMetrics(titleFont);
    const QFontMetrics subtitleMetrics(subtitleFont);
    for (int i = 0; i < count; ++i) {
        const auto &node = m_nodes[i];
        const QRectF titleRect(centers[i].x() - slot / 2.0 + 2, cy + kChainRadius + 6, slot - 4, titleMetrics.height());
        painter.setFont(titleFont);
        painter.setPen(node.state == NodeState::Off ? m_palette.textSecondary : m_palette.text);
        painter.drawText(titleRect, Qt::AlignHCenter | Qt::AlignVCenter, titleMetrics.elidedText(node.title, Qt::ElideRight, int(titleRect.width())));
        if (!node.subtitle.isEmpty()) {
            const QRectF subRect(titleRect.left(), titleRect.bottom() + 1, titleRect.width(), subtitleMetrics.height());
            painter.setFont(subtitleFont);
            painter.setPen(m_palette.textSecondary);
            painter.drawText(subRect, Qt::AlignHCenter | Qt::AlignVCenter, subtitleMetrics.elidedText(node.subtitle, Qt::ElideMiddle, int(subRect.width())));
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// ShellToggle

ShellToggle::ShellToggle(QWidget *parent) : QAbstractButton(parent), m_palette(ShellPalette::light()) {
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::NoFocus);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    m_animation = shellRealAnimation(this, 170, [this](qreal value) {
        m_position = value;
        update();
    });
}

void ShellToggle::setShellPalette(const ShellPalette &palette) {
    m_palette = palette;
    update();
}

void ShellToggle::setCheckedQuiet(bool checked) {
    const QSignalBlocker blocker(this);
    setChecked(checked);
    m_animation->stop();
    m_position = checked ? 1.0 : 0.0;
    update();
}

QSize ShellToggle::sizeHint() const {
    return {42, 24};
}

void ShellToggle::checkStateSet() {
    QAbstractButton::checkStateSet();
    animateTo(isChecked());
}

void ShellToggle::nextCheckState() {
    QAbstractButton::nextCheckState();
}

void ShellToggle::animateTo(bool checked) {
    shellAnimateReal(m_animation, m_position, checked ? 1.0 : 0.0);
}

void ShellToggle::paintEvent(QPaintEvent *) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF track = QRectF(rect()).adjusted(1, 1, -1, -1);
    const qreal radius = track.height() / 2.0;
    QColor off = m_palette.dark ? m_palette.border.lighter(130) : QColor(0xC9, 0xD3, 0xE0);
    QColor trackColor = shellBlend(off, m_palette.accent, m_position);
    if (!isEnabled()) trackColor = shellAlpha(trackColor, 0.45);
    painter.setPen(Qt::NoPen);
    painter.setBrush(trackColor);
    painter.drawRoundedRect(track, radius, radius);
    const qreal knob = track.height() - 4.0;
    const qreal x = track.left() + 2.0 + (track.width() - knob - 4.0) * m_position;
    painter.setBrush(QColor(0, 0, 0, 40));
    painter.drawEllipse(QRectF(x, track.top() + 3.0, knob, knob));
    painter.setBrush(Qt::white);
    painter.drawEllipse(QRectF(x, track.top() + 2.0, knob, knob));
}

// ---------------------------------------------------------------------------------------------------------------------
// ShellSegmented

ShellSegmented::ShellSegmented(const QStringList &options, QWidget *parent)
    : QWidget(parent), m_options(options), m_palette(ShellPalette::light()) {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setMouseTracking(true);
    setCursor(Qt::PointingHandCursor);
    m_animation = shellRealAnimation(this, 220, [this](qreal value) {
        m_highlight = value;
        update();
    });
}

void ShellSegmented::setShellPalette(const ShellPalette &palette) {
    m_palette = palette;
    update();
}

void ShellSegmented::setCurrentIndex(int index, bool animate) {
    if (index >= m_options.size()) index = -1;
    if (index == m_current) return;
    const int previous = m_current;
    m_current = index;
    if (animate && previous >= 0 && index >= 0 && isVisible()) {
        shellAnimateReal(m_animation, m_highlight, index);
    } else {
        m_animation->stop();
        m_highlight = qMax(0, index);
        update();
    }
}

QSize ShellSegmented::sizeHint() const {
    QFont f = font();
    f.setPixelSize(12);
    f.setBold(true);
    const QFontMetrics metrics(f);
    int widest = 0;
    for (const auto &option : m_options) widest = qMax(widest, metrics.horizontalAdvance(option));
    return {int(m_options.size()) * (widest + 24) + 8, 36};
}

QSize ShellSegmented::minimumSizeHint() const {
    return {int(m_options.size()) * 60, 36};
}

QRectF ShellSegmented::segmentRect(int index) const {
    const qreal pad = 3.0;
    const qreal width = (this->width() - pad * 2) / qMax<qreal>(1, m_options.size());
    return {pad + width * index, pad, width, height() - pad * 2};
}

int ShellSegmented::segmentAt(const QPoint &pos) const {
    for (int i = 0; i < m_options.size(); ++i) {
        if (segmentRect(i).contains(pos)) return i;
    }
    return -1;
}

void ShellSegmented::mouseMoveEvent(QMouseEvent *event) {
    const int hovered = segmentAt(event->position().toPoint());
    if (hovered != m_hovered) {
        m_hovered = hovered;
        update();
    }
    QWidget::mouseMoveEvent(event);
}

void ShellSegmented::mouseReleaseEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton && isEnabled()) {
        const int index = segmentAt(event->position().toPoint());
        if (index >= 0 && index != m_current) {
            setCurrentIndex(index);
            emit activated(index);
        }
    }
    QWidget::mouseReleaseEvent(event);
}

void ShellSegmented::leaveEvent(QEvent *event) {
    m_hovered = -1;
    update();
    QWidget::leaveEvent(event);
}

void ShellSegmented::paintEvent(QPaintEvent *) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF track = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    painter.setPen(Qt::NoPen);
    painter.setBrush(m_palette.glass);
    painter.drawRoundedRect(track, 11, 11);

    if (m_current >= 0 && !m_options.isEmpty()) {
        const QRectF first = segmentRect(0);
        QRectF highlight = first;
        highlight.moveLeft(first.left() + first.width() * m_highlight);
        painter.setBrush(m_palette.shadow);
        painter.drawRoundedRect(highlight.translated(0, 1), 9, 9);
        painter.setBrush(m_palette.dark ? m_palette.selection : m_palette.surface);
        painter.drawRoundedRect(highlight, 9, 9);

    }

    QFont f = font();
    f.setPixelSize(12);
    for (int i = 0; i < m_options.size(); ++i) {
        const bool selected = i == m_current;
        f.setBold(selected);
        painter.setFont(f);
        const QFontMetrics metrics(f);
        QColor color = selected ? m_palette.text : m_palette.textSecondary;
        if (!selected && i == m_hovered) color = m_palette.text;
        if (!isEnabled()) color = m_palette.neutral;
        painter.setPen(color);
        const QRectF r = segmentRect(i).adjusted(4, 0, -4, 0);
        painter.drawText(r, Qt::AlignCenter, metrics.elidedText(m_options[i], Qt::ElideRight, int(r.width())));
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// ShellRowCard

ShellRowCard::ShellRowCard(QWidget *parent) : QAbstractButton(parent), m_palette(ShellPalette::light()) {
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::NoFocus);
    setAttribute(Qt::WA_Hover);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_hoverAnimation = shellRealAnimation(this, 150, [this](qreal value) {
        m_hover = value;
        update();
    });
}

void ShellRowCard::setShellPalette(const ShellPalette &palette) {
    m_palette = palette;
    update();
}

void ShellRowCard::setCountry(const QString &countryCode) {
    if (m_country == countryCode) return;
    m_country = countryCode;
    update();
}

void ShellRowCard::setFlat(bool flat) {
    m_flat = flat;
    update();
}

void ShellRowCard::setFlag(ShellFlag flag) {
    m_flag = flag;
    update();
}

void ShellRowCard::setContent(ShellGlyph glyph, const QString &caption, const QString &title, const QString &badge,
                              const QColor &badgeColor, bool accent) {
    m_glyph = glyph;
    m_caption = caption;
    m_title = title;
    m_badge = badge;
    m_badgeColor = badgeColor;
    m_accent = accent;
    setAccessibleName(caption + QStringLiteral(": ") + title);
    update();
}

QSize ShellRowCard::sizeHint() const {
    return {300, m_compact ? 50 : 62};
}

QSize ShellRowCard::minimumSizeHint() const {
    return {160, m_compact ? 50 : 62};
}

void ShellRowCard::setCompact(bool compact) {
    if (m_compact == compact) return;
    m_compact = compact;
    updateGeometry();
    update();
}

void ShellRowCard::animateHover(qreal to) {
    shellAnimateReal(m_hoverAnimation, m_hover, to);
}

void ShellRowCard::enterEvent(QEnterEvent *event) {
    animateHover(1.0);
    QAbstractButton::enterEvent(event);
}

void ShellRowCard::leaveEvent(QEvent *event) {
    animateHover(0.0);
    QAbstractButton::leaveEvent(event);
}

void ShellRowCard::paintEvent(QPaintEvent *) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF card = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    const qreal press = isDown() ? 1.0 : 0.0;

    // Frosted glass over the window's gradient; a flat row paints only its hover.
    if (m_flat) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(shellAlpha(m_palette.glassStrong, m_palette.glassStrong.alphaF() * (0.7 * m_hover + 0.3 * press)));
        painter.drawRoundedRect(card.adjusted(4, 3, -4, -3), 12, 12);
    } else if (m_accent) {
        QPen pen(shellAlpha(m_palette.brand, 0.55 + 0.35 * m_hover), 1.4, Qt::DashLine);
        painter.setPen(pen);
        painter.setBrush(shellAlpha(m_palette.glass, m_palette.glass.alphaF() * (0.6 + 0.4 * m_hover)));
    } else {
        painter.setPen(QPen(shellBlend(m_palette.glassBorder, m_palette.brand, m_hover * 0.6), 1.0));
        painter.setBrush(shellBlend(m_palette.glass, m_palette.glassStrong, 0.6 * m_hover + 0.3 * press));
    }
    painter.drawRoundedRect(card, 16, 16);

    // The glyph (or a flag) on its own, no circle.
    const QRectF circle(card.left() + 14, card.center().y() - 16, 32, 32);
    painter.setPen(Qt::NoPen);
    if (m_flag != ShellFlag::None) {
        ShellDrawFlag(&painter, m_flag, QRectF(circle.left(), circle.center().y() - 10.5, 32, 21));
    } else if (!m_accent && !m_country.isEmpty() && ShellDrawCountryFlag(&painter, m_country, circle)) {
        painter.setPen(Qt::NoPen);
    } else {
        ShellDrawGlyph(&painter, m_accent ? ShellGlyph::Plus : m_glyph, circle.adjusted(4, 4, -4, -4), m_accent ? m_palette.brand : m_palette.text);
    }

    // Chevron.
    const QRectF chevron(card.right() - 28, card.center().y() - 8, 16, 16);
    ShellDrawGlyph(&painter, ShellGlyph::ChevronRight, chevron.translated(2.0 * m_hover, 0), m_palette.textSecondary);

    // Badge.
    qreal textRight = chevron.left() - 8;
    if (!m_badge.isEmpty()) {
        QFont badgeFont = font();
        badgeFont.setPixelSize(11);
        badgeFont.setBold(true);
        const QFontMetrics metrics(badgeFont);
        const qreal badgeWidth = metrics.horizontalAdvance(m_badge) + 16;
        const QRectF badgeRect(textRight - badgeWidth, card.center().y() - 11, badgeWidth, 22);
        const QColor color = m_badgeColor.isValid() ? m_badgeColor : m_palette.brand;
        painter.setBrush(shellAlpha(color, m_palette.dark ? 0.24 : 0.13));
        painter.drawRoundedRect(badgeRect, 11, 11);
        painter.setFont(badgeFont);
        painter.setPen(color);
        painter.drawText(badgeRect, Qt::AlignCenter, m_badge);
        textRight = badgeRect.left() - 8;
    }

    // Caption and title.
    const qreal textLeft = circle.right() + 12;
    const qreal textWidth = qMax<qreal>(10, textRight - textLeft);
    QFont captionFont = font();
    captionFont.setPixelSize(11);
    QFont titleFont = font();
    titleFont.setPixelSize(14);
    titleFont.setBold(true);
    const QFontMetrics captionMetrics(captionFont);
    const QFontMetrics titleMetrics(titleFont);
    const qreal blockHeight = captionMetrics.height() + titleMetrics.height() + 1;
    const qreal top = card.center().y() - blockHeight / 2.0;
    painter.setFont(captionFont);
    painter.setPen(m_palette.textSecondary);
    painter.drawText(QRectF(textLeft, top, textWidth, captionMetrics.height()), Qt::AlignLeft | Qt::AlignVCenter,
                     captionMetrics.elidedText(m_caption, Qt::ElideRight, int(textWidth)));
    painter.setFont(titleFont);
    painter.setPen(m_accent ? m_palette.brand : m_palette.text);
    painter.drawText(QRectF(textLeft, top + captionMetrics.height() + 1, textWidth, titleMetrics.height()), Qt::AlignLeft | Qt::AlignVCenter,
                     titleMetrics.elidedText(m_title, Qt::ElideRight, int(textWidth)));
}

// ---------------------------------------------------------------------------------------------------------------------
// ShellSparkline

ShellSparkline::ShellSparkline(QWidget *parent) : QWidget(parent), m_palette(ShellPalette::light()) {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_color = m_palette.brand;
}

void ShellSparkline::setShellPalette(const ShellPalette &palette) {
    m_palette = palette;
    update();
}

void ShellSparkline::setColor(const QColor &color) {
    m_color = color;
    update();
}

void ShellSparkline::addValue(double value) {
    m_values.append(value);
    while (m_values.size() > m_capacity) m_values.removeFirst();
    update();
}

void ShellSparkline::addValues(double value, double secondary) {
    m_secondary.append(secondary);
    while (m_secondary.size() > m_capacity) m_secondary.removeFirst();
    addValue(value);
}

void ShellSparkline::setSecondaryColor(const QColor &color) {
    m_secondaryColor = color;
    update();
}

void ShellSparkline::clear() {
    m_values.clear();
    m_secondary.clear();
    update();
}

QSize ShellSparkline::sizeHint() const {
    return {160, 34};
}

void ShellSparkline::paintEvent(QPaintEvent *) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF area = QRectF(rect()).adjusted(1, 3, -1, -2);
    double maxValue = 0.0;
    for (const double v : m_values) maxValue = qMax(maxValue, v);
    for (const double v : m_secondary) maxValue = qMax(maxValue, v);
    if (m_values.size() < 2 || maxValue <= 0.0) {
        QPen pen(shellAlpha(m_palette.neutral, 0.5), 1.5, Qt::DashLine);
        painter.setPen(pen);
        painter.drawLine(QPointF(area.left(), area.bottom()), QPointF(area.right(), area.bottom()));
        return;
    }
    const qreal step = area.width() / qreal(m_capacity - 1);
    const qreal start = area.right() - step * (m_values.size() - 1);
    QPainterPath line;
    QPainterPath fill;
    bool open = false;
    qreal segmentStart = 0;
    qreal lastX = 0;
    for (int i = 0; i < m_values.size(); ++i) {
        const qreal x = start + step * i;
        if (m_values[i] < 0) {
            if (open) {
                fill.lineTo(lastX, area.bottom());
                fill.lineTo(segmentStart, area.bottom());
                fill.closeSubpath();
            }
            open = false;
            continue;
        }
        const qreal y = area.bottom() - (m_values[i] / maxValue) * area.height();
        if (!open) {
            line.moveTo(x, y);
            fill.moveTo(x, y);
            segmentStart = x;
            open = true;
        } else {
            line.lineTo(x, y);
            fill.lineTo(x, y);
        }
        lastX = x;
    }
    if (open) {
        fill.lineTo(lastX, area.bottom());
        fill.lineTo(segmentStart, area.bottom());
        fill.closeSubpath();
    }
    QLinearGradient gradient(area.topLeft(), area.bottomLeft());
    gradient.setColorAt(0.0, shellAlpha(m_color, 0.28));
    gradient.setColorAt(1.0, shellAlpha(m_color, 0.0));
    painter.setPen(Qt::NoPen);
    painter.setBrush(gradient);
    painter.drawPath(fill);
    painter.setPen(QPen(m_color, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);
    painter.drawPath(line);

    if (m_secondary.size() >= 2) {
        const qreal secondaryStart = area.right() - step * (m_secondary.size() - 1);
        QPainterPath secondaryLine;
        for (int i = 0; i < m_secondary.size(); ++i) {
            const QPointF point(secondaryStart + step * i, area.bottom() - (qMax(0.0, m_secondary[i]) / maxValue) * area.height());
            if (i == 0) {
                secondaryLine.moveTo(point);
            } else {
                secondaryLine.lineTo(point);
            }
        }
        painter.setPen(QPen(m_secondaryColor.isValid() ? m_secondaryColor : m_palette.neutral, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPath(secondaryLine);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// ShellFadeStack

ShellFadeStack::ShellFadeStack(QWidget *parent) : QStackedWidget(parent) {}

void ShellFadeStack::setCurrentIndexAnimated(int index) {
    if (index == currentIndex()) return;
    setCurrentIndex(index);
    ShellFadeIn(currentWidget());
}

void ShellFadeIn(QWidget *widget, int durationMs) {
    if (widget == nullptr || !widget->isVisible()) return;
    auto *effect = new QGraphicsOpacityEffect(widget);
    effect->setOpacity(0.0);
    widget->setGraphicsEffect(effect);
    auto *animation = new QPropertyAnimation(effect, "opacity", widget);
    animation->setDuration(durationMs);
    animation->setStartValue(0.0);
    animation->setEndValue(1.0);
    animation->setEasingCurve(QEasingCurve::OutCubic);
    const QPointer<QWidget> target(widget);
    const QPointer<QGraphicsOpacityEffect> fading(effect);
    QObject::connect(animation, &QPropertyAnimation::finished, widget, [target, fading] {
        // Later, outside the animation's own signal: removing the effect deletes it.
        QTimer::singleShot(0, target, [target, fading] {
            if (!target.isNull() && !fading.isNull() && target->graphicsEffect() == fading) target->setGraphicsEffect(nullptr);
        });
    });
    animation->start(QAbstractAnimation::DeleteWhenStopped);
}

// ---------------------------------------------------------------------------------------------------------------------
// ShellToolTip

namespace {
    // The bubble paints its own rounded background: a style sheet background is not drawn on a translucent top-level label.
    class ShellToolTipBubble : public QWidget {
    public:
        ShellToolTipBubble() : QWidget(nullptr, Qt::ToolTip | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint) {
            setAttribute(Qt::WA_TranslucentBackground);
            setAttribute(Qt::WA_ShowWithoutActivating);
            setAttribute(Qt::WA_TransparentForMouseEvents);
        }

        void setContent(const QString &text, const QColor &background, const QColor &foreground) {
            m_text = text;
            m_background = background;
            m_foreground = foreground;
            const QFontMetrics metrics(font());
            // Long tips wrap at about 320 px.
            const QRect bounds = metrics.boundingRect(QRect(0, 0, 320, 2000), Qt::TextWordWrap, text);
            resize(bounds.width() + 2 * kPadX + 2, bounds.height() + 2 * kPadY + 2);
            update();
        }

    protected:
        void paintEvent(QPaintEvent *) override {
            QPainter painter(this);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(m_background);
            painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
            painter.setPen(m_foreground);
            painter.setFont(font());
            painter.drawText(rect().adjusted(kPadX, kPadY, -kPadX, -kPadY), Qt::TextWordWrap | Qt::AlignLeft | Qt::AlignVCenter, m_text);
        }

    private:
        static constexpr int kPadX = 10;
        static constexpr int kPadY = 6;
        QString m_text;
        QColor m_background;
        QColor m_foreground;
    };
} // namespace

ShellToolTip::ShellToolTip(QObject *parent) : QObject(parent) {}

void ShellToolTip::install() {
    static bool installed = false;
    if (installed || qApp == nullptr) return;
    installed = true;
    qApp->installEventFilter(new ShellToolTip(qApp));
}

bool ShellToolTip::eventFilter(QObject *watched, QEvent *event) {
    const auto type = event->type();
    if (type == QEvent::ToolTip) {
        auto *widget = qobject_cast<QWidget *>(watched);
        if (widget == nullptr) return false;
        const QWidget *top = widget->window();
        if (top == nullptr || !top->property("shellWindow").toBool()) return false;
        if (widget->toolTip().isEmpty()) {
            hideTip();
            return false;
        }
        showFor(widget, static_cast<QHelpEvent *>(event)->globalPos());
        return true;
    }
    if (!m_bubble.isNull() && m_bubble->isVisible()) {
        switch (type) {
            case QEvent::Leave:
            case QEvent::Hide:
                if (watched == m_source) hideTip();
                break;
            case QEvent::MouseButtonPress:
            case QEvent::Wheel:
            case QEvent::KeyPress:
            case QEvent::WindowDeactivate:
                hideTip();
                break;
            default:
                break;
        }
    }
    return false;
}

void ShellToolTip::showFor(QWidget *widget, const QPoint &globalPos) {
    if (m_bubble.isNull()) {
        auto *bubble = new ShellToolTipBubble;
        auto *hideTimer = new QTimer(bubble);
        hideTimer->setObjectName(QStringLiteral("hideTimer"));
        hideTimer->setSingleShot(true);
        hideTimer->setInterval(6000);
        connect(hideTimer, &QTimer::timeout, this, &ShellToolTip::hideTip);
        m_bubble = bubble;
    }
    auto *bubble = static_cast<ShellToolTipBubble *>(m_bubble.data());
    const ShellPalette palette = ShellPalette::current();
    QFont font = widget->window()->font();
    font.setPixelSize(12);
    font.setBold(false);
    bubble->setFont(font);
    bubble->setContent(widget->toolTip(), palette.dark ? QColor(0xE8, 0xEE, 0xF5, 245) : QColor(0x01, 0x1D, 0x33, 240),
                       palette.dark ? QColor(0x01, 0x1D, 0x33) : QColor(Qt::white));

    QPoint pos = globalPos + QPoint(12, 20);
    if (const QScreen *screen = QGuiApplication::screenAt(globalPos); screen != nullptr) {
        const QRect area = screen->availableGeometry();
        if (pos.x() + bubble->width() > area.right()) pos.setX(area.right() - bubble->width() - 4);
        if (pos.y() + bubble->height() > area.bottom()) pos.setY(globalPos.y() - bubble->height() - 8);
    }
    bubble->move(pos);
    m_source = widget;
    if (!bubble->isVisible()) {
        bubble->setWindowOpacity(0.0);
        bubble->show();
        auto *fade = new QPropertyAnimation(bubble, "windowOpacity", bubble);
        fade->setDuration(140);
        fade->setStartValue(0.0);
        fade->setEndValue(1.0);
        fade->start(QAbstractAnimation::DeleteWhenStopped);
    }
    if (auto *timer = bubble->findChild<QTimer *>(QStringLiteral("hideTimer")); timer != nullptr) timer->start();
}

void ShellToolTip::hideTip() {
    if (!m_bubble.isNull()) m_bubble->hide();
    m_source = nullptr;
}

// ---------------------------------------------------------------------------------------------------------------------
// ShellBackdrop

ShellBackdrop::ShellBackdrop(QWidget *target) : QObject(target), m_target(target) {
    m_clock.start();
    m_frame = new QTimer(this);
    // 12 frames a second, as node-proxy.com in its light motion mode: the folds move slowly.
    m_frame->setInterval(83);
    connect(m_frame, &QTimer::timeout, this, [this] {
        const QWidget *top = m_target->window();
        if (m_target->isVisible() && !top->isMinimized()) m_target->update();
    });
    m_frame->start();
    target->installEventFilter(this);
}

void ShellBackdrop::install(QWidget *target) {
    if (target == nullptr || target->findChild<ShellBackdrop *>(QString(), Qt::FindDirectChildrenOnly) != nullptr) return;
    new ShellBackdrop(target);
}

bool ShellBackdrop::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_target && event->type() == QEvent::Paint) {
        // Under whatever the widget paints itself.
        QPainter painter(m_target);
        ShellPaintBackdrop(&painter, m_target->rect(), ShellPalette::current(), m_clock.elapsed() / 1000.0);
    }
    return false;
}

// ---------------------------------------------------------------------------------------------------------------------
// ShellLogo

ShellLogo::ShellLogo(int logoHeight, QWidget *parent) : QWidget(parent), m_height(logoHeight) {
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setAccessibleName(Brand::company());
}

void ShellLogo::setDark(bool dark) {
    if (m_dark == dark) return;
    m_dark = dark;
    update();
}

QSize ShellLogo::sizeHint() const {
    // logo-on-*.svg is 750 x 135.42.
    return {int(m_height * 750.0 / 135.42) + 1, m_height};
}

void ShellLogo::paintEvent(QPaintEvent *) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    const QSize hint = sizeHint();
    const QRectF target(0, (height() - hint.height()) / 2.0, qMin(width(), hint.width()), hint.height());
#ifdef NKR_HAS_QTSVG
    QSvgRenderer renderer(m_dark ? QStringLiteral(":/brand/logo-on-dark.svg") : QStringLiteral(":/brand/logo-on-light.svg"));
    if (renderer.isValid()) {
        renderer.render(&painter, target);
        return;
    }
#endif
    // Without Qt SVG: the gradient mark and the company name.
    const QPixmap mark(QStringLiteral(":/brand/mark-gradient@3x.png"));
    qreal x = target.left();
    if (!mark.isNull()) {
        const qreal markHeight = target.height() * 0.72;
        const qreal markWidth = markHeight * mark.width() / qMax(1, mark.height());
        painter.drawPixmap(QRectF(x, target.center().y() - markHeight / 2.0, markWidth, markHeight), mark, QRectF(mark.rect()));
        x += markWidth + target.height() * 0.25;
    }
    QFont font = this->font();
    font.setBold(true);
    font.setPixelSize(qMax(10, int(target.height() * 0.62)));
    painter.setFont(font);
    painter.setPen(m_dark ? QColor(Qt::white) : QColor(0x01, 0x1D, 0x33));
    painter.drawText(QRectF(x, target.top(), target.right() - x + 200, target.height()), Qt::AlignVCenter | Qt::AlignLeft, Brand::company());
}
