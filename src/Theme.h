// Theme.h -- the drawing kit shared by the editor (Gui.cpp) and by the shells.
//
// The palette, the three typefaces and the handful of primitives that every piece of
// chrome is built from. The plugin editor uses them for its own header and panel; the
// standalone shell uses the same ones for the window chrome around that editor, so a
// title bar drawn by the shell cannot drift away from the interface it frames.
//
// Nothing here owns a window or a host: it is GDI+ drawing only.
#pragma once

#include <windows.h>

// GDI+ needs the COM property-id types, which windows.h does not pull in on its own.
#include <objidl.h>
#include <propidl.h>
#include <gdiplus.h>

#include <memory>
#include <string>

namespace melscope {

// NOTE: (r, g, b, a) -- not (a, r, g, b). Pass three arguments for opaque.
inline Gdiplus::ARGB argb(int r, int g, int b, int a = 255)
{
    return ((Gdiplus::ARGB)a << 24) | ((Gdiplus::ARGB)r << 16) | ((Gdiplus::ARGB)g << 8) | (Gdiplus::ARGB)b;
}

// ------------------------------------------------------------------- palette
// Light design tokens: background / surface / surface-muted / foreground / muted /
// border / accent / success, plus the yellow "mark" used for the active state.
// applyTheme() swaps the whole set when the Theme parameter changes.
extern Gdiplus::ARGB kBg;           // paper
extern Gdiplus::ARGB kSurface;
extern Gdiplus::ARGB kSurfaceMuted;
extern Gdiplus::ARGB kText;         // ink
extern Gdiplus::ARGB kMuted;
extern Gdiplus::ARGB kBorder;       // rule
extern Gdiplus::ARGB kAccent;
extern Gdiplus::ARGB kAccentInk;
extern Gdiplus::ARGB kSuccess;
extern Gdiplus::ARGB kTrackBg;
extern Gdiplus::ARGB kCardEdge;     // card frame: ink on paper
extern Gdiplus::ARGB kDisabled;     // a control that cannot act right now
extern Gdiplus::ARGB kMark;         // mark: the active-state fill
extern Gdiplus::ARGB kOnMark;       // text on top of the mark
extern Gdiplus::ARGB kInk;          // alias used by the chrome helpers
extern Gdiplus::ARGB kPaper;
extern Gdiplus::ARGB kShadow;       // hard offset shadow
// piano keys keep their own colours: chrome must not turn them orange
extern Gdiplus::ARGB kKeyWhite;
extern Gdiplus::ARGB kKeyBlack;

void applyTheme(int theme); // 0 = light, 1 = dark

// --------------------------------------------------------------------- fonts
// The system's three faces: serif display, sans body, mono micro-labels.
// Merriweather ships inside the binary (OFL), with Georgia as the fallback.
struct GdiResources {
    Gdiplus::FontFamily family;
    Gdiplus::FontFamily serif;
    Gdiplus::FontFamily mono;
    Gdiplus::PrivateFontCollection displayPfc;
    std::unique_ptr<Gdiplus::FontFamily> display;
    bool displayTried = false;
    std::unique_ptr<Gdiplus::Font> tiny, small, body, value, title, group;
    float builtScale = 0;

    GdiResources();
    void loadDisplay();
    // Rebuilds every face for the given scale. Cheap and idempotent.
    void ensure(float s);
};

// The one shared set of faces, for the editor and for a shell's chrome alike.
GdiResources& fonts(float scale);

// GDI+ startup, done once per process and deliberately never shut down: the
// destructor would run during DLL_PROCESS_DETACH, where GdiplusShutdown blocks on
// the loader lock and hung plugin unload (found by the VST3 host test). The process
// reclaims the token on exit anyway.
void initGdiplus();

// ----------------------------------------------------------------- primitives
// UTF-8 (the UI strings use -E and ?) to wide, byte-by-byte would mojibake.
std::wstring widen(const char* s);
std::wstring upper(const wchar_t* in);
std::wstring upper(const char* in);

void roundRectPath(Gdiplus::GraphicsPath& p, Gdiplus::RectF r, float radius);
// The design system has no rounded corners: every chrome shape is a rectangle with a
// 1px edge. The radius argument is kept so call sites stay unchanged.
void fillRound(Gdiplus::Graphics& g, Gdiplus::RectF r, float radius, Gdiplus::ARGB colour);
void strokeRound(Gdiplus::Graphics& g, Gdiplus::RectF r, float radius, Gdiplus::ARGB colour,
                 float w = 1.0f);
// Hard offset shadow (6px 6px 0), the system's only elevation.
void dropShadow(Gdiplus::Graphics& g, Gdiplus::RectF r, float s);
void drawText(Gdiplus::Graphics& g, const std::wstring& s, Gdiplus::RectF r, Gdiplus::Font* f,
              Gdiplus::ARGB colour,
              Gdiplus::StringAlignment align = Gdiplus::StringAlignmentNear,
              Gdiplus::StringAlignment valign = Gdiplus::StringAlignmentCenter);
// Draws text with a 1px dark drop shadow so it stays readable over an image.
void drawTextShadow(Gdiplus::Graphics& g, const std::wstring& s, Gdiplus::RectF r, Gdiplus::Font* f,
                    Gdiplus::ARGB colour,
                    Gdiplus::StringAlignment align = Gdiplus::StringAlignmentNear,
                    Gdiplus::ARGB shadowColour = argb(0, 0, 0, 190));
// Chrome button: 1px ink edge, sharp, uppercase mono label. Hover inverts to ink; the
// active state fills with the mark colour.
void chromeButton(Gdiplus::Graphics& g, Gdiplus::RectF r, const wchar_t* label, Gdiplus::Font* f,
                  bool hover, bool active);

// ------------------------------------------------------------- value readouts
std::string hzText(float hz);
std::string shortHzText(float hz);
bool isBlackKey(int note);
float noteToHz(float note);
float hzToNote(float hz);
const char* noteName(int note);

} // namespace melscope
