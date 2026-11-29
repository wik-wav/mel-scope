// Theme.cpp -- palette, typefaces and GDI+ drawing primitives shared by every shell.
#include "Theme.h"

#include "Fonts.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwctype>

using namespace Gdiplus;

namespace melscope {

// Palette. Light first; applyTheme() swaps the whole set.
ARGB kBg = argb(0xf7, 0xf8, 0xf7);        // paper
ARGB kSurface = argb(0xff, 0xff, 0xff);
ARGB kSurfaceMuted = argb(0xef, 0xf0, 0xee);
ARGB kText = argb(0x0d, 0x0e, 0x1c);      // ink
ARGB kMuted = argb(0x6c, 0x70, 0x76);
ARGB kBorder = argb(0xd7, 0xd9, 0xd7);    // rule
ARGB kAccent = argb(0x14, 0x20, 0xca);    // accent
ARGB kAccentInk = argb(0x0f, 0x18, 0x9c);
ARGB kSuccess = argb(0x2f, 0x74, 0x66);   // accent-2, darkened for small text
ARGB kTrackBg = argb(0xd7, 0xd9, 0xd7);
ARGB kCardEdge = argb(0x0d, 0x0e, 0x1c);  // card frame: ink on paper
ARGB kDisabled = argb(0xae, 0xb2, 0xb8);  // a control that cannot act right now
ARGB kMark = argb(0xf3, 0xda, 0x34);      // mark: the active-state fill
ARGB kOnMark = argb(0x0d, 0x0e, 0x1c);    // text on top of the mark
ARGB kInk = kText;                        // alias used by the chrome helpers
ARGB kPaper = kBg;
ARGB kShadow = argb(0x0d, 0x0e, 0x1c, 31); // 12 % ink, hard offset, no blur
ARGB kKeyWhite = argb(0xff, 0xff, 0xff);
ARGB kKeyBlack = argb(0x0d, 0x0e, 0x1c);

void applyTheme(int theme)
{
    if (theme >= 1) {
        // dark: the original look, warm accent on near-black chrome
        kBg = argb(0x13, 0x13, 0x18);
        kSurface = argb(0x1c, 0x1c, 0x22);
        kSurfaceMuted = argb(0x26, 0x26, 0x2e);
        kText = argb(0xe9, 0xe7, 0xf1);
        kMuted = argb(0x9a, 0x97, 0xa8);
        kBorder = argb(0x32, 0x32, 0x3c);
        kAccent = argb(0xff, 0x8a, 0x4c);
        kSuccess = argb(0x86, 0xc0, 0x84);
        kTrackBg = argb(0x3a, 0x3a, 0x45);
        kShadow = argb(0, 0, 0, 140);
        kMark = argb(0xf3, 0xda, 0x34);
        kOnMark = argb(0x13, 0x13, 0x18);
        kCardEdge = argb(0x3a, 0x3a, 0x45);
        kDisabled = argb(0x5c, 0x60, 0x68);
        kAccentInk = argb(0xc3, 0xcb, 0xff);
        kKeyWhite = argb(0xe8, 0xe5, 0xee);
        kKeyBlack = argb(0x10, 0x10, 0x16);
    } else {
        kBg = argb(0xf7, 0xf8, 0xf7);
        kSurface = argb(0xff, 0xff, 0xff);
        kSurfaceMuted = argb(0xef, 0xf0, 0xee);
        kText = argb(0x0d, 0x0e, 0x1c);
        kMuted = argb(0x6c, 0x70, 0x76);
        kBorder = argb(0xd7, 0xd9, 0xd7);
        kAccent = argb(0x14, 0x20, 0xca);
        kAccentInk = argb(0x0f, 0x18, 0x9c);
        kSuccess = argb(0x86, 0xc0, 0x84);
        kTrackBg = argb(0xd7, 0xd9, 0xd7);
        kMark = argb(0xf3, 0xda, 0x34);
        kOnMark = argb(0x0d, 0x0e, 0x1c);
        kCardEdge = argb(0x0d, 0x0e, 0x1c);
        kDisabled = argb(0xae, 0xb2, 0xb8);
        kShadow = argb(0x0d, 0x0e, 0x1c, 31);
        kKeyWhite = argb(0xff, 0xff, 0xff);
        kKeyBlack = argb(0x0d, 0x0e, 0x1c);
    }
    kInk = kText;
    kPaper = kBg;
}

// --------------------------------------------------------------------- fonts
GdiResources::GdiResources()
    : family(L"Segoe UI"), serif(L"Georgia"), mono(L"Consolas")
{
}

void GdiResources::loadDisplay()
{
    if (displayTried) return;
    displayTried = true;
    if (mel::kDisplayFontBytes == 0) return;
    displayPfc.AddMemoryFont((const void*)mel::kDisplayFont, (INT)mel::kDisplayFontBytes);
    INT count = displayPfc.GetFamilyCount();
    if (count <= 0) return;
    FontFamily found[4];
    INT got = 0;
    displayPfc.GetFamilies(4, found, &got);
    if (got > 0) {
        WCHAR name[LF_FACESIZE] = {};
        found[0].GetFamilyName(name);
        display.reset(new FontFamily(name, &displayPfc));
    }
}

void GdiResources::ensure(float s)
{
    loadDisplay();
    if (builtScale == s && body) return;
    builtScale = s;
    tiny.reset(new Font(&mono, 10.0f * s, FontStyleRegular, UnitPixel));
    small.reset(new Font(&family, 11.0f * s, FontStyleRegular, UnitPixel));
    body.reset(new Font(&family, 12.0f * s, FontStyleRegular, UnitPixel));
    value.reset(new Font(&mono, 11.5f * s, FontStyleRegular, UnitPixel));
    title.reset(new Font(display ? (const FontFamily*)display.get() : &serif, 16.0f * s,
                         FontStyleRegular, UnitPixel));
    group.reset(new Font(&mono, 9.5f * s, FontStyleBold, UnitPixel));
}

GdiResources& fonts(float scale)
{
    struct Shared {
        GdiResources res;
        Shared() { initGdiplus(); }
    };
    static Shared shared;
    shared.res.ensure(scale > 0.0f ? scale : 1.0f);
    return shared.res;
}

void initGdiplus()
{
    static bool started = false;
    if (started) return;
    started = true;
    GdiplusStartupInput in;
    ULONG_PTR token = 0;
    GdiplusStartup(&token, &in, nullptr); // never shut down; see Theme.h
}

// ----------------------------------------------------------------- primitives
std::wstring widen(const char* s)
{
    std::wstring out;
    if (!s) return out;
    while (*s) {
        const unsigned char c = (unsigned char)*s++;
        if (c < 0x80) {
            out.push_back((wchar_t)c);
        } else if ((c & 0xE0) == 0xC0) {
            const unsigned char c2 = (unsigned char)(*s ? *s++ : 0);
            out.push_back((wchar_t)(((c & 0x1Fu) << 6) | (c2 & 0x3Fu)));
        } else if ((c & 0xF0) == 0xE0) {
            const unsigned char c2 = (unsigned char)(*s ? *s++ : 0);
            const unsigned char c3 = (unsigned char)(*s ? *s++ : 0);
            out.push_back((wchar_t)(((c & 0x0Fu) << 12) | ((c2 & 0x3Fu) << 6) | (c3 & 0x3Fu)));
        } else if ((c & 0xF8) == 0xF0) {
            const unsigned char c2 = (unsigned char)(*s ? *s++ : 0);
            const unsigned char c3 = (unsigned char)(*s ? *s++ : 0);
            const unsigned char c4 = (unsigned char)(*s ? *s++ : 0);
            const unsigned cp = ((unsigned)(c & 0x07u) << 18) | ((unsigned)(c2 & 0x3Fu) << 12)
                                | ((unsigned)(c3 & 0x3Fu) << 6) | (unsigned)(c4 & 0x3Fu);
            if (cp >= 0x10000u) {
                const unsigned v = cp - 0x10000u;
                out.push_back((wchar_t)(0xD800 + (v >> 10)));
                out.push_back((wchar_t)(0xDC00 + (v & 0x3FFu)));
            } else {
                out.push_back((wchar_t)cp);
            }
        } else {
            out.push_back(L'?');
        }
    }
    return out;
}

std::wstring upper(const wchar_t* in)
{
    std::wstring out;
    for (const wchar_t* p = in; p && *p; ++p) out.push_back((wchar_t)std::towupper(*p));
    return out;
}

std::wstring upper(const char* in)
{
    std::wstring out;
    for (const char* p = in; p && *p; ++p) out.push_back((wchar_t)std::towupper((wint_t)(unsigned char)*p));
    return out;
}

void roundRectPath(GraphicsPath& p, RectF r, float radius)
{
    const float d = radius * 2.0f;
    if (radius <= 0.5f) {
        p.AddRectangle(r);
        return;
    }
    p.AddArc(r.X, r.Y, d, d, 180.0f, 90.0f);
    p.AddArc(r.GetRight() - d, r.Y, d, d, 270.0f, 90.0f);
    p.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0.0f, 90.0f);
    p.AddArc(r.X, r.GetBottom() - d, d, d, 90.0f, 90.0f);
    p.CloseFigure();
}

