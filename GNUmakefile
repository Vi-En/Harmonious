.PHONY: all build test devices smoke run appimage install uninstall clean

QMAKE ?= $(shell command -v qmake6 || command -v qmake-qt6 || ([ -x /usr/lib/qt6/bin/qmake ] && echo /usr/lib/qt6/bin/qmake) || ([ -x /usr/lib64/qt6/bin/qmake ] && echo /usr/lib64/qt6/bin/qmake) || echo qmake6)
NPROC ?= $(shell nproc)
PREFIX ?= /usr
DESTDIR ?=

all: build

build:
	$(QMAKE) harmonious.pro -o Makefile.qmake
	$(MAKE) -f Makefile.qmake -j$(NPROC)

test: build
	./tests/harmonious_tests

devices: build
	env -u DISPLAY -u WAYLAND_DISPLAY ./app/harmonious --list-devices

smoke: build
	QT_QPA_PLATFORM=offscreen ./app/harmonious --smoke-test

run: build
	./app/harmonious

appimage:
	./packaging/build-appimage.sh

install: build
	install -Dm755 app/harmonious "$(DESTDIR)$(PREFIX)/bin/harmonious"
	install -Dm644 packaging/harmonious.desktop "$(DESTDIR)$(PREFIX)/share/applications/harmonious.desktop"
	install -Dm644 packaging/harmonious.svg "$(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps/harmonious.svg"
	install -Dm644 LICENSE "$(DESTDIR)$(PREFIX)/share/licenses/harmonious/LICENSE"

uninstall:
	rm -f "$(DESTDIR)$(PREFIX)/bin/harmonious"
	rm -f "$(DESTDIR)$(PREFIX)/share/applications/harmonious.desktop"
	rm -f "$(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps/harmonious.svg"
	rm -f "$(DESTDIR)$(PREFIX)/share/licenses/harmonious/LICENSE"

clean:
	@if [ -f Makefile.qmake ]; then $(MAKE) -f Makefile.qmake clean || true; fi
	rm -f Makefile.qmake engine/Makefile tests/Makefile app/Makefile
	rm -f engine/libharmonious_engine.a tests/harmonious_tests app/harmonious
	rm -rf dist/Harmonious.AppDir
