#include "MainWindow.h"
#include "SettingsStore.h"
#include "Theme.h"

#include "harmonious/engine/PlaybackEngine.h"

#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QIcon>
#include <QStandardPaths>
#include <iostream>

namespace {
bool hasFlag(int argc, char* argv[], const char* flag) {
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], flag) == 0) return true;
    }
    return false;
}

bool installDesktopIntegration(const QString& exePath) {
    const QString appDir = QFileInfo(exePath).absolutePath();
    const QString appsDir = QStandardPaths::writableLocation(QStandardPaths::ApplicationsLocation);
    const QString iconsDir = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
                           + "/icons/hicolor/scalable/apps";
    QDir().mkpath(appsDir);
    QDir().mkpath(iconsDir);

    const QStringList svgCandidates = {
        appDir + "/../share/icons/hicolor/scalable/apps/harmonious.svg",
        appDir + "/../packaging/harmonious.svg"
    };
    const QString dstIcon = iconsDir + "/harmonious.svg";
    for (const QString& c : svgCandidates) {
        if (QFileInfo::exists(c)) {
            QFile::remove(dstIcon);
            QFile::copy(c, dstIcon);
            break;
        }
    }

    QString execCmd = qEnvironmentVariable("APPIMAGE");
    if (execCmd.isEmpty()) execCmd = QFileInfo(exePath).absoluteFilePath();
    const QString dstDesktop = appsDir + "/harmonious.desktop";
    QFile f(dstDesktop);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        std::cerr << "Failed to write " << dstDesktop.toStdString() << "\n";
        return false;
    }
    const QString content = QStringLiteral(
        "[Desktop Entry]\n"
        "Type=Application\n"
        "Name=Harmonious\n"
        "GenericName=Music Player\n"
        "Comment=100% Offline 64-bit Reference Desktop Music Suite\n"
        "Exec=\"%1\" %U\n"
        "Icon=harmonious\n"
        "Terminal=false\n"
        "Categories=AudioVideo;Audio;Player;Music;\n"
        "MimeType=audio/flac;audio/mpeg;audio/mp4;audio/ogg;audio/x-wav;audio/x-aiff;audio/x-ape;audio/dsd;audio/x-dsd;audio/x-cue;\n"
        "Actions=PlayPause;Next;\n\n"
        "[Desktop Action PlayPause]\n"
        "Name=Play / Pause\n"
        "Exec=dbus-send --session --type=method_call --dest=org.mpris.MediaPlayer2.harmonious /org/mpris/MediaPlayer2 org.mpris.MediaPlayer2.Player.PlayPause\n\n"
        "[Desktop Action Next]\n"
        "Name=Next Track\n"
        "Exec=dbus-send --session --type=method_call --dest=org.mpris.MediaPlayer2.harmonious /org/mpris/MediaPlayer2 org.mpris.MediaPlayer2.Player.Next\n"
    ).arg(execCmd);
    f.write(content.toUtf8());
    f.close();
    std::cout << "Installed desktop entry: " << dstDesktop.toStdString() << "\n";
    std::cout << "Installed icon: " << dstIcon.toStdString() << "\n";
    return true;
}
} // namespace

int main(int argc, char* argv[]) {
    // Handle headless CLI flags BEFORE constructing QApplication so terminals without DISPLAY/WAYLAND_DISPLAY work cleanly.
    if (hasFlag(argc, argv, "-v") || hasFlag(argc, argv, "--version")) {
        std::cout << "Harmonious 4.2.0\n";
        return 0;
    }
    if (hasFlag(argc, argv, "-h") || hasFlag(argc, argv, "--help")) {
        std::cout << "Harmonious 4.2.0 — 100% Offline 64-bit Reference Desktop Music Suite\n\n"
                  << "Usage: harmonious [options] [files...]\n\n"
                  << "Options:\n"
                  << "  -h, --help                 Display this help message and exit.\n"
                  << "  -v, --version              Display version information and exit.\n"
                  << "  --list-devices             Enumerate PipeWire, ALSA, and Null devices and exit.\n"
                  << "  --install-desktop          Install desktop entry & icon into ~/.local/share/.\n"
                  << "  --smoke-test               Construct UI, render all pages offscreen, and exit.\n"
                  << "  --screenshot-dir <dir>     Save screenshots during --smoke-test.\n";
        return 0;
    }
    if (hasFlag(argc, argv, "--list-devices")) {
        const auto devices = harmonious::PlaybackEngine::enumerateAllDevices();
        for (const auto& d : devices) {
            std::cout << "[" << d.backend << "] " << d.id << " — " << d.name;
            if (d.isExclusiveHardware) std::cout << " (Exclusive HW)";
            std::cout << "\n";
        }
        return 0;
    }
    if (hasFlag(argc, argv, "--install-desktop")) {
        QCoreApplication core(argc, argv);
        core.setApplicationName("Harmonious");
        return installDesktopIntegration(QString::fromLocal8Bit(argv[0])) ? 0 : 1;
    }

    QApplication app(argc, argv);
    app.setApplicationName("Harmonious");
    app.setApplicationVersion("4.2.0");
    app.setOrganizationName("Harmonious");
    app.setDesktopFileName("harmonious");
    harmonious::ui::SettingsStore::migrateLegacyDataIfNeeded();
    {
        const QString appDir = QCoreApplication::applicationDirPath();
        const QStringList iconCandidates = {
            appDir + "/../share/icons/hicolor/scalable/apps/harmonious.svg",
            appDir + "/../share/icons/hicolor/256x256/apps/harmonious.png",
            appDir + "/../packaging/harmonious.svg"
        };
        for (const QString& p : iconCandidates) {
            if (QFileInfo::exists(p)) {
                app.setWindowIcon(QIcon(p));
                break;
            }
        }
    }
    harmonious::ui::loadBundledFonts();
    app.setFont(harmonious::ui::makeUiFont(13, QFont::Normal));
    app.setStyleSheet(harmonious::ui::buildDarkStylesheet());

    QCommandLineParser parser;
    parser.setApplicationDescription("Harmonious — 100% Offline 64-bit Reference Desktop Music Suite");
    parser.addHelpOption();
    parser.addVersionOption();

    QCommandLineOption listDevOpt("list-devices", "Enumerate available PipeWire, ALSA, and Null audio devices and exit.");
    QCommandLineOption installDesktopOpt("install-desktop", "Install desktop entry and icon into ~/.local/share/.");
    QCommandLineOption smokeOpt("smoke-test", "Construct UI, render all pages offscreen, and exit.");
    QCommandLineOption shotOpt("screenshot-dir", "Optional directory to save rendered UI screenshots during --smoke-test.", "dir");
    parser.addOption(listDevOpt);
    parser.addOption(installDesktopOpt);
    parser.addOption(smokeOpt);
    parser.addOption(shotOpt);
    parser.addPositionalArgument("files", "Optional local audio or CUE files to open and play.", "[files...]");
    parser.process(app);

    harmonious::ui::MainWindow win;
    if (parser.isSet(smokeOpt)) {
        const bool ok = win.runSmokeTest(parser.value(shotOpt));
        std::cout << (ok ? "SMOKE TEST PASS\n" : "SMOKE TEST FAIL\n");
        return ok ? 0 : 1;
    }

    win.show();
    const QStringList files = parser.positionalArguments();
    if (!files.isEmpty()) {
        win.openAndPlayFiles(files);
    }
    return app.exec();
}
