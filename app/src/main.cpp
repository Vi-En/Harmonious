#include "MainWindow.h"
#include "SettingsStore.h"
#include "Theme.h"

#include "harmonious/engine/PlaybackEngine.h"

#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QFileInfo>
#include <QIcon>
#include <iostream>

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    app.setApplicationName("Harmonious");
    app.setApplicationVersion("3.0.0");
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
    QCommandLineOption smokeOpt("smoke-test", "Construct UI, render all pages offscreen, and exit.");
    QCommandLineOption shotOpt("screenshot-dir", "Optional directory to save rendered UI screenshots during --smoke-test.", "dir");
    parser.addOption(listDevOpt);
    parser.addOption(smokeOpt);
    parser.addOption(shotOpt);
    parser.addPositionalArgument("files", "Optional local audio or CUE files to open and play.", "[files...]");
    parser.process(app);

    if (parser.isSet(listDevOpt)) {
        const auto devices = harmonious::PlaybackEngine::enumerateAllDevices();
        for (const auto& d : devices) {
            std::cout << "[" << d.backend << "] " << d.id << " — " << d.name;
            if (d.isExclusiveHardware) std::cout << " (Exclusive HW)";
            std::cout << "\n";
        }
        return 0;
    }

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
