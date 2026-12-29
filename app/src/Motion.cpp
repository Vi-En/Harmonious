#include "Motion.h"

#include <QAbstractScrollArea>
#include <QGuiApplication>
#include <QPointer>
#include <QScreen>
#include <QScrollBar>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace harmonious::ui {

bool MotionClock::instantMode_ = false;

MotionClock& MotionClock::instance() {
    static MotionClock inst;
    return inst;
}

bool MotionClock::instantMode() { return instantMode_; }

void MotionClock::setInstantMode(bool on) {
    instantMode_ = on;
}

MotionClock::MotionClock(QObject* parent)
    : QObject(parent) {
    timer_.setTimerType(Qt::PreciseTimer);
    updateRefreshRate();
    connect(&timer_, &QTimer::timeout, this, &MotionClock::onTick);
    if (auto* app = qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
        connect(app, &QGuiApplication::primaryScreenChanged, this, [this]() {
            updateRefreshRate();
        });
    }
}

void MotionClock::updateRefreshRate() {
    // Pace smoothly at the primary display's native refresh rate (clamped 30..240 Hz).
    double hz = 60.0;
    if (auto* screen = QGuiApplication::primaryScreen()) {
        const double r = screen->refreshRate();
        if (r >= 30.0 && r <= 240.0) hz = r;
    }
    intervalMs_ = std::max(4, static_cast<int>(std::floor(1000.0 / hz)));
    timer_.setInterval(intervalMs_);
}

uint64_t MotionClock::subscribe(QObject* owner, TickFn fn) {
    const uint64_t id = nextId_++;
    if (owner) {
        connect(owner, &QObject::destroyed, this, [this, id]() { unsubscribe(id); });
    }
    entries_.push_back({id, owner, std::move(fn)});
    nudge();
    return id;
}

void MotionClock::unsubscribe(uint64_t id) {
    if (id == 0) return;
    if (inTick_) {
        for (auto& e : entries_) {
            if (e.id == id) {
                e.fn = nullptr;
                break;
            }
        }
        return;
    }
    entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                  [id](const Entry& e) { return e.id == id; }),
                   entries_.end());
    if (entries_.empty() && timer_.isActive()) {
        timer_.stop();
    }
}

void MotionClock::nudge() {
    if (entries_.empty()) return;
    if (!timer_.isActive()) {
        elapsed_.restart();
        timer_.start(intervalMs_);
    }
}

void MotionClock::onTick() {
    const double rawDt = static_cast<double>(elapsed_.nsecsElapsed()) * 1e-9;
    const double targetSec = static_cast<double>(intervalMs_) * 0.001;
    if (!instantMode_ && rawDt < targetSec * 0.80) {
        return;
    }
    elapsed_.restart();
    const double dt = std::clamp(rawDt, 0.001, 0.033);

    inTick_ = true;
    for (size_t i = 0; i < entries_.size(); ++i) {
        if (!entries_[i].fn) continue;
        const bool keep = entries_[i].fn(dt);
        if (!keep) entries_[i].fn = nullptr;
    }
    inTick_ = false;

    entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                  [](const Entry& e) { return !e.fn; }),
                   entries_.end());

    if (entries_.empty()) {
        timer_.stop();
    }
}

bool SpringValue::settled() const {
    return std::abs(value_ - target_) <= params_.epsilon &&
           std::abs(velocity_) <= params_.epsilon * 20.0;
}

void SpringValue::snap(double v) {
    value_ = v;
    target_ = v;
    velocity_ = 0.0;
}

void SpringValue::setTarget(double t) {
    target_ = t;
    if (MotionClock::instantMode()) {
        snap(t);
    }
}

bool SpringValue::step(double dt) {
    if (MotionClock::instantMode()) {
        snap(target_);
        return false;
    }
    // Semi-implicit Euler with sub-stepping for unconditional stability up to high stiffness
    const int substeps = 2;
    const double h = std::clamp(dt, 0.001, 0.033) / substeps;
    for (int i = 0; i < substeps; ++i) {
        const double force = -params_.stiffness * (value_ - target_) - params_.damping * velocity_;
        velocity_ += force * h;
        value_ += velocity_ * h;
    }
    if (settled()) {
        value_ = target_;
        velocity_ = 0.0;
        return false;
    }
    return true;
}

