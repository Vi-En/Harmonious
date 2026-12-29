TEMPLATE = lib
TARGET = harmonious_engine
CONFIG += staticlib c++20 link_pkgconfig warn_on
QT -= core gui

QMAKE_CXXFLAGS += -std=c++20 -O2 -Wall -Wextra -Wno-unused-parameter -fPIC
QMAKE_CFLAGS += -std=c11 -O2 -Wall -Wextra -Wno-unused-parameter -fPIC

PKGCONFIG += libavformat libavcodec libavutil libswresample soxr fftw3 libebur128 rubberband alsa libpipewire-0.3 taglib sqlite3

INCLUDEPATH += $$PWD/include $$PWD/src/output

HEADERS += \
    include/harmonious/core/AudioFormat.h \
    include/harmonious/core/RingBuffer.h \
    include/harmonious/core/SamplePacking.h \
    include/harmonious/core/MeterSnapshot.h \
    include/harmonious/dsp/DspConfig.h \
    include/harmonious/dsp/Biquad64.h \
    include/harmonious/dsp/ParametricEq.h \
    include/harmonious/dsp/AutoEqParser.h \
    include/harmonious/dsp/CalibrationMath.h \
    include/harmonious/dsp/Crossfeed64.h \
    include/harmonious/dsp/Ambiophonics64.h \
    include/harmonious/dsp/ChannelDelay64.h \
    include/harmonious/dsp/AdaptiveLoudness64.h \
    include/harmonious/dsp/Agc64.h \
    include/harmonious/dsp/DsdModulator64.h \
    include/harmonious/dsp/Convolver64.h \
    include/harmonious/dsp/TimePitch64.h \
    include/harmonious/dsp/Dynamics64.h \
    include/harmonious/dsp/Dither64.h \
    include/harmonious/dsp/SoxrResampler64.h \
    include/harmonious/dsp/SpectrumAnalyzer.h \
    include/harmonious/dsp/FftwMutex.h \
    include/harmonious/dsp/DspPipeline.h \
    include/harmonious/decode/AudioDecoder.h \
    include/harmonious/decode/LoudnessScanner.h \
    include/harmonious/decode/WaveformGenerator.h \
    include/harmonious/output/AudioOutput.h \
    include/harmonious/output/DacProfiles.h \
    include/harmonious/output/AlsaOutput.h \
    include/harmonious/output/PipeWireOutput.h \
    include/harmonious/output/NullOutput.h \
    include/harmonious/engine/PlaybackEngine.h \
    include/harmonious/library/TrackMetadata.h \
    include/harmonious/library/CueSheetParser.h \
    include/harmonious/library/LyricsParser.h \
    include/harmonious/library/LibraryDatabase.h \
    include/harmonious/remix/BpmKeyAnalyzer.h \
    include/harmonious/remix/StemSeparator.h \
    include/harmonious/remix/RemixEngine.h \
    include/harmonious/remix/AutoMixEngine.h \
    src/output/pipewire_bridge.h

SOURCES += \
    src/dsp/Biquad64.cpp \
    src/dsp/ParametricEq.cpp \
    src/dsp/AutoEqParser.cpp \
    src/dsp/CalibrationMath.cpp \
    src/dsp/Crossfeed64.cpp \
    src/dsp/Ambiophonics64.cpp \
    src/dsp/ChannelDelay64.cpp \
    src/dsp/AdaptiveLoudness64.cpp \
    src/dsp/Agc64.cpp \
    src/dsp/DsdModulator64.cpp \
    src/dsp/Convolver64.cpp \
    src/dsp/TimePitch64.cpp \
    src/dsp/Dynamics64.cpp \
    src/dsp/Dither64.cpp \
    src/dsp/SoxrResampler64.cpp \
    src/dsp/SpectrumAnalyzer.cpp \
    src/dsp/DspPipeline.cpp \
    src/decode/AudioDecoder.cpp \
    src/decode/LoudnessScanner.cpp \
    src/decode/WaveformGenerator.cpp \
    src/output/DacProfiles.cpp \
    src/output/AlsaOutput.cpp \
    src/output/pipewire_bridge.c \
    src/output/PipeWireOutput.cpp \
    src/output/NullOutput.cpp \
    src/engine/PlaybackEngine.cpp \
    src/library/TrackMetadata.cpp \
    src/library/CueSheetParser.cpp \
    src/library/LyricsParser.cpp \
    src/library/LibraryDatabase.cpp \
    src/remix/BpmKeyAnalyzer.cpp \
    src/remix/StemSeparator.cpp \
    src/remix/RemixEngine.cpp \
    src/remix/AutoMixEngine.cpp
