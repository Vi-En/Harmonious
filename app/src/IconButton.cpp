#include "IconButton.h"
#include "Theme.h"

#include <QFontMetrics>
#include <QMouseEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>

namespace harmonious::ui {

IconButton::IconButton(IconId icon, QWidget* parent)
    : QAbstractButton(parent), icon_(icon), checkedIcon_(icon) {
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover, true);
    setFocusPolicy(Qt::TabFocus);
    connect(this, &QAbstractButton::toggled, this, [this](bool on) {
        check_.setTarget(on ? 1.0 : 0.0);
        animate();
    });
}

IconButton::IconButton(IconId icon, const QString& text, Style style, QWidget* parent)
    : IconButton(icon, parent) {
    setText(text);
    style_ = style;
    if (style_ == Style::SidebarNav) {
        setFixedHeight(34);
    }
}

void IconButton::setIconId(IconId id) {
    if (icon_ != id) {
        icon_ = id;
        update();
    }
}

void IconButton::setCheckedIconId(IconId id) {
    checkedIcon_ = id;
    hasCheckedIcon_ = true;
    update();
}

void IconButton::setStyleKind(Style style) {
    style_ = style;
    if (style_ == Style::SidebarNav) setFixedHeight(34);
    updateGeometry();
    update();
}

void IconButton::setIconSizePx(int px) {
    iconPx_ = px;
    updateGeometry();
    update();
}

void IconButton::setActiveColor(const QColor& c) {
    activeColor_ = c;
    useActiveColor_ = true;
    update();
}

void IconButton::setCustomText(const QString& text) {
    setText(text);
    updateGeometry();
    update();
}

void IconButton::setDotColor(const QColor& c, bool show) {
    dotColor_ = c;
    showDot_ = show;
    update();
}

QSize IconButton::sizeHint() const {
    if (style_ == Style::FocalCircle) return QSize(40, 40);
    if (style_ == Style::SidebarNav) return QSize(188, 34);
    const QString t = text();
    if (t.isEmpty()) return QSize(32, 32);
    QFontMetrics fm(font());
    const int w = 12 + iconPx_ + 7 + fm.horizontalAdvance(t) + 12 + (showDot_ ? 12 : 0);
    return QSize(std::max(64, w), 30);
}

QSize IconButton::minimumSizeHint() const {
    return sizeHint();
}

void IconButton::enterEvent(QEnterEvent* event) {
    hover_.setTarget(1.0);
    animate();
    QAbstractButton::enterEvent(event);
}

void IconButton::leaveEvent(QEvent* event) {
    hover_.setTarget(0.0);
    animate();
    QAbstractButton::leaveEvent(event);
}

void IconButton::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        press_.setTarget(1.0);
        animate();
    }
    QAbstractButton::mousePressEvent(event);
}

void IconButton::mouseReleaseEvent(QMouseEvent* event) {
    press_.setTarget(0.0);
    animate();
    QAbstractButton::mouseReleaseEvent(event);
}

void IconButton::changeEvent(QEvent* event) {
    if (event->type() == QEvent::EnabledChange) update();
    QAbstractButton::changeEvent(event);
}

void IconButton::nextCheckState() {
    QAbstractButton::nextCheckState();
    check_.setTarget(isChecked() ? 1.0 : 0.0);
    animate();
}

void IconButton::animate() {
    if (MotionClock::instantMode()) {
        hover_.snap(hover_.target());
        press_.snap(press_.target());
        check_.snap(check_.target());
        update();
        return;
    }
    if (animSub_ != 0) return;
    animSub_ = MotionClock::instance().subscribe(this, [this](double dt) {
        const bool a = hover_.step(dt);
        const bool b = press_.step(dt);
        const bool c = check_.step(dt);
        update();
        const bool keep = a || b || c;
        if (!keep) animSub_ = 0;
        return keep;
    });
}