QColor lerpColor(const QColor& a, const QColor& b, double t) {
    const double u = std::clamp(t, 0.0, 1.0);
    return QColor::fromRgbF(
        static_cast<float>(a.redF() + (b.redF() - a.redF()) * u),
        static_cast<float>(a.greenF() + (b.greenF() - a.greenF()) * u),
        static_cast<float>(a.blueF() + (b.blueF() - a.blueF()) * u),
        static_cast<float>(a.alphaF() + (b.alphaF() - a.alphaF()) * u));
}

double easeOutCubic(double t) {
    const double u = 1.0 - std::clamp(t, 0.0, 1.0);
    return 1.0 - u * u * u;
}

SmoothScrollFilter::SmoothScrollFilter(QAbstractScrollArea* area, Qt::Orientation orientation)
    : QObject(area), area_(area), orientation_(orientation) {
    if (area_ && area_->viewport()) {
        area_->viewport()->installEventFilter(this);
        area_->installEventFilter(this);
    }
}

void SmoothScrollFilter::attach(QAbstractScrollArea* area, Qt::Orientation orientation) {
    if (!area) return;
    new SmoothScrollFilter(area, orientation);
}

bool SmoothScrollFilter::eventFilter(QObject* watched, QEvent* event) {
    if (!area_ || event->type() != QEvent::Wheel) {
        return QObject::eventFilter(watched, event);
    }
    auto* we = static_cast<QWheelEvent*>(event);
    // Allow Ctrl+Wheel zoom or nested handlers to bypass
    if (we->modifiers() & Qt::ControlModifier) {
        return QObject::eventFilter(watched, event);
    }

    QScrollBar* sb = (orientation_ == Qt::Horizontal)
        ? area_->horizontalScrollBar()
        : area_->verticalScrollBar();
    if (!sb || sb->maximum() <= sb->minimum()) {
        return QObject::eventFilter(watched, event);
    }

    double delta = 0.0;
    if (!we->pixelDelta().isNull()) {
        delta = (orientation_ == Qt::Horizontal) ? we->pixelDelta().x() : we->pixelDelta().y();
        if (std::abs(delta) < 0.1 && orientation_ == Qt::Horizontal) {
            delta = we->pixelDelta().y();
        }
    } else {
        const double angle = (orientation_ == Qt::Horizontal && we->angleDelta().x() != 0)
            ? we->angleDelta().x()
            : we->angleDelta().y();
        delta = (angle / 120.0) * std::max(54.0, sb->singleStep() * 2.6);
    }
    if (std::abs(delta) < 0.01) return false;

    const double curVal = static_cast<double>(sb->value());
    if (subId_ == 0 || std::abs(curVal - lastWritten_) > 4.0) {
        scrollSpring_.snap(curVal);
    }

    const double nextTarget = std::clamp(scrollSpring_.target() - delta,
                                         static_cast<double>(sb->minimum()),
                                         static_cast<double>(sb->maximum()));
    scrollSpring_.setTarget(nextTarget);
    if (MotionClock::instantMode()) {
        sb->setValue(static_cast<int>(std::round(nextTarget)));
    } else {
        ensureRunning();
    }
    we->accept();
    return true;
}

void SmoothScrollFilter::ensureRunning() {
    if (subId_ != 0) return;
    QPointer<QAbstractScrollArea> safeArea(area_);
    subId_ = MotionClock::instance().subscribe(this, [this, safeArea](double dt) {
        if (!safeArea) {
            subId_ = 0;
            return false;
        }
        QScrollBar* sb = (orientation_ == Qt::Horizontal)
            ? safeArea->horizontalScrollBar()
            : safeArea->verticalScrollBar();
        if (!sb) {
            subId_ = 0;
            return false;
        }
        const bool alive = scrollSpring_.step(dt);
        const int v = std::clamp(static_cast<int>(std::round(scrollSpring_.value())),
                                 sb->minimum(), sb->maximum());
        lastWritten_ = v;
        sb->setValue(v);
        if (!alive) subId_ = 0;
        return alive;
    });
}

} // namespace harmonious::ui
