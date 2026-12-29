.PHONY: all build test devices smoke run appimage clean

QMAKE ?= $(shell command -v qmake6 || command -v qmake-qt6 || ([ -x /usr/lib/qt6/bin/qmake ] && echo /usr/lib/qt6/bin/qmake) || ([ -x /usr/lib64/qt6/bin/qmake ] && echo /usr/lib64/qt6/bin/qmake) || echo qmake6)
NPROC ?= $(shell nproc)

all: build

build:
	$(QMAKE) harmonious.pro -o Makefile.qmake
	$(MAKE) -f Makefile.qmake -j$(NPROC)

test: build
	./tests/harmonious_tests

devices: build
	./app/harmonious --list-devices

smoke: build
	QT_QPA_PLATFORM=offscreen ./app/harmonious --smoke-test

run: build
	./app/harmonious

appimage:
	./packaging/build-appimage.sh

clean:
	@if [ -f Makefile.qmake ]; then $(MAKE) -f Makefile.qmake clean || true; fi
	rm -f Makefile.qmake engine/Makefile tests/Makefile app/Makefile
	rm -f engine/libharmonious_engine.a tests/harmonious_tests app/harmonious
	rm -rf dist/Harmonious.AppDir