void IconButton::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const auto& pal = themePalette();
    const double h = hover_.value();
    const double pr = press_.value();
    const double ck = isCheckable() ? check_.value() : 0.0;
    const QColor effActive = useActiveColor_ ? activeColor_ : pal.accent;

    const double scale = 1.0 - pr * (style_ == Style::FocalCircle ? 0.07 : 0.045);
    p.translate(width() * 0.5, height() * 0.5);
    p.scale(scale, scale);
    p.translate(-width() * 0.5, -height() * 0.5);

    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);

    if (style_ == Style::FocalCircle) {
        const double rad = std::min(r.width(), r.height()) * 0.5 - 1.0;
        const QPointF c = r.center();
        const QColor fill = lerpColor(pal.accent, pal.accentHover, h * (1.0 - pr * 0.4));
        p.setPen(Qt::NoPen);
        p.setBrush(fill);
        p.drawEllipse(c, rad, rad);

        // Subtle machined inner top sheen
        p.setPen(QPen(QColor(255, 255, 255, 48), 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(c, rad - 0.6, rad - 0.6);

        const IconId id = (isChecked() && hasCheckedIcon_) ? checkedIcon_ : icon_;
        paintIcon(p, id, QRectF(c.x() - iconPx_ * 0.5, c.y() - iconPx_ * 0.5, iconPx_, iconPx_),
                  QColor("#FFFFFF"), 1.6);
        return;
    }

    if (style_ == Style::SidebarNav) {
        QColor bg = Qt::transparent;
        if (ck > 0.01) {
            bg = lerpColor(Qt::transparent, pal.bgHover, ck);
        } else if (h > 0.01) {
            QColor hv = pal.bgHover;
            hv.setAlphaF(0.65 * h);
            bg = hv;
        }
        if (bg.alpha() > 0) {
            p.setPen(Qt::NoPen);
            p.setBrush(bg);
            p.drawRoundedRect(QRectF(0, 1, width(), height() - 2), 7, 7);
        }

        const QColor fg = lerpColor(lerpColor(pal.textSecondary, pal.textPrimary, h), pal.textPrimary, ck);
        const double icY = (height() - iconPx_) * 0.5;
        paintIcon(p, (isChecked() && hasCheckedIcon_) ? checkedIcon_ : icon_,
                  QRectF(12, icY, iconPx_, iconPx_), fg, 1.45);

        QFont f = font();
        f.setPixelSize(13);
        f.setWeight(ck > 0.5 ? QFont::DemiBold : QFont::Medium);
        p.setFont(f);
        p.setPen(fg);
        p.drawText(QRectF(12 + iconPx_ + 10, 0, width() - (12 + iconPx_ + 18), height()),
                   Qt::AlignVCenter | Qt::AlignLeft, text());
        return;
    }

    if (style_ == Style::Tonal) {
        QColor bg = lerpColor(pal.bgElevated, pal.bgHover, h);
        QColor border = lerpColor(pal.hairline, pal.hairlineStrong, std::max(h, ck));
        if (useActiveColor_ && ck > 0.01) {
            QColor tint = effActive;
            tint.setAlphaF(currentTheme() == ThemeMode::BraunCeramic ? 0.11 * ck : 0.15 * ck);
            bg = lerpColor(bg, tint, ck);
            QColor bd = effActive;
            bd.setAlphaF(0.45 * ck);
            border = lerpColor(border, bd, ck);
        }
        p.setPen(QPen(border, 1.0));
        p.setBrush(bg);
        p.drawRoundedRect(r, 7, 7);
    } else {
        // Ghost
        QColor bg = Qt::transparent;
        if (h > 0.01) {
            bg = pal.bgHover;
            bg.setAlphaF(0.8 * h);
        } else if (ck > 0.01 && !useActiveColor_) {
            bg = pal.bgHover;
            bg.setAlphaF(0.55 * ck);
        }
        if (bg.alpha() > 0) {
            p.setPen(Qt::NoPen);
            p.setBrush(bg);
            p.drawRoundedRect(r.adjusted(1, 1, -1, -1), 6, 6);
        }
    }

    const QColor baseFg = isEnabled() ? pal.textSecondary : pal.textMuted;
    const QColor activeFg = useActiveColor_ ? effActive : pal.textPrimary;
    const QColor fg = lerpColor(lerpColor(baseFg, pal.textPrimary, h), activeFg, ck);

    const IconId id = (isChecked() && hasCheckedIcon_) ? checkedIcon_ : icon_;
    if (text().isEmpty()) {
        paintIcon(p, id, QRectF((width() - iconPx_) * 0.5, (height() - iconPx_) * 0.5, iconPx_, iconPx_),
                  fg, 1.5);
    } else {
        QFont f = makeUiFont(12, ck > 0.5 ? QFont::DemiBold : QFont::Medium);
        p.setFont(f);
        const QFontMetrics fm(f);
        const double leadW = showDot_ ? 6.0 : static_cast<double>(iconPx_);
        const double gap = 6.0;
        const double textW = fm.horizontalAdvance(text());
        const double contentW = leadW + gap + textW;
        double x = (width() - contentW) * 0.5;
        if (showDot_) {
            p.setPen(Qt::NoPen);
            p.setBrush(dotColor_);
            p.drawEllipse(QPointF(x + 3.0, height() * 0.5), 3.0, 3.0);
            x += leadW + gap;
        } else {
            paintIcon(p, id, QRectF(x, (height() - iconPx_) * 0.5, iconPx_, iconPx_), fg, 1.45);
            x += leadW + gap;
        }
        p.setPen(fg);
        p.drawText(QRectF(x, 0, textW + 4.0, height()), Qt::AlignVCenter | Qt::AlignLeft, text());
    }

    if (hasFocus()) {
        QColor fc = pal.accent;
        fc.setAlphaF(0.6);
        p.setPen(QPen(fc, 1.2));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(r.adjusted(1, 1, -1, -1), 7, 7);
    }
}

} // namespace harmonious::ui