void fillRound(Graphics& g, RectF r, float radius, ARGB colour)
{
    (void)radius;
    SolidBrush b(colour);
    g.FillRectangle(&b, r);
}

void strokeRound(Graphics& g, RectF r, float radius, ARGB colour, float w)
{
    (void)radius;
    Pen pen(Color(colour), w);
    g.DrawRectangle(&pen, r.X + 0.5f, r.Y + 0.5f, r.Width - 1.0f, r.Height - 1.0f);
}

void dropShadow(Graphics& g, RectF r, float s)
{
    fillRound(g, RectF(r.X + 6.0f * s, r.Y + 6.0f * s, r.Width, r.Height), 0.0f, kShadow);
}

void drawText(Graphics& g, const std::wstring& s, RectF r, Font* f, ARGB colour, StringAlignment align,
              StringAlignment valign)
{
    if (!f) return;
    StringFormat fmt;
    fmt.SetAlignment(align);
    fmt.SetLineAlignment(valign);
    fmt.SetFormatFlags(StringFormatFlagsNoWrap);
    fmt.SetTrimming(StringTrimmingEllipsisCharacter);
    SolidBrush b(colour);
    g.DrawString(s.c_str(), -1, f, r, &fmt, &b);
}

void drawTextShadow(Graphics& g, const std::wstring& s, RectF r, Font* f, ARGB colour,
                    StringAlignment align, ARGB shadowColour)
{
    RectF shadow(r.X + 1.0f, r.Y + 1.0f, r.Width, r.Height);
    drawText(g, s, shadow, f, shadowColour, align);
    drawText(g, s, r, f, colour, align);
}

