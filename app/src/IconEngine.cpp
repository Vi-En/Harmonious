#include "IconEngine.h"

#include <QIconEngine>
#include <QPainterPath>
#include <QPixmap>

#include <algorithm>
#include <cmath>

namespace harmonious::ui {

void paintIcon(QPainter& p,
               IconId id,
               const QRectF& bounds,
               const QColor& color,
               double strokeWidth) {
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);

    // Draw on a normalized 20x20 optical grid centered inside bounds.
    const double s = std::min(bounds.width(), bounds.height());
    const double ox = bounds.center().x() - s * 0.5;
    const double oy = bounds.center().y() - s * 0.5;
    p.translate(ox, oy);
    const double scale = s / 20.0;
    p.scale(scale, scale);

    const double sw = std::clamp(strokeWidth / std::max(0.25, scale), 1.0, 2.8);
    QPen pen(color, sw, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);

    switch (id) {
    case IconId::Library: {
        // Minimal 3-spine album shelf
        p.drawLine(QPointF(4.0, 4.5), QPointF(4.0, 15.5));
        p.drawLine(QPointF(8.0, 4.5), QPointF(8.0, 15.5));
        p.drawLine(QPointF(12.0, 4.5), QPointF(16.0, 15.5));
        break;
    }
    case IconId::Playlist: {
        p.drawLine(QPointF(3.5, 5.5), QPointF(12.5, 5.5));
        p.drawLine(QPointF(3.5, 10.0), QPointF(12.5, 10.0));
        p.drawLine(QPointF(3.5, 14.5), QPointF(9.0, 14.5));
        p.drawLine(QPointF(14.5, 11.5), QPointF(14.5, 16.5));
        p.drawLine(QPointF(12.0, 14.0), QPointF(17.0, 14.0));
        break;
    }
    case IconId::Heart:
    case IconId::HeartFilled: {
        QPainterPath path;
        path.moveTo(10.0, 16.4);
        path.cubicTo(4.0, 12.2, 2.7, 9.2, 3.0, 6.9);
        path.cubicTo(3.3, 4.6, 5.3, 3.4, 7.2, 3.8);
        path.cubicTo(8.5, 4.1, 9.5, 5.0, 10.0, 6.0);
        path.cubicTo(10.5, 5.0, 11.5, 4.1, 12.8, 3.8);
        path.cubicTo(14.7, 3.4, 16.7, 4.6, 17.0, 6.9);
        path.cubicTo(17.3, 9.2, 16.0, 12.2, 10.0, 16.4);
        if (id == IconId::HeartFilled) {
            p.setPen(Qt::NoPen);
            p.setBrush(color);
        }
        p.drawPath(path);
        break;
    }
    case IconId::HiRes: {
        // Waveform diamond / master disc precision mark
        QPainterPath d;
        d.moveTo(10.0, 3.0);
        d.lineTo(17.0, 10.0);
        d.lineTo(10.0, 17.0);
        d.lineTo(3.0, 10.0);
        d.closeSubpath();
        p.drawPath(d);
        p.drawLine(QPointF(6.5, 10.0), QPointF(8.2, 10.0));
        p.drawLine(QPointF(8.2, 10.0), QPointF(9.4, 7.0));
        p.drawLine(QPointF(9.4, 7.0), QPointF(10.8, 13.0));
        p.drawLine(QPointF(10.8, 13.0), QPointF(12.0, 10.0));
        p.drawLine(QPointF(12.0, 10.0), QPointF(13.5, 10.0));
        break;
    }
    case IconId::Sliders: {
        // 3 studio console faders
        p.drawLine(QPointF(5.0, 3.5), QPointF(5.0, 16.5));
        p.drawLine(QPointF(10.0, 3.5), QPointF(10.0, 16.5));
        p.drawLine(QPointF(15.0, 3.5), QPointF(15.0, 16.5));
        p.setBrush(color);
        p.drawRoundedRect(QRectF(3.3, 6.2, 3.4, 2.2), 1.0, 1.0);
        p.drawRoundedRect(QRectF(8.3, 11.4, 3.4, 2.2), 1.0, 1.0);
        p.drawRoundedRect(QRectF(13.3, 7.8, 3.4, 2.2), 1.0, 1.0);
        break;
    }
    case IconId::Settings: {
        // Precision machined hex nut / aperture dial
        QPainterPath hex;
        for (int i = 0; i < 6; ++i) {
            const double ang = (60.0 * i - 30.0) * 3.14159265358979323846 / 180.0;
            const QPointF pt(10.0 + std::cos(ang) * 6.8, 10.0 + std::sin(ang) * 6.8);
            if (i == 0) hex.moveTo(pt);
            else hex.lineTo(pt);
        }
        hex.closeSubpath();
        p.drawPath(hex);
        p.drawEllipse(QPointF(10.0, 10.0), 2.5, 2.5);
        break;
    }
    case IconId::Play: {
        // Optically balanced filled triangle
        QPainterPath tri;
        tri.moveTo(6.6, 4.4);
        tri.lineTo(15.8, 10.0);
        tri.lineTo(6.6, 15.6);
        tri.closeSubpath();
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawPath(tri);
        break;
    }
    case IconId::Pause: {
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawRoundedRect(QRectF(5.7, 4.5, 3.0, 11.0), 1.1, 1.1);
        p.drawRoundedRect(QRectF(11.3, 4.5, 3.0, 11.0), 1.1, 1.1);
        break;
    }
    case IconId::Prev: {
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawRoundedRect(QRectF(4.2, 4.8, 2.0, 10.4), 0.8, 0.8);
        QPainterPath tri;
        tri.moveTo(15.6, 5.0);
        tri.lineTo(7.3, 10.0);
        tri.lineTo(15.6, 15.0);
        tri.closeSubpath();
        p.drawPath(tri);
        break;
    }
    case IconId::Next: {
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawRoundedRect(QRectF(13.8, 4.8, 2.0, 10.4), 0.8, 0.8);
        QPainterPath tri;
        tri.moveTo(4.4, 5.0);
        tri.lineTo(12.7, 10.0);
        tri.lineTo(4.4, 15.0);
        tri.closeSubpath();
        p.drawPath(tri);
        break;
    }
    case IconId::Shuffle: {
        QPainterPath p1;
        p1.moveTo(3.5, 6.2);
        p1.lineTo(7.2, 6.2);
        p1.lineTo(12.8, 13.8);
        p1.lineTo(16.2, 13.8);
        p.drawPath(p1);
        QPainterPath p2;
        p2.moveTo(3.5, 13.8);
        p2.lineTo(7.2, 13.8);
        p2.lineTo(12.8, 6.2);
        p2.lineTo(16.2, 6.2);
        p.drawPath(p2);
        // Arrowheads
        p.drawLine(QPointF(14.3, 4.4), QPointF(16.4, 6.2));
        p.drawLine(QPointF(14.3, 8.0), QPointF(16.4, 6.2));
        p.drawLine(QPointF(14.3, 12.0), QPointF(16.4, 13.8));
        p.drawLine(QPointF(14.3, 15.6), QPointF(16.4, 13.8));
        break;
    }
    case IconId::Repeat:
    case IconId::RepeatOne: {
        QPainterPath top;
        top.moveTo(15.2, 6.2);
        top.lineTo(6.2, 6.2);
        top.quadTo(3.8, 6.2, 3.8, 8.6);
        top.lineTo(3.8, 10.2);
        p.drawPath(top);
        p.drawLine(QPointF(13.5, 4.3), QPointF(15.6, 6.2));
        p.drawLine(QPointF(13.5, 8.1), QPointF(15.6, 6.2));

        QPainterPath bot;
        bot.moveTo(4.8, 13.8);
        bot.lineTo(13.8, 13.8);
        bot.quadTo(16.2, 13.8, 16.2, 11.4);
        bot.lineTo(16.2, 9.8);
        p.drawPath(bot);
        p.drawLine(QPointF(6.5, 11.9), QPointF(4.4, 13.8));
        p.drawLine(QPointF(6.5, 15.7), QPointF(4.4, 13.8));

        if (id == IconId::RepeatOne) {
            p.drawLine(QPointF(10.0, 8.2), QPointF(10.0, 11.8));
            p.drawLine(QPointF(8.9, 9.0), QPointF(10.0, 8.2));
        }
        break;
    }
    case IconId::Volume:
    case IconId::VolumeLow:
    case IconId::VolumeMute: {
        QPainterPath spk;
        spk.moveTo(3.6, 8.0);
        spk.lineTo(6.7, 8.0);
        spk.lineTo(10.4, 4.8);
        spk.lineTo(10.4, 15.2);
        spk.lineTo(6.7, 12.0);
        spk.lineTo(3.6, 12.0);
        spk.closeSubpath();
        p.drawPath(spk);
        if (id == IconId::VolumeMute) {
            p.drawLine(QPointF(13.3, 8.0), QPointF(16.9, 12.0));
            p.drawLine(QPointF(16.9, 8.0), QPointF(13.3, 12.0));
        } else {
            p.drawArc(QRectF(9.4, 6.9, 4.6, 6.2), -55 * 16, 110 * 16);
            if (id == IconId::Volume) {
                p.drawArc(QRectF(8.8, 4.6, 8.0, 10.8), -55 * 16, 110 * 16);
            }
        }
        break;
    }
    case IconId::SidebarRight: {
        p.drawRoundedRect(QRectF(3.0, 4.0, 14.0, 12.0), 2.2, 2.2);
        p.drawLine(QPointF(12.2, 4.3), QPointF(12.2, 15.7));
        break;
    }
    case IconId::Moon: {
        QPainterPath moon;
        moon.moveTo(12.8, 3.6);
        moon.arcTo(QRectF(3.4, 3.6, 13.0, 13.0), 74, 240);
        moon.quadTo(9.0, 11.2, 12.8, 3.6);
        p.drawPath(moon);
        break;
    }
    case IconId::Clock: {
        p.drawEllipse(QPointF(10.0, 10.0), 6.5, 6.5);
        p.drawLine(QPointF(10.0, 6.2), QPointF(10.0, 10.2));
        p.drawLine(QPointF(10.0, 10.2), QPointF(13.0, 12.0));
        break;
    }
    case IconId::Sun: {
        p.drawEllipse(QPointF(10.0, 10.0), 3.4, 3.4);
        for (int i = 0; i < 8; ++i) {
            const double ang = i * 45.0 * 3.14159265358979323846 / 180.0;
            p.drawLine(QPointF(10.0 + std::cos(ang) * 5.6, 10.0 + std::sin(ang) * 5.6),
                       QPointF(10.0 + std::cos(ang) * 7.2, 10.0 + std::sin(ang) * 7.2));
        }
        break;
    }
    case IconId::Search: {
        p.drawEllipse(QPointF(9.0, 9.0), 4.8, 4.8);
        p.drawLine(QPointF(12.6, 12.6), QPointF(16.4, 16.4));
        break;
    }
    case IconId::FolderPlus:
    case IconId::Folder: {
        QPainterPath f;
        f.moveTo(3.0, 6.2);
        f.lineTo(3.0, 15.0);
        f.quadTo(3.0, 16.0, 4.0, 16.0);
        f.lineTo(16.0, 16.0);
        f.quadTo(17.0, 16.0, 17.0, 15.0);
        f.lineTo(17.0, 7.6);
        f.quadTo(17.0, 6.6, 16.0, 6.6);
        f.lineTo(9.9, 6.6);
        f.lineTo(8.2, 4.6);
        f.lineTo(4.0, 4.6);
        f.quadTo(3.0, 4.6, 3.0, 5.6);
        f.closeSubpath();
        p.drawPath(f);
        if (id == IconId::FolderPlus) {
            p.drawLine(QPointF(10.0, 9.4), QPointF(10.0, 13.6));
            p.drawLine(QPointF(7.9, 11.5), QPointF(12.1, 11.5));
        }
        break;
    }
    case IconId::Bookmark: {
        QPainterPath bm;
        bm.moveTo(5.6, 3.6);
        bm.lineTo(14.4, 3.6);
        bm.lineTo(14.4, 16.4);
        bm.lineTo(10.0, 13.0);
        bm.lineTo(5.6, 16.4);
        bm.closeSubpath();
        p.drawPath(bm);
        break;
    }
    case IconId::Tag: {
        QPainterPath t;
        t.moveTo(3.5, 10.6);
        t.lineTo(9.8, 4.3);
        t.lineTo(15.6, 4.3);
        t.lineTo(15.6, 10.1);
        t.lineTo(9.3, 16.4);
        t.closeSubpath();
        p.drawPath(t);
        p.setBrush(color);
        p.setPen(Qt::NoPen);
        p.drawEllipse(QPointF(12.7, 7.2), 1.1, 1.1);
        break;
    }
    case IconId::ChevronUp: {
        p.drawLine(QPointF(5.5, 12.2), QPointF(10.0, 7.8));
        p.drawLine(QPointF(10.0, 7.8), QPointF(14.5, 12.2));
        break;
    }
    case IconId::ChevronDown: {
        p.drawLine(QPointF(5.5, 7.8), QPointF(10.0, 12.2));
        p.drawLine(QPointF(10.0, 12.2), QPointF(14.5, 7.8));
        break;
    }
    case IconId::Close: {
        p.drawLine(QPointF(5.5, 5.5), QPointF(14.5, 14.5));
        p.drawLine(QPointF(14.5, 5.5), QPointF(5.5, 14.5));
        break;
    }
    case IconId::Expand: {
        p.drawLine(QPointF(11.6, 4.0), QPointF(16.0, 4.0));
        p.drawLine(QPointF(16.0, 4.0), QPointF(16.0, 8.4));
        p.drawLine(QPointF(16.0, 4.0), QPointF(11.2, 8.8));
        p.drawLine(QPointF(8.4, 16.0), QPointF(4.0, 16.0));
        p.drawLine(QPointF(4.0, 16.0), QPointF(4.0, 11.6));
        p.drawLine(QPointF(4.0, 16.0), QPointF(8.8, 11.2));
        break;
    }
    case IconId::Collapse: {
        p.drawLine(QPointF(11.4, 8.6), QPointF(16.0, 4.0));
        p.drawLine(QPointF(11.4, 4.6), QPointF(11.4, 8.6));
        p.drawLine(QPointF(15.4, 8.6), QPointF(11.4, 8.6));
        p.drawLine(QPointF(8.6, 11.4), QPointF(4.0, 16.0));
        p.drawLine(QPointF(8.6, 15.4), QPointF(8.6, 11.4));
        p.drawLine(QPointF(4.6, 11.4), QPointF(8.6, 11.4));
        break;
    }
    case IconId::Plus: {
        p.drawLine(QPointF(10.0, 4.5), QPointF(10.0, 15.5));
        p.drawLine(QPointF(4.5, 10.0), QPointF(15.5, 10.0));
        break;
    }
    case IconId::Minus: {
        p.drawLine(QPointF(4.5, 10.0), QPointF(15.5, 10.0));
        break;
    }
    case IconId::Scope: {
        p.drawLine(QPointF(3.0, 10.5), QPointF(6.2, 10.5));
        p.drawLine(QPointF(6.2, 10.5), QPointF(8.4, 4.8));
        p.drawLine(QPointF(8.4, 4.8), QPointF(11.6, 15.2));
        p.drawLine(QPointF(11.6, 15.2), QPointF(13.8, 10.5));
        p.drawLine(QPointF(13.8, 10.5), QPointF(17.0, 10.5));
        break;
    }
    case IconId::Lyrics: {
        p.drawLine(QPointF(4.0, 5.5), QPointF(16.0, 5.5));
        p.drawLine(QPointF(4.0, 10.0), QPointF(12.5, 10.0));
        p.drawLine(QPointF(4.0, 14.5), QPointF(14.5, 14.5));
        break;
    }
    case IconId::Queue: {
        p.drawLine(QPointF(4.0, 5.5), QPointF(16.0, 5.5));
        p.drawLine(QPointF(4.0, 10.0), QPointF(16.0, 10.0));
        p.drawLine(QPointF(4.0, 14.5), QPointF(11.5, 14.5));
        break;
    }
    case IconId::LoopAb: {
        p.drawRoundedRect(QRectF(3.5, 5.5, 13.0, 9.0), 2.5, 2.5);
        p.drawLine(QPointF(8.5, 5.5), QPointF(8.5, 14.5));
        p.drawLine(QPointF(11.5, 5.5), QPointF(11.5, 14.5));
        break;
    }
    case IconId::Check: {
        p.drawLine(QPointF(4.5, 10.2), QPointF(8.3, 14.0));
        p.drawLine(QPointF(8.3, 14.0), QPointF(15.6, 6.2));
        break;
    }
    case IconId::Trash: {
        p.drawLine(QPointF(4.2, 6.0), QPointF(15.8, 6.0));
        p.drawLine(QPointF(7.8, 6.0), QPointF(7.8, 4.2));
        p.drawLine(QPointF(7.8, 4.2), QPointF(12.2, 4.2));
        p.drawLine(QPointF(12.2, 4.2), QPointF(12.2, 6.0));
        QPainterPath bin;
        bin.moveTo(5.8, 6.0);
        bin.lineTo(6.6, 15.6);
        bin.quadTo(6.7, 16.4, 7.6, 16.4);
        bin.lineTo(12.4, 16.4);
        bin.quadTo(13.3, 16.4, 13.4, 15.6);
        bin.lineTo(14.2, 6.0);
        p.drawPath(bin);
        break;
    }
    case IconId::Reset: {
        p.drawArc(QRectF(4.0, 4.0, 12.0, 12.0), 40 * 16, 280 * 16);
        p.drawLine(QPointF(14.0, 3.6), QPointF(15.4, 7.0));
        p.drawLine(QPointF(11.8, 6.9), QPointF(15.4, 7.0));
        break;
    }
    case IconId::AudioDisc: {
        p.drawEllipse(QPointF(10.0, 10.0), 6.5, 6.5);
        p.drawEllipse(QPointF(10.0, 10.0), 2.1, 2.1);
        break;
    }
    case IconId::Import: {
        p.drawLine(QPointF(10.0, 3.8), QPointF(10.0, 12.2));
        p.drawLine(QPointF(7.0, 9.4), QPointF(10.0, 12.4));
        p.drawLine(QPointF(13.0, 9.4), QPointF(10.0, 12.4));
        p.drawLine(QPointF(4.0, 15.2), QPointF(16.0, 15.2));
        break;
    }
    case IconId::Export: {
        p.drawLine(QPointF(10.0, 12.2), QPointF(10.0, 3.8));
        p.drawLine(QPointF(7.0, 6.6), QPointF(10.0, 3.6));
        p.drawLine(QPointF(13.0, 6.6), QPointF(10.0, 3.6));
        p.drawLine(QPointF(4.0, 15.2), QPointF(16.0, 15.2));
        break;
    }
    case IconId::Save: {
        QPainterPath s;
        s.moveTo(4.0, 4.0);
        s.lineTo(13.8, 4.0);
        s.lineTo(16.0, 6.2);
        s.lineTo(16.0, 16.0);
        s.lineTo(4.0, 16.0);
        s.closeSubpath();
        p.drawPath(s);
        p.drawRect(QRectF(7.0, 11.0, 6.0, 5.0));
        p.drawRect(QRectF(7.2, 4.0, 4.8, 3.5));
        break;
    }
    case IconId::SignalDot: {
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawEllipse(QPointF(10.0, 10.0), 3.4, 3.4);
        break;
    }
    case IconId::WindowMin: {
        p.drawLine(QPointF(5.0, 10.5), QPointF(15.0, 10.5));
        break;
    }
    case IconId::WindowMax: {
        p.drawRoundedRect(QRectF(5.0, 5.0, 10.0, 10.0), 1.4, 1.4);
        break;
    }
    case IconId::WindowRestore: {
        p.drawRoundedRect(QRectF(4.6, 7.2, 8.2, 8.2), 1.2, 1.2);
        QPainterPath back;
        back.moveTo(7.4, 7.2);
        back.lineTo(7.4, 5.0);
        back.quadTo(7.4, 4.6, 7.8, 4.6);
        back.lineTo(14.8, 4.6);
        back.quadTo(15.4, 4.6, 15.4, 5.2);
        back.lineTo(15.4, 12.2);
        back.quadTo(15.4, 12.6, 14.8, 12.6);
        back.lineTo(12.8, 12.6);
        p.drawPath(back);
        break;
    }
    case IconId::Undo: {
        p.drawLine(QPointF(4.5, 8.5), QPointF(12.2, 8.5));
        p.drawArc(QRectF(8.6, 8.5, 6.8, 6.8), 90 * 16, -180 * 16);
        p.drawLine(QPointF(7.6, 5.4), QPointF(4.3, 8.5));
        p.drawLine(QPointF(7.6, 11.6), QPointF(4.3, 8.5));
        break;
    }
    case IconId::Redo: {
        p.drawLine(QPointF(15.5, 8.5), QPointF(7.8, 8.5));
        p.drawArc(QRectF(4.6, 8.5, 6.8, 6.8), 90 * 16, 180 * 16);
        p.drawLine(QPointF(12.4, 5.4), QPointF(15.7, 8.5));
        p.drawLine(QPointF(12.4, 11.6), QPointF(15.7, 8.5));
        break;
    }
    case IconId::Globe: {
        p.drawEllipse(QPointF(10.0, 10.0), 6.6, 6.6);
        p.drawEllipse(QPointF(10.0, 10.0), 2.9, 6.6);
        p.drawLine(QPointF(3.5, 10.0), QPointF(16.5, 10.0));
        break;
    }
    case IconId::Download: {
        p.drawLine(QPointF(10.0, 3.8), QPointF(10.0, 12.6));
        p.drawLine(QPointF(6.8, 9.6), QPointF(10.0, 12.8));
        p.drawLine(QPointF(13.2, 9.6), QPointF(10.0, 12.8));
        p.drawLine(QPointF(4.0, 15.6), QPointF(16.0, 15.6));
        break;
    }
    case IconId::Calibration: {
        // Minimal tuning waveform + reference circle
        p.drawEllipse(QPointF(10.0, 10.0), 6.6, 6.6);
        p.drawLine(QPointF(5.5, 10.0), QPointF(7.8, 10.0));
        p.drawLine(QPointF(7.8, 10.0), QPointF(9.1, 6.8));
        p.drawLine(QPointF(9.1, 6.8), QPointF(10.9, 13.2));
        p.drawLine(QPointF(10.9, 13.2), QPointF(12.2, 10.0));
        p.drawLine(QPointF(12.2, 10.0), QPointF(14.5, 10.0));
        break;
    }
    case IconId::NowPlaying: {
        p.drawEllipse(QPointF(10.0, 10.0), 6.6, 6.6);
        p.drawEllipse(QPointF(10.0, 10.0), 2.0, 2.0);
        p.drawArc(QRectF(5.8, 5.8, 8.4, 8.4), 20 * 16, 60 * 16);
        break;
    }
    case IconId::UsbDac: {
        p.drawRoundedRect(QRectF(6.0, 7.0, 8.0, 8.5), 1.6, 1.6);
        p.drawLine(QPointF(8.2, 7.0), QPointF(8.2, 4.0));
        p.drawLine(QPointF(11.8, 7.0), QPointF(11.8, 4.0));
        p.drawLine(QPointF(10.0, 15.5), QPointF(10.0, 17.4));
        break;
    }
    case IconId::ImageIcon: {
        p.drawRoundedRect(QRectF(3.2, 4.2, 13.6, 11.6), 2.0, 2.0);
        p.drawEllipse(QPointF(7.4, 8.1), 1.3, 1.3);
        QPainterPath m;
        m.moveTo(4.0, 14.5);
        m.lineTo(8.5, 10.2);
        m.lineTo(11.5, 12.8);
        m.lineTo(13.8, 10.6);
        m.lineTo(16.0, 14.5);
        p.drawPath(m);
        break;
    }
    case IconId::Remix: {
        // Clean 4-stem layered fader/track bars
        p.drawLine(QPointF(3.2, 5.2), QPointF(16.8, 5.2));
        p.drawLine(QPointF(3.2, 8.4), QPointF(16.8, 8.4));
        p.drawLine(QPointF(3.2, 11.6), QPointF(16.8, 11.6));
        p.drawLine(QPointF(3.2, 14.8), QPointF(16.8, 14.8));
        p.setBrush(color);
        p.setPen(Qt::NoPen);
        p.drawRoundedRect(QRectF(6.2, 3.8, 2.8, 2.8), 1.0, 1.0);
        p.drawRoundedRect(QRectF(11.2, 7.0, 2.8, 2.8), 1.0, 1.0);
        p.drawRoundedRect(QRectF(7.8, 10.2, 2.8, 2.8), 1.0, 1.0);
        p.drawRoundedRect(QRectF(12.6, 13.4, 2.8, 2.8), 1.0, 1.0);
        break;
    }
    }

