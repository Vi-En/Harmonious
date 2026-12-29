#pragma once

#include <QColor>
#include <QFont>
#include <QString>

namespace harmonious::ui {

enum class ThemeMode {
    ObsidianStudio = 0, // Deep graphite dark + restrained matte Braun vermilion
    BraunCeramic = 1    // Warm ceramic stone light + restrained matte Braun orange
};

struct ThemePalette {
    QColor bgRoot;           // Main canvas
    QColor bgSidebar;        // Recessed left rail / right inspector
    QColor bgElevated;       // Transport bar, active neutral pills, controls
    QColor bgSurface;        // Quiet tonal studio module backing
    QColor bgHover;          // Hover surface
    QColor bgInput;          // Recessed input well
    QColor hairline;         // Whisper-quiet 1px divider
    QColor hairlineStrong;   // Emphasized divider / focus border
    QColor textPrimary;
    QColor textSecondary;
    QColor textMuted;
    QColor accent;           // Matte Braun vermilion (focal controls/active curves only)
    QColor accentHover;
    QColor accentBitPerfect; // Quiet emerald LED (Bit-Perfect only)
    QColor accentClip;       // Crimson LED (0 dBFS clipping only)
    QColor oledBg;           // Recessed dark studio instrument glass
};

ThemeMode currentTheme();
void setCurrentTheme(ThemeMode mode);
const ThemePalette& themePalette();

void loadBundledFonts();
QString uiFontFamily();
QString monoFontFamily();
QFont makeUiFont(int pixelSize, QFont::Weight weight = QFont::Normal);
QFont makeMonoFont(int pixelSize, bool bold = false);

QString buildStylesheet(ThemeMode mode);
QString buildDarkStylesheet();
QString formatTimeSec(double sec);

} // namespace harmonious::ui
