#pragma once

#include <QColor>
#include <QElapsedTimer>
#include <QObject>
#include <QTimer>

#include <cstdint>
#include <functional>
#include <vector>

class QAbstractScrollArea;
class QEvent;

namespace harmonious::ui {

struct SpringParams {
    double stiffness = 440.0;
    double damping = 32.0;
    double epsilon = 0.001;

    static constexpr SpringParams Snappy()      { return {440.0, 32.0, 0.001}; }
    static constexpr SpringParams Fluid()       { return {260.0, 27.0, 0.001}; }
    static constexpr SpringParams TactileKnob() { return {340.0, 28.0, 0.0005}; }
    static constexpr SpringParams Soft()        { return {180.0, 24.0, 0.001}; }
};

// Centralized display-paced clock (60-144 Hz, sleeps when no subscribers are active).
class MotionClock : public QObject {
    Q_OBJECT
public:
    using TickFn = std::function<bool(double dt)>; // return false to unsubscribe automatically

    static MotionClock& instance();

    static bool instantMode();
    static void setInstantMode(bool on);

    uint64_t subscribe(QObject* owner, TickFn fn);
    void unsubscribe(uint64_t id);
    void nudge();

    size_t activeSubscriberCount() const { return entries_.size(); }
    int targetIntervalMs() const { return intervalMs_; }

private:
    explicit MotionClock(QObject* parent = nullptr);
    void onTick();
    void updateRefreshRate();

    struct Entry {
        uint64_t id = 0;
        QObject* owner = nullptr;
        TickFn fn;
    };

    QTimer timer_;
    QElapsedTimer elapsed_;
    std::vector<Entry> entries_;
    uint64_t nextId_ = 1;
    int intervalMs_ = 16;
    bool inTick_ = false;
    static bool instantMode_;
};

// Damped Hooke's law spring scalar with velocity tracking (for elastic stretch & momentum).
class SpringValue {
public:
    explicit SpringValue(double initial = 0.0, SpringParams params = SpringParams::Snappy())
        : value_(initial), target_(initial), params_(params) {}

    double value() const { return value_; }
    double target() const { return target_; }
    double velocity() const { return velocity_; }
    bool settled() const;

    void setParams(SpringParams p) { params_ = p; }
    void snap(double v);
    void setTarget(double t);
    void addVelocity(double dv) { velocity_ += dv; }
    bool step(double dt); // returns true if still animating

private:
    double value_ = 0.0;
    double target_ = 0.0;
    double velocity_ = 0.0;
    SpringParams params_;
};

// Perceptual linear RGBA interpolation.
QColor lerpColor(const QColor& a, const QColor& b, double t);

// Smooth cubic ease-out helper.
double easeOutCubic(double t);

// Kinetic inertial wheel scroll filter for any QAbstractScrollArea (tables, lists, trees, scroll panes).
class SmoothScrollFilter : public QObject {
    Q_OBJECT
public:
    explicit SmoothScrollFilter(QAbstractScrollArea* area, Qt::Orientation orientation = Qt::Vertical);
    static void attach(QAbstractScrollArea* area, Qt::Orientation orientation = Qt::Vertical);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void ensureRunning();

    QAbstractScrollArea* area_ = nullptr;
    Qt::Orientation orientation_ = Qt::Vertical;
    SpringValue scrollSpring_{0.0, {220.0, 28.0, 0.25}};
    uint64_t subId_ = 0;
    int lastWritten_ = -1;
};

} // namespace harmonious::ui
