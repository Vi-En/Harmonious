#pragma once

#include "harmonious/core/AudioFormat.h"

#include <QDialog>

namespace harmonious::ui {

class SignalPathDialog : public QDialog {
    Q_OBJECT
public:
    explicit SignalPathDialog(const SignalPathSnapshot& snapshot, QWidget* parent = nullptr);
};

} // namespace harmonious::ui
