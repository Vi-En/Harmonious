TEMPLATE = app
TARGET = harmonious_tests
CONFIG += console c++20 link_pkgconfig warn_on
CONFIG -= app_bundle
QT -= core gui

QMAKE_CXXFLAGS += -std=c++20 -O2 -Wall -Wextra -Wno-unused-parameter

INCLUDEPATH += $$PWD/../engine/include

LIBS += $$OUT_PWD/../engine/libharmonious_engine.a -lpthread -ldl
PRE_TARGETDEPS += $$OUT_PWD/../engine/libharmonious_engine.a

PKGCONFIG += libavformat libavcodec libavutil libswresample soxr fftw3 libebur128 rubberband alsa libpipewire-0.3 taglib sqlite3

SOURCES += \
    test_main.cpp