void chromeButton(Graphics& g, RectF r, const wchar_t* label, Font* f, bool hover, bool active)
{
    const ARGB fill = active ? kMark : (hover ? kInk : kSurface);
    const ARGB ink = active ? kOnMark : (hover ? kPaper : kInk);
    fillRound(g, r, 0.0f, fill);
    strokeRound(g, r, 0.0f, kInk);
    drawText(g, label, r, f, ink, StringAlignmentCenter);
}

// ------------------------------------------------------------- value readouts
std::string hzText(float hz)
{
    char buf[64];
    if (hz >= 1000.0f) {
        const float k = hz / 1000.0f;
        std::snprintf(buf, sizeof buf, (k < 10.0f ? "%.2f kHz" : "%.1f kHz"), k);
    } else {
        std::snprintf(buf, sizeof buf, "%.0f Hz", hz);
    }
    return buf;
}

bool isBlackKey(int note)
{
    const int n = ((note % 12) + 12) % 12;
    return n == 1 || n == 3 || n == 6 || n == 8 || n == 10;
}

float noteToHz(float note) { return 440.0f * std::pow(2.0f, (note - 69.0f) / 12.0f); }

float hzToNote(float hz) { return 69.0f + 12.0f * std::log2(std::max(1e-3f, hz) / 440.0f); }

const char* noteName(int note)
{
    static const char* names[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    static char buf[8];
    const int n = ((note % 12) + 12) % 12;
    std::snprintf(buf, sizeof buf, "%s%d", names[n], note / 12 - 1);
    return buf;
}

std::string shortHzText(float hz)
{
    char buf[32];
    if (hz >= 1000.0f) std::snprintf(buf, sizeof buf, hz >= 10000.0f ? "%.0fk" : "%.2fk", hz / 1000.0f);
    else std::snprintf(buf, sizeof buf, hz >= 10.0f ? "%.0f" : "%.1f", hz);
    return buf;
}

} // namespace melscope