    p.restore();
}

namespace {
class VectorIconEngine : public QIconEngine {
public:
    VectorIconEngine(IconId id, const QColor& color) : id_(id), color_(color) {}

    void paint(QPainter* painter, const QRect& rect, QIcon::Mode mode, QIcon::State) override {
        if (!painter) return;
        QColor c = color_;
        if (mode == QIcon::Disabled) c.setAlphaF(c.alphaF() * 0.4);
        paintIcon(*painter, id_, QRectF(rect), c, 1.5);
    }

    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override {
        return scaledPixmap(size, mode, state, 2.0);
    }

    QPixmap scaledPixmap(const QSize& size, QIcon::Mode mode, QIcon::State, qreal scale) override {
        const qreal dpr = std::max<qreal>(1.0, scale);
        const int pw = std::max(1, static_cast<int>(std::ceil(size.width() * dpr)));
        const int ph = std::max(1, static_cast<int>(std::ceil(size.height() * dpr)));
        QPixmap pm(pw, ph);
        pm.setDevicePixelRatio(dpr);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        QColor c = color_;
        if (mode == QIcon::Disabled) c.setAlphaF(c.alphaF() * 0.4);
        paintIcon(p, id_, QRectF(0, 0, size.width(), size.height()), c, 1.5);
        return pm;
    }

    QIconEngine* clone() const override { return new VectorIconEngine(id_, color_); }

private:
    IconId id_;
    QColor color_;
};
} // namespace

QIcon makeVectorIcon(IconId id, const QColor& color, int size) {
    (void)size;
    return QIcon(new VectorIconEngine(id, color));
}

} // namespace harmonious::ui
