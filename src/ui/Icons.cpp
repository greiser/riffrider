#include "ui/Icons.h"

#include <wx/brush.h>
#include <wx/graphics.h>
#include <wx/pen.h>

#include <cmath>
#include <initializer_list>
#include <utility>

namespace rm::ui {
namespace {

constexpr double kPi = 3.14159265358979323846;
double Rad(double deg) { return deg * kPi / 180.0; }

struct Painter {
    wxGraphicsContext* gc;
    wxColour col;

    void stroke(const wxGraphicsPath& p) { gc->StrokePath(p); }
    void fill(const wxGraphicsPath& p) { gc->FillPath(p); }
    wxGraphicsPath path() { return gc->CreatePath(); }

    void line(double x0, double y0, double x1, double y1)
    {
        auto p = path();
        p.MoveToPoint(x0, y0);
        p.AddLineToPoint(x1, y1);
        stroke(p);
    }
    void poly(std::initializer_list<std::pair<double, double>> pts, bool close = false, bool filled = false)
    {
        auto p = path();
        bool first = true;
        for (auto [x, y] : pts) {
            if (first) p.MoveToPoint(x, y); else p.AddLineToPoint(x, y);
            first = false;
        }
        if (close) p.CloseSubpath();
        if (filled) fill(p);
        stroke(p);
    }
    void circle(double cx, double cy, double r, bool filled = false)
    {
        auto p = path();
        p.AddCircle(cx, cy, r);
        if (filled) fill(p);
        stroke(p);
    }
    void dot(double cx, double cy, double r)
    {
        auto p = path();
        p.AddCircle(cx, cy, r);
        fill(p);
    }
    void rrect(double x, double y, double w, double h, double r, bool filled = false)
    {
        auto p = path();
        p.AddRoundedRectangle(x, y, w, h, r);
        if (filled) fill(p);
        stroke(p);
    }
    void arc(double cx, double cy, double r, double a0, double a1, bool clockwise = true)
    {
        auto p = path();
        p.AddArc(cx, cy, r, Rad(a0), Rad(a1), clockwise);
        stroke(p);
    }
};

} // namespace

void DrawIcon(wxGraphicsContext* gc, Icon icon, double x, double y, double size, const wxColour& color)
{
    if (icon == Icon::None || !gc) return;
    gc->PushState();
    gc->Translate(x, y);
    const double s = size / 24.0;
    gc->Scale(s, s);
    // Keep the stroke at least ~1.5 device px so small icons do not go faint.
    const double w = std::max(2.0, 1.5 / s);
    gc->SetPen(gc->CreatePen(wxGraphicsPenInfo(color, w).Cap(wxCAP_ROUND).Join(wxJOIN_ROUND)));
    gc->SetBrush(wxBrush(color));
    Painter P{gc, color};

    switch (icon) {
    case Icon::None: break;
    case Icon::Play: P.poly({{7, 4.5}, {19.5, 12}, {7, 19.5}}, true, true); break;
    case Icon::Pause:
        P.rrect(6, 4.5, 3.5, 15, 1, true);
        P.rrect(14.5, 4.5, 3.5, 15, 1, true);
        break;
    case Icon::Stop: P.rrect(6, 6, 12, 12, 2, true); break;
    case Icon::SkipBack:
        P.poly({{19, 5}, {9, 12}, {19, 19}}, true, true);
        P.line(5, 5, 5, 19);
        break;
    case Icon::SkipForward:
        P.poly({{5, 5}, {15, 12}, {5, 19}}, true, true);
        P.line(19, 5, 19, 19);
        break;
    case Icon::Back:   // rewind (two filled triangles)
        P.poly({{11, 6}, {3.5, 12}, {11, 18}}, true, true);
        P.poly({{20, 6}, {12.5, 12}, {20, 18}}, true, true);
        break;
    case Icon::Forward:
        P.poly({{4, 6}, {11.5, 12}, {4, 18}}, true, true);
        P.poly({{13, 6}, {20.5, 12}, {13, 18}}, true, true);
        break;
    case Icon::Loop:
        P.poly({{17, 2.5}, {20.5, 6}, {17, 9.5}});
        P.poly({{3.5, 11}, {3.5, 10}});
        P.arc(7.5, 10, 4, 180, 270);
        P.line(7.5, 6, 20.5, 6);
        P.poly({{7, 21.5}, {3.5, 18}, {7, 14.5}});
        P.arc(16.5, 14, 4, 0, 90);
        P.line(20.5, 13, 20.5, 14);
        P.line(16.5, 18, 3.5, 18);
        break;
    case Icon::Folder:
        P.poly({{3, 6}, {3, 18.5}, {21, 18.5}, {21, 8}, {12, 8}, {10, 5}, {3, 5}, {3, 6}}, true);
        break;
    case Icon::Plus: P.line(12, 5, 12, 19); P.line(5, 12, 19, 12); break;
    case Icon::Minus: P.line(5, 12, 19, 12); break;
    case Icon::ChevronDown: P.poly({{6, 9}, {12, 15}, {18, 9}}); break;
    case Icon::Reset:
        P.arc(12, 12, 8, 200, 160, true);
        P.poly({{3.5, 4.5}, {4.6, 9.3}, {9.3, 8.2}});
        break;
    case Icon::Gauge:
        P.arc(12, 15, 9, 180, 360, true);
        P.line(12, 15, 16.5, 9.5);
        P.dot(12, 15, 1.8);
        P.line(3, 15, 5, 15);
        P.line(19, 15, 21, 15);
        P.line(12, 6, 12, 8);
        break;
    case Icon::TuningFork:
        P.poly({{8, 3}, {8, 10}});
        P.poly({{16, 3}, {16, 10}});
        P.arc(12, 10, 4, 0, 180, true);
        P.line(12, 14, 12, 21);
        break;
    case Icon::Magnet:
        P.poly({{4, 3}, {4, 12}});
        P.arc(12, 12, 8, 180, 0, false);
        P.poly({{20, 12}, {20, 3}, {15, 3}, {15, 12}});
        P.arc(12, 12, 3, 0, 180, true);
        P.poly({{9, 12}, {9, 3}, {4, 3}});
        P.line(4, 7, 9, 7);
        P.line(15, 7, 20, 7);
        break;
    case Icon::Sliders:
        P.line(6, 4, 6, 20); P.line(12, 4, 12, 20); P.line(18, 4, 18, 20);
        P.line(3.5, 14, 8.5, 14); P.line(9.5, 8, 14.5, 8); P.line(15.5, 16, 20.5, 16);
        break;
    case Icon::Wave:
        P.line(3, 10, 3, 14); P.line(7, 6, 7, 18); P.line(11, 3, 11, 21); P.line(15, 8, 15, 16); P.line(19, 5, 19, 19);
        break;
    case Icon::Note:
        P.circle(7.5, 17.5, 3, true);
        P.line(10.5, 17.5, 10.5, 4);
        P.poly({{10.5, 4}, {18, 6.5}, {18, 10}, {10.5, 7.5}}, true, true);
        break;
    case Icon::Mic:
        P.rrect(9, 2.5, 6, 11.5, 3);
        P.arc(12, 10.5, 7, 0, 180, false);
        P.line(12, 17.5, 12, 21.5);
        P.line(8.5, 21.5, 15.5, 21.5);
        break;
    case Icon::Drum: {
        auto p = gc->CreatePath();
        p.AddEllipse(3.5, 6, 17, 6);
        P.stroke(p);
        P.line(3.5, 9, 3.5, 16);
        P.line(20.5, 9, 20.5, 16);
        auto b = gc->CreatePath();
        b.MoveToPoint(3.5, 16);
        b.AddCurveToPoint(3.5, 20.5, 20.5, 20.5, 20.5, 16);
        P.stroke(b);
        P.line(8, 2, 11, 7.5);
        P.line(17, 2, 14, 7.5);
        break;
    }
    case Icon::Guitar:
        P.circle(8.5, 15.5, 5.5);
        P.dot(8.5, 15.5, 1.6);
        P.line(11.5, 12.5, 19, 5);
        P.line(17.5, 3.5, 21, 7);
        break;
    case Icon::Piano:
        P.rrect(3, 5, 18, 14, 2);
        P.line(9, 12, 9, 19); P.line(15, 12, 15, 19);
        P.rrect(7.2, 5, 3.6, 7, 0.5, true);
        P.rrect(13.2, 5, 3.6, 7, 0.5, true);
        break;
    case Icon::Sparkle: {
        auto p = gc->CreatePath();
        p.MoveToPoint(12, 3);
        p.AddQuadCurveToPoint(13, 11, 21, 12);
        p.AddQuadCurveToPoint(13, 13, 12, 21);
        p.AddQuadCurveToPoint(11, 13, 3, 12);
        p.AddQuadCurveToPoint(11, 11, 12, 3);
        p.CloseSubpath();
        P.fill(p);
        P.stroke(p);
        break;
    }
    case Icon::Keyboard:
        P.rrect(2.5, 6, 19, 12, 2);
        for (double kx : {6.5, 10.0, 13.5, 17.0}) P.dot(kx, 10, 0.9);
        P.line(8, 14.5, 16, 14.5);
        break;
    case Icon::Trash:
        P.line(4, 6.5, 20, 6.5);
        P.poly({{9, 6.5}, {9, 4}, {15, 4}, {15, 6.5}});
        P.poly({{6, 6.5}, {7, 20}, {17, 20}, {18, 6.5}});
        break;
    case Icon::Wand:
        P.line(4, 20, 14.5, 9.5);
        P.line(17, 2.5, 17, 6.5); P.line(15, 4.5, 19, 4.5);
        P.line(20, 9.5, 20, 12.5); P.line(18.5, 11, 21.5, 11);
        P.line(11, 3, 11, 5.5); P.line(9.75, 4.25, 12.25, 4.25);
        break;
    case Icon::Flag:
        P.line(5, 21, 5, 3.5);
        P.poly({{5, 4}, {19, 4}, {15.5, 9}, {19, 14}, {5, 14}}, true);
        break;
    case Icon::Bookmark: P.poly({{6, 3}, {18, 3}, {18, 21}, {12, 16.5}, {6, 21}}, true); break;
    case Icon::More: P.dot(5, 12, 1.8); P.dot(12, 12, 1.8); P.dot(19, 12, 1.8); break;
    case Icon::Upload:
        P.line(12, 15, 12, 3.5);
        P.poly({{7, 8.5}, {12, 3.5}, {17, 8.5}});
        P.poly({{3.5, 14.5}, {3.5, 19.5}, {20.5, 19.5}, {20.5, 14.5}});
        break;
    case Icon::Check: P.poly({{5, 12.5}, {10, 17.5}, {19, 7}}); break;
    case Icon::Close: P.line(6, 6, 18, 18); P.line(18, 6, 6, 18); break;
    case Icon::Metronome:
        P.poly({{9, 3}, {15, 3}, {19.5, 21}, {4.5, 21}}, true);
        P.line(12, 17, 17.5, 6.5);
        P.line(6.5, 15, 17.5, 15);
        break;
    case Icon::Help:
        P.circle(12, 12, 9.5);
        P.arc(12, 9.5, 2.8, 200, 90, true);
        P.line(12, 12.3, 12, 13.5);
        P.dot(12, 17, 1.2);
        break;
    case Icon::Headphones:
        P.arc(12, 13, 8.5, 180, 360, true);
        P.rrect(3.5, 13, 4, 7, 1.5, true);
        P.rrect(16.5, 13, 4, 7, 1.5, true);
        break;
    case Icon::PanelLeft:
        P.rrect(3.5, 4.5, 17, 15, 2.5);
        P.line(9.5, 4.5, 9.5, 19.5);
        P.line(5.8, 8.5, 7.5, 8.5);
        P.line(5.8, 11.5, 7.5, 11.5);
        break;
    case Icon::PanelRight:
        P.rrect(3.5, 4.5, 17, 15, 2.5);
        P.line(14.5, 4.5, 14.5, 19.5);
        P.line(16.5, 8.5, 18.2, 8.5);
        P.line(16.5, 11.5, 18.2, 11.5);
        break;
    case Icon::PanelTop:
        P.rrect(3.5, 4.5, 17, 15, 2.5);
        P.line(3.5, 9.5, 20.5, 9.5);
        P.line(6.5, 7, 8, 7);
        P.line(10, 7, 11.5, 7);
        break;
    case Icon::PanelBottom:
        P.rrect(3.5, 4.5, 17, 15, 2.5);
        P.line(3.5, 14.5, 20.5, 14.5);
        P.line(6.5, 17, 8, 17);
        P.line(10, 17, 11.5, 17);
        break;
    case Icon::Focus:   // four corners: the view fills the frame
        P.line(4, 9, 4, 4); P.line(4, 4, 9, 4);
        P.line(15, 4, 20, 4); P.line(20, 4, 20, 9);
        P.line(20, 15, 20, 20); P.line(20, 20, 15, 20);
        P.line(9, 20, 4, 20); P.line(4, 20, 4, 15);
        break;
    }
    gc->PopState();
}

} // namespace rm::ui
