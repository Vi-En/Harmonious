#include "Theme.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHash>

#include <cmath>

namespace harmonious::ui {

namespace {

ThemeMode g_mode = ThemeMode::ObsidianStudio;
QString g_uiFamily = QStringLiteral("Adwaita Sans");
QString g_monoFamily = QStringLiteral("Adwaita Mono");
bool g_fontsLoaded = false;

const ThemePalette kDarkPalette = {
    QColor{"#0D0E11"},           // bgRoot
    QColor{"#121418"},           // bgSidebar
    QColor{"#1A1D24"},           // bgElevated
    QColor{"#15181E"},           // bgSurface
    QColor{"#22262F"},           // bgHover
    QColor{"#0A0B0E"},           // bgInput
    QColor(255, 255, 255, 19),   // hairline (~0.075)
    QColor(255, 255, 255, 36),   // hairlineStrong (~0.14)
    QColor{"#EEF0F4"},           // textPrimary
    QColor{"#8E96A4"},           // textSecondary
    QColor{"#596170"},           // textMuted
    QColor{"#E8501A"},           // accent (matte Braun vermilion)
    QColor{"#F2622E"},           // accentHover
    QColor{"#1FA97C"},           // accentBitPerfect (LED only)
    QColor{"#D9383A"},           // accentClip (0 dBFS clip only)
    QColor{"#090A0D"}            // oledBg
};

const ThemePalette kLightPalette = {
    QColor{"#F5F5F1"},           // bgRoot (warm matte ceramic)
    QColor{"#EAEAE4"},           // bgSidebar (anodized warm stone)
    QColor{"#FFFFFF"},           // bgElevated (crisp lifted capsule & deck)
    QColor{"#EFEFEA"},           // bgSurface (subtle module backing)
    QColor{"#E1E1DB"},           // bgHover
    QColor{"#E6E6E0"},           // bgInput
    QColor(20, 22, 26, 23),      // hairline (~0.09)
    QColor(20, 22, 26, 41),      // hairlineStrong (~0.16)
    QColor{"#16181C"},           // textPrimary
    QColor{"#5E646F"},           // textSecondary
    QColor{"#8C929D"},           // textMuted
    QColor{"#D4450E"},           // accent (warm matte Braun orange)
    QColor{"#E3561F"},           // accentHover
    QColor{"#138B63"},           // accentBitPerfect
    QColor{"#C92A2A"},           // accentClip
    QColor{"#111317"}            // oledBg (matte dark instrument recess)
};

void tryLoadFontFile(const QString& path, QString& outFamily, const QString& fallbackPrefix) {
    if (!QFileInfo::exists(path)) return;
    const int id = QFontDatabase::addApplicationFont(path);
    if (id < 0) return;
    const QStringList fams = QFontDatabase::applicationFontFamilies(id);
    if (!fams.isEmpty()) {
        outFamily = fams.first();
    } else if (!fallbackPrefix.isEmpty()) {
        outFamily = fallbackPrefix;
    }
}

QString rgbaCss(const QColor& c) {
    return QStringLiteral("rgba(%1,%2,%3,%4)")
        .arg(c.red()).arg(c.green()).arg(c.blue())
        .arg(c.alphaF(), 0, 'f', 3);
}

} // namespace

ThemeMode currentTheme() { return g_mode; }

void setCurrentTheme(ThemeMode mode) { g_mode = mode; }

const ThemePalette& themePalette() {
    return (g_mode == ThemeMode::BraunCeramic) ? kLightPalette : kDarkPalette;
}

void loadBundledFonts() {
    if (g_fontsLoaded) return;
    g_fontsLoaded = true;

    const QString appDir = QCoreApplication::applicationDirPath();
    const QStringList dirs = {
        QDir(appDir + "/../share/fonts/harmonious").absolutePath(),
        QStringLiteral("/usr/share/fonts/Adwaita")
    };

    bool sansOk = false;
    bool monoOk = false;
    for (const QString& d : dirs) {
        if (!sansOk) {
            const QString p = d + "/AdwaitaSans-Regular.ttf";
            if (QFileInfo::exists(p)) {
                tryLoadFontFile(p, g_uiFamily, QStringLiteral("Adwaita Sans"));
                sansOk = true;
            }
        }
        if (!monoOk) {
            const QString pReg = d + "/AdwaitaMono-Regular.ttf";
            const QString pBold = d + "/AdwaitaMono-Bold.ttf";
            if (QFileInfo::exists(pReg)) {
                tryLoadFontFile(pReg, g_monoFamily, QStringLiteral("Adwaita Mono"));
                QString dummy;
                tryLoadFontFile(pBold, dummy, QStringLiteral("Adwaita Mono"));
                monoOk = true;
            }
        }
    }

    const QStringList avail = QFontDatabase::families();
    if (!sansOk && !avail.contains(g_uiFamily)) {
        for (const char* cand : {"Inter", "Cantarell", "Noto Sans", "Liberation Sans", "DejaVu Sans"}) {
            if (avail.contains(QLatin1String(cand))) {
                g_uiFamily = QLatin1String(cand);
                break;
            }
        }
    }
    if (!monoOk && !avail.contains(g_monoFamily)) {
        for (const char* cand : {"JetBrains Mono", "Hack", "Liberation Mono", "DejaVu Sans Mono"}) {
            if (avail.contains(QLatin1String(cand))) {
                g_monoFamily = QLatin1String(cand);
                break;
            }
        }
    }
}

QString uiFontFamily() { return g_uiFamily; }
QString monoFontFamily() { return g_monoFamily; }

QFont makeUiFont(int pixelSize, QFont::Weight weight) {
    static QHash<uint64_t, QFont> cache;
    const uint64_t key = (static_cast<uint64_t>(pixelSize) << 16) | static_cast<uint64_t>(weight);
    auto it = cache.find(key);
    if (it != cache.end() && it.value().family() == g_uiFamily) return it.value();
    QFont f(g_uiFamily);
    f.setPixelSize(pixelSize);
    f.setWeight(weight);
    f.setHintingPreference(QFont::PreferDefaultHinting);
    cache.insert(key, f);
    return f;
}

QFont makeMonoFont(int pixelSize, bool bold) {
    static QHash<uint64_t, QFont> cache;
    const uint64_t key = (static_cast<uint64_t>(pixelSize) << 1) | (bold ? 1u : 0u);
    auto it = cache.find(key);
    if (it != cache.end() && it.value().family() == g_monoFamily) return it.value();
    QFont f(g_monoFamily);
    f.setStyleHint(QFont::Monospace);
    f.setPixelSize(pixelSize);
    f.setWeight(bold ? QFont::DemiBold : QFont::Normal);
    f.setFeature(QFont::Tag("tnum"), 1);
    cache.insert(key, f);
    return f;
}

QString buildStylesheet(ThemeMode mode) {
    setCurrentTheme(mode);
    const auto& p = themePalette();
    const QString hair = rgbaCss(p.hairline);
    const QString hairStrong = rgbaCss(p.hairlineStrong);
    const QString selBg = (mode == ThemeMode::BraunCeramic)
        ? QStringLiteral("rgba(20,22,26,0.075)")
        : QStringLiteral("rgba(255,255,255,0.075)");
    const QString scrollHandle = (mode == ThemeMode::BraunCeramic)
        ? QStringLiteral("rgba(20,22,26,0.20)")
        : QStringLiteral("rgba(255,255,255,0.16)");
    const QString scrollHover = (mode == ThemeMode::BraunCeramic)
        ? QStringLiteral("rgba(20,22,26,0.34)")
        : QStringLiteral("rgba(255,255,255,0.28)");

    return QStringLiteral(R"(
        QWidget {
            background-color: transparent;
            color: %7;
            font-family: "%14", "Inter", "Cantarell", "Noto Sans", sans-serif;
            font-size: 13px;
        }
        QMainWindow, QDialog { background-color: %1; }
        QFrame#sidebarPane, QFrame#inspectorPane {
            background-color: %2;
            border: none;
        }
        QFrame#canvasPane, QWidget#canvasPane {
            background-color: %1;
            border: none;
        }
        QFrame#transportPane {
            background-color: %3;
            border: none;
        }
        QFrame#hairline {
            background-color: %10;
            border: none;
        }
        QFrame#rackModule {
            background-color: %4;
            border: 1px solid %10;
            border-radius: 10px;
        }
        QFrame#bandInspector {
            background-color: %4;
            border: 1px solid %10;
            border-radius: 8px;
        }
        QLabel { background-color: transparent; }
        QLabel#muted { color: %8; }
        QLabel#subtle { color: %9; font-size: 11.5px; }
        QLabel#mono {
            font-family: "%15", "DejaVu Sans Mono", monospace;
            font-size: 11px;
        }
        QLabel#viewTitle {
            font-size: 16px;
            font-weight: 600;
            color: %7;
            letter-spacing: -0.25px;
        }
        QLabel#npTitle {
            font-size: 28px;
            font-weight: 700;
            color: %7;
            letter-spacing: -0.4px;
        }
        QLabel#npArtist {
            font-size: 17px;
            font-weight: 500;
            color: %8;
        }
        QLabel#npAlbum {
            font-size: 13px;
            color: %9;
        }
        QLabel#sectionLabel {
            font-size: 10px;
            font-weight: 600;
            color: %9;
            letter-spacing: 1.0px;
        }
        QLabel#moduleTitle {
            font-size: 10.5px;
            font-weight: 600;
            color: %8;
            letter-spacing: 0.9px;
        }
        QPushButton {
            background-color: %3;
            color: %7;
            border: 1px solid %10;
            border-radius: 7px;
            padding: 5px 12px;
            font-size: 12px;
            font-weight: 500;
        }
        QPushButton:hover {
            background-color: %5;
            border-color: %11;
        }
        QPushButton:pressed {
            background-color: %6;
        }
        QPushButton:checked {
            background-color: %5;
            border-color: %11;
            color: %7;
            font-weight: 600;
        }
        QPushButton:focus {
            border-color: %12;
        }
        QPushButton:disabled {
            color: %9;
            border-color: %10;
        }
        QPushButton#stripBtn {
            padding: 0px;
            font-size: 11px;
            font-weight: 700;
            border-radius: 6px;
        }
        QPushButton#stripBtn:checked {
            background-color: %12;
            border-color: %12;
            color: #FFFFFF;
        }
        QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox, QPlainTextEdit {
            background-color: %6;
            color: %7;
            border: 1px solid %10;
            border-radius: 7px;
            padding: 5px 10px;
            font-size: 12.5px;
        }
        QLineEdit:hover, QComboBox:hover {
            border-color: %11;
        }
        QLineEdit:focus, QComboBox:focus, QPlainTextEdit:focus {
            border-color: %12;
        }
        QComboBox::drop-down {
            border: none;
            width: 22px;
        }
        QComboBox QAbstractItemView {
            background-color: %3;
            color: %7;
            border: 1px solid %11;
            border-radius: 6px;
            padding: 4px;
            selection-background-color: %13;
            selection-color: %7;
            outline: none;
        }
        QTableWidget, QListWidget, QTreeView {
            background-color: transparent;
            alternate-background-color: transparent;
            border: none;
            gridline-color: transparent;
            selection-background-color: %13;
            selection-color: %7;
            outline: none;
        }
        QTableWidget:focus, QTableView:focus, QListWidget:focus, QTreeView:focus {
            border: 1px solid %12;
            border-radius: 6px;
        }
        QTableWidget::item {
            padding: 0px 8px;
            border-bottom: 1px solid %10;
        }
        QTableWidget::item:selected, QListWidget::item:selected, QTreeView::item:selected {
            background-color: %13;
            color: %7;
        }
        QTableWidget::item:hover, QListWidget::item:hover, QTreeView::item:hover {
            background-color: %13;
        }
        QListWidget::item {
            padding: 6px 8px;
            border-radius: 6px;
        }
        QTreeView::item {
            padding: 4px 6px;
            border-radius: 5px;
        }
        QHeaderView::section {
            background-color: %1;
            color: %9;
            border: none;
            border-bottom: 1px solid %10;
            padding: 8px 8px;
            font-weight: 600;
            font-size: 10.5px;
            letter-spacing: 0.7px;
        }
        QSlider::groove:horizontal {
            height: 3px;
            background: %11;
            border-radius: 1.5px;
        }
        QSlider::sub-page:horizontal {
            background: %7;
            border-radius: 1.5px;
        }
        QSlider::handle:horizontal {
            background: %7;
            border: none;
            width: 11px;
            height: 11px;
            margin: -4px 0;
            border-radius: 5.5px;
        }
        QSlider::groove:vertical {
            width: 3px;
            background: %11;
            border-radius: 1.5px;
        }
        QSlider::add-page:vertical {
            background: %7;
            border-radius: 1.5px;
        }
        QSlider::handle:vertical {
            background: %7;
            border: none;
            width: 16px;
            height: 8px;
            margin: 0 -6.5px;
            border-radius: 2px;
        }
        QScrollArea {
            background-color: transparent;
            border: none;
        }
        QScrollBar:vertical {
            background: transparent;
            width: 6px;
            margin: 2px 1px;
        }
        QScrollBar::handle:vertical {
            background: %16;
            border-radius: 3px;
            min-height: 28px;
        }
        QScrollBar::handle:vertical:hover { background: %17; }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical,
        QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical {
            background: none;
            height: 0px;
        }
        QScrollBar:horizontal {
            background: transparent;
            height: 5px;
            margin: 1px 2px;
        }
        QScrollBar::handle:horizontal {
            background: %16;
            border-radius: 2.5px;
            min-width: 28px;
        }
        QScrollBar::handle:horizontal:hover { background: %17; }
        QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal,
        QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal {
            background: none;
            width: 0px;
        }
        QMenu {
            background-color: %3;
            color: %7;
            border: 1px solid %11;
            border-radius: 8px;
            padding: 5px;
        }
        QMenu::item {
            padding: 6px 14px;
            border-radius: 5px;
            font-size: 12.5px;
        }
        QMenu::item:selected {
            background-color: %13;
            color: %7;
        }
        QMenu::separator {
            height: 1px;
            background: %10;
            margin: 4px 8px;
        }
        QToolTip {
            background-color: %3;
            color: %7;
            border: 1px solid %11;
            border-radius: 5px;
            padding: 4px 8px;
            font-size: 11.5px;
        }
        QStatusBar {
            background-color: %3;
            color: %8;
            border-top: 1px solid %10;
            font-size: 11px;
            padding: 2px 12px;
        }
    )")
        .arg(p.bgRoot.name())         // %1
        .arg(p.bgSidebar.name())      // %2
        .arg(p.bgElevated.name())     // %3
        .arg(p.bgSurface.name())      // %4
        .arg(p.bgHover.name())        // %5
        .arg(p.bgInput.name())        // %6
        .arg(p.textPrimary.name())    // %7
        .arg(p.textSecondary.name())  // %8
        .arg(p.textMuted.name())      // %9
        .arg(hair)                    // %10
        .arg(hairStrong)              // %11
        .arg(p.accent.name())         // %12
        .arg(selBg)                   // %13
        .arg(g_uiFamily)              // %14
        .arg(g_monoFamily)            // %15
        .arg(scrollHandle)            // %16
        .arg(scrollHover);            // %17
}

QString buildDarkStylesheet() {
    return buildStylesheet(ThemeMode::ObsidianStudio);
}

QString formatTimeSec(double sec) {
    if (!std::isfinite(sec) || sec < 0.0) sec = 0.0;
    const int total = static_cast<int>(sec);
    const int h = total / 3600;
    const int m = (total % 3600) / 60;
    const int s = total % 60;
    if (h > 0) {
        return QStringLiteral("%1:%2:%3")
            .arg(h)
            .arg(m, 2, 10, QLatin1Char('0'))
            .arg(s, 2, 10, QLatin1Char('0'));
    }
    return QStringLiteral("%1:%2").arg(m, 2, 10, QLatin1Char('0')).arg(s, 2, 10, QLatin1Char('0'));
}

} // namespace harmonious::ui
