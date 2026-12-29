#pragma once

#include <QColor>
#include <QIcon>
#include <QPainter>
#include <QRectF>

namespace harmonious::ui {

enum class IconId {
    Library,
    Playlist,
    Heart,
    HeartFilled,
    HiRes,
    Sliders,
    Settings,
    Play,
    Pause,
    Prev,
    Next,
    Shuffle,
    Repeat,
    RepeatOne,
    Volume,
    VolumeLow,
    VolumeMute,
    SidebarRight,
    Moon,
    Clock,
    Sun,
    Search,
    FolderPlus,
    Bookmark,
    Tag,
    ChevronUp,
    ChevronDown,
    Close,
    Expand,
    Collapse,
    Plus,
    Minus,
    Scope,
    Lyrics,
    Queue,
    LoopAb,
    Check,
    Trash,
    Reset,
    AudioDisc,
    Folder,
    Import,
    Export,
    Save,
    SignalDot,
    WindowMin,
    WindowMax,
    WindowRestore,
    Undo,
    Redo,
    Globe,
    Download,
    Calibration,
    NowPlaying,
    UsbDac,
    ImageIcon,
    Remix
};

void paintIcon(QPainter& p,
               IconId id,
               const QRectF& bounds,
               const QColor& color,
               double strokeWidth = 1.5);

QIcon makeVectorIcon(IconId id, const QColor& color, int size = 16);

} // namespace harmonious::ui
