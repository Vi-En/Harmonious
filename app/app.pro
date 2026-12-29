TEMPLATE = app
TARGET = harmonious
CONFIG += c++20 link_pkgconfig warn_on
CONFIG -= app_bundle
QT += core gui widgets dbus svg network

QMAKE_CXXFLAGS += -std=c++20 -O2 -Wall -Wextra -Wno-unused-parameter
QMAKE_LFLAGS_RPATH =
QMAKE_LFLAGS += -Wl,--enable-new-dtags -Wl,-rpath,\'\$\$ORIGIN/../lib\'

INCLUDEPATH += $$PWD/../engine/include $$PWD/include

LIBS += $$OUT_PWD/../engine/libharmonious_engine.a -lpthread -ldl
PRE_TARGETDEPS += $$OUT_PWD/../engine/libharmonious_engine.a

PKGCONFIG += libavformat libavcodec libavutil libswresample soxr fftw3 libebur128 rubberband alsa libpipewire-0.3 taglib sqlite3

HEADERS += \
    include/Motion.h \
    include/IconEngine.h \
    include/IconButton.h \
    include/NumericScrubberWidget.h \
    include/AnimatedStackWidget.h \
    include/Theme.h \
    include/SettingsStore.h \
    include/TitleBarWidget.h \
    include/TrackTableModel.h \
    include/NowPlayingWidget.h \
    include/OnlineMetadataService.h \
    include/SoulseekWidget.h \
    include/ModuleManager.h \
    include/RemixStudioWidget.h \
    include/SoundCalibrationWidget.h \
    include/RotaryKnobWidget.h \
    include/SegmentedSwitchWidget.h \
    include/TactileToggleWidget.h \
    include/EqCurveWidget.h \
    include/SpectrumMeterWidget.h \
    include/WaveformSeekbarWidget.h \
    include/LyricsWidget.h \
    include/TagEditorDialog.h \
    include/SignalPathDialog.h \
    include/DspStudioWidget.h \
    include/OutputSettingsWidget.h \
    include/LibraryWidget.h \
    include/QueuePanelWidget.h \
    include/TransportBarWidget.h \
    include/MprisService.h \
    include/MainWindow.h

SOURCES += \
    src/Motion.cpp \
    src/IconEngine.cpp \
    src/IconButton.cpp \
    src/NumericScrubberWidget.cpp \
    src/AnimatedStackWidget.cpp \
    src/Theme.cpp \
    src/SettingsStore.cpp \
    src/TitleBarWidget.cpp \
    src/TrackTableModel.cpp \
    src/NowPlayingWidget.cpp \
    src/OnlineMetadataService.cpp \
    src/SoulseekWidget.cpp \
    src/ModuleManager.cpp \
    src/RemixStudioWidget.cpp \
    src/SoundCalibrationWidget.cpp \
    src/RotaryKnobWidget.cpp \
    src/SegmentedSwitchWidget.cpp \
    src/TactileToggleWidget.cpp \
    src/EqCurveWidget.cpp \
    src/SpectrumMeterWidget.cpp \
    src/WaveformSeekbarWidget.cpp \
    src/LyricsWidget.cpp \
    src/TagEditorDialog.cpp \
    src/SignalPathDialog.cpp \
    src/DspStudioWidget.cpp \
    src/OutputSettingsWidget.cpp \
    src/LibraryWidget.cpp \
    src/QueuePanelWidget.cpp \
    src/TransportBarWidget.cpp \
    src/MprisService.cpp \
    src/MainWindow.cpp \
    src/main.cpp
