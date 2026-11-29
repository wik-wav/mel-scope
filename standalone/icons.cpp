// icons.cpp -- a small SVG path reader, so Material's outlines can be filled with GDI+.
//
// Only what those SVGs use is implemented: M L H V C S Q T Z in both cases, with the
// compact number style Material writes them in ("M560-131v-82q90-26 145-100", where a
// minus sign starts the next number without a separator). Quadratic segments are
// raised to cubics because GraphicsPath has no quad.
#include "icons.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <vector>

using namespace Gdiplus;

namespace melscope {
namespace icons {

// Material Symbols Sharp, official outlines. The transport glyphs use the FILL 1
// cut, which is the one the design system asks for on transport controls.
const char* const kVolumeUp =
    "M560-131v-82q90-26 145-100t55-168q0-94-55-168T560-749v-82q124 28 202 125.5T840-481q0 127-78 "
    "224.5T560-131ZM120-360v-240h160l200-200v640L280-360H120Zm440 40v-322q47 22 73.5 66t26.5 "
    "96q0 51-26.5 94.5T560-320ZM400-606l-86 86H200v80h114l86 86v-252ZM300-480Z";
const char* const kVolumeOff =
    "M792-56 671-177q-25 16-53 27.5T560-131v-82q14-5 27.5-10t25.5-12L480-368v208L280-360H120v-240h128L56-792l"
    "56-56 736 736-56 56Zm-8-232-58-58q17-31 25.5-65t8.5-70q0-94-55-168T560-749v-82q124 28 202 125.5T840-481q0 "
    "53-14.5 102T784-288ZM650-422l-90-90v-130q47 22 73.5 66t26.5 96q0 15-2.5 29.5T650-422ZM480-592 "
    "376-696l104-104v208Zm-80 238v-94l-72-72H200v80h114l86 86Zm-36-130Z";
const char* const kPlayArrow = "M320-200v-560l440 280-440 280Z";
const char* const kPause = "M560-200v-560h160v560H560Zm-320 0v-560h160v560H240Z";
const char* const kStop = "M240-240v-480h480v480H240Z";
const char* const kCheck = "M382-240 154-468l57-57 171 171 367-367 57 57-424 424Z";

namespace {

struct Reader {
    const char* p = nullptr;
    bool more() const { return p && *p; }
    void skipSpace()
    {
        while (*p == ' ' || *p == ',' || *p == '\t' || *p == '\n' || *p == '\r') ++p;
    }
    // One number, in the compact form the SVGs use (a sign starts a new number).
    double number()
    {
        skipSpace();
        char* end = nullptr;
        const double v = std::strtod(p, &end);
        if (end == p) {
            ++p; // never spin on a malformed byte
            return 0.0;
        }
        p = end;
        return v;
    }
    bool atNumber()
    {
        skipSpace();
        const char c = *p;
        return (c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.';
    }
};

// Material's grid: x 0..960, y -960..0 (the baseline sits at -960).
inline float mapX(double x, const RectF& box) { return box.X + (float)(x / 960.0) * box.Width; }
inline float mapY(double y, const RectF& box) { return box.Y + (float)((y + 960.0) / 960.0) * box.Height; }

} // namespace

void draw(Graphics& g, const char* pathData, RectF box, ARGB colour)
{
    if (!pathData || box.Width <= 0.0f || box.Height <= 0.0f) return;

    GraphicsPath path(FillModeAlternate);
    Reader r{ pathData };
    double cx = 0, cy = 0;      // current point
    double sx = 0, sy = 0;      // subpath start
    double lastC1x = 0, lastC1y = 0; // previous cubic control point (for S)
    double lastQx = 0, lastQy = 0;   // previous quadratic control point (for T)
    // SVG's S and T reflect the previous curve. A chain written without repeating the
    // letter ("t1 1 2 2 3 3") reflects within the chain, so the state is tracked per
    // segment rather than per command letter.
    bool prevWasCubic = false;
    bool prevWasQuad = false;
    bool haveSubpath = false;

    auto lineTo = [&](double x, double y) {
        path.AddLine(mapX(cx, box), mapY(cy, box), mapX(x, box), mapY(y, box));
        cx = x;
        cy = y;
        prevWasCubic = prevWasQuad = false;
    };
    auto cubicTo = [&](double x1, double y1, double x2, double y2, double x, double y) {
        path.AddBezier(mapX(cx, box), mapY(cy, box), mapX(x1, box), mapY(y1, box), mapX(x2, box),
                       mapY(y2, box), mapX(x, box), mapY(y, box));
        lastC1x = x2;
        lastC1y = y2;
        cx = x;
        cy = y;
        prevWasCubic = true;
        prevWasQuad = false;
    };
    auto quadTo = [&](double qx, double qy, double x, double y) {
        // raise the quadratic to the equivalent cubic
        const double c1x = cx + 2.0 / 3.0 * (qx - cx);
        const double c1y = cy + 2.0 / 3.0 * (qy - cy);
        const double c2x = x + 2.0 / 3.0 * (qx - x);
        const double c2y = y + 2.0 / 3.0 * (qy - y);
        cubicTo(c1x, c1y, c2x, c2y, x, y);
        lastQx = qx;
        lastQy = qy;
        prevWasQuad = true;
        prevWasCubic = false;
    };

    char prevCmd = 0;
    while (r.more()) {
        r.skipSpace();
        if (!r.more()) break;
        char cmd = *r.p;
        if ((cmd >= 'A' && cmd <= 'Z') || (cmd >= 'a' && cmd <= 'z')) {
            ++r.p;
        } else if (prevCmd) {
            cmd = prevCmd; // implicit repeat of the previous command
        } else {
            ++r.p;
            continue;
        }

        const bool rel = (cmd >= 'a');
        const double ox = rel ? cx : 0.0;
        const double oy = rel ? cy : 0.0;

        switch (cmd >= 'a' ? (char)(cmd - 'a' + 'A') : cmd) {
        case 'M': {
            const double x = r.number() + ox;
            const double y = r.number() + oy;
            if (haveSubpath) path.CloseFigure();
            path.StartFigure();
            cx = sx = x;
            cy = sy = y;
            haveSubpath = true;
            // following pairs are line-tos
            while (r.atNumber()) {
                const double nx = r.number() + (rel ? cx : 0.0);
                const double ny = r.number() + (rel ? cy : 0.0);
                lineTo(nx, ny);
            }
            break;
        }
        case 'L':
            do {
                const double x = r.number() + (rel ? cx : 0.0);
                const double y = r.number() + (rel ? cy : 0.0);
                lineTo(x, y);
            } while (r.atNumber());
            break;
        case 'H':
            do {
                const double x = r.number() + (rel ? cx : 0.0);
                lineTo(x, cy);
            } while (r.atNumber());
            break;
        case 'V':
            do {
                const double y = r.number() + (rel ? cy : 0.0);
                lineTo(cx, y);
            } while (r.atNumber());
            break;
        case 'C':
            do {
                const double x1 = r.number() + (rel ? cx : 0.0);
                const double y1 = r.number() + (rel ? cy : 0.0);
                const double x2 = r.number() + (rel ? cx : 0.0);
                const double y2 = r.number() + (rel ? cy : 0.0);
                const double x = r.number() + (rel ? cx : 0.0);
                const double y = r.number() + (rel ? cy : 0.0);
                cubicTo(x1, y1, x2, y2, x, y);
            } while (r.atNumber());
            break;
        case 'S':
            do {
                // the first control point mirrors the previous curve's second one
                const double rx = prevWasCubic ? 2.0 * cx - lastC1x : cx;
                const double ry = prevWasCubic ? 2.0 * cy - lastC1y : cy;
                const double x2 = r.number() + (rel ? cx : 0.0);
                const double y2 = r.number() + (rel ? cy : 0.0);
                const double x = r.number() + (rel ? cx : 0.0);
                const double y = r.number() + (rel ? cy : 0.0);
                cubicTo(rx, ry, x2, y2, x, y);
            } while (r.atNumber());
            break;
        case 'Q':
            do {
                const double qx = r.number() + (rel ? cx : 0.0);
                const double qy = r.number() + (rel ? cy : 0.0);
                const double x = r.number() + (rel ? cx : 0.0);
                const double y = r.number() + (rel ? cy : 0.0);
                quadTo(qx, qy, x, y);
            } while (r.atNumber());
            break;
        case 'T':
            do {
                const double qx = prevWasQuad ? 2.0 * cx - lastQx : cx;
                const double qy = prevWasQuad ? 2.0 * cy - lastQy : cy;
                const double x = r.number() + (rel ? cx : 0.0);
                const double y = r.number() + (rel ? cy : 0.0);
                quadTo(qx, qy, x, y);
            } while (r.atNumber());
            break;
        case 'Z':
            path.CloseFigure();
            cx = sx;
            cy = sy;
            break;
        default:
            break;
        }
        prevCmd = cmd;
    }

    SolidBrush brush{ Color(colour) };
    g.FillPath(&brush, &path);
}

} // namespace icons
} // namespace melscope
