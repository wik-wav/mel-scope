// main.cpp -- the Mel Scope standalone app.
//
// This is the plug-in with two differences: it draws a file instead of a live stream
// (the whole take is analysed once and browsed, with a transport that plays it), and
// it opens files (audio, a reference, and MIDI notes) because there is no host to give
// it any.
//
// Everything inside the frame is the plug-in's own editor: src/App + src/Gui, the same
// code the CLAP and VST3 builds run, so every control, colour and readout is identical.
// The frame itself -- the app bar with the menu, the transport and the timeline -- is
// what a host would otherwise provide.
#include "../src/App.h"
#include "../src/Colormaps.h"
#include "../src/Gui.h"
#include "../src/MelCore.h"
#include "../src/Theme.h"
#include "audiofile.h"
#include "icons.h"
#include "midifile.h"
#include "player.h"

#include <windows.h>

#include <commdlg.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <knownfolders.h>
#include <shlobj.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <memory>
#include <string>
#include <vector>

using namespace Gdiplus;
using namespace melscope;

namespace {

// ---------------------------------------------------------------------- commands
enum Command {
    kCmdOpenAudio = 1000,
    kCmdOpenReference,
    kCmdOpenMidi,
    kCmdCloseReference,
    kCmdCloseMidi,
    kCmdSaveImage,
    kCmdExit,
    kCmdPlayPause,
    kCmdStop,
    kCmdLoop,
    kCmdGoStart,
    kCmdGoEnd,
    kCmdFollow,
    kCmdZoomFit,
    kCmdFullRange,
    kCmdHelp,
    kCmdAbout,
    kCmdAudioSettings,
    kCmdRestartAdmin,
};

// The application's own menu is the first cell in the bar, the way a Mac puts the app menu
// leftmost: it carries the about box, the audio settings and the help sheet.
enum MenuIndex { kMenuMelScope = 0, kMenuFile, kMenuPlayback, kMenuView, kMenuCount };

const wchar_t* const kMenuLabels[kMenuCount] = { L"Mel Scope", L"File", L"Playback", L"View" };

enum TransportIndex { kPlay = 0, kStop, kLoop, kFullRange, kSpeaker };

// ------------------------------------------------------------------------- shell
struct Shell {
    App app;
    std::unique_ptr<Gui> gui;
    Player player;
    HWND hwnd = nullptr;

    float dpi = 1.0f;       // monitor scale
    float uiScale = 1.0f;   // the editor's own UI scale, so the chrome matches it
    float scale = 1.0f;     // dpi * uiScale
    int width = 0, height = 0;
    int barH = 0, actH = 0;

    // hit rectangles, rebuilt by layout() and used by both painting and the mouse
    RectF menuStrip, statusRect, winButtons[3];
    RectF settingsCell;
    RectF menuCells[kMenuCount];
    RectF playBtn, stopBtn, timeline, timeText, loopBtn, fullRangeBtn, speakerBtn;
    int hoverMenu = -1, hoverWin = -1, hoverTransport = -1;
    bool mouseTracking = false;   // WM_MOUSELEAVE is armed
    int openMenu = -1;
    bool hoverSettings = false;

    bool draggingTimeline = false;
    bool followPlayhead = true;
    bool wasAnalysing = false;
    std::wstring probePath;   // headless only: capture the real window and its frame
    bool probeMaximised = false;
    bool shotPanel = false;       // headless only: open the panel for the picture
    bool shotAudioSheet = false;  // headless only: open the audio sheet for the picture
    // ---- audio settings sheet
    bool audioSheet = false;
    std::vector<melscope::Player::OutputDevice> audioDevices;
    int audioSel = -1;        // index into audioDevices, -1 = the system default
    int audioBufferMs = 20;
    std::wstring audioStatus;
    int audioHover = -1;      // 0..n-1 devices, then the buffer chips, then close
    bool shotHelp = false;  // headless only: open the help sheet
    bool shotVolume = false; // headless only: show the volume popup
    int shotDropdown = -1;   // headless only: open this parameter's list
    int shotMenu = -1;       // headless only: open this menu in the picture
    bool windowCheck = false; // headless only: print the frame's hit test results

    // the volume lives in its own small window: a popup gives the slider room to be
    // precise, which 80 px in the action bar could not
    HWND volumePopup = nullptr;
    HWND menuWindow = nullptr;
    bool volumePopupOpen = false;
    bool draggingVolume = false;

    std::wstring status; // transient message in the app bar
    ULONGLONG statusUntil = 0;

    // back buffer for the chrome
    HDC memDC = nullptr;
    HBITMAP bitmap = nullptr;
    HBITMAP oldBitmap = nullptr;
    void* pixels = nullptr;
    int bufW = 0, bufH = 0;
};

Shell g;

// ------------------------------------------------------------------- small utils
std::wstring baseName(const std::wstring& path)
{
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

std::wstring lowerExtension(const std::wstring& path)
{
    const size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos) return std::wstring();
    std::wstring ext = path.substr(dot + 1);
    for (wchar_t& c : ext) c = (wchar_t)towlower(c);
    return ext;
}

// The transport readout: minutes and seconds with a tenth, hours when it needs them.
std::wstring timecode(double t)
{
    if (!(t > 0.0)) t = 0.0;
    const int whole = (int)t;
    const int tenth = (int)((t - (double)whole) * 10.0 + 0.5) % 10;
    wchar_t buf[40];
    if (t >= 3600.0)
        std::swprintf(buf, 40, L"%d:%02d:%02d", whole / 3600, (whole / 60) % 60, whole % 60);
    else
        std::swprintf(buf, 40, L"%d:%02d.%d", whole / 60, whole % 60, tenth);
    return buf;
}

std::wstring durationText(double t)
{
    wchar_t buf[40];
    const int whole = (int)(t + 0.5);
    std::swprintf(buf, 40, L"%d:%02d", whole / 60, whole % 60);
    return buf;
}

float textWidth(Graphics& gfx, const std::wstring& s, Font* f)
{
    if (!f || s.empty()) return 0.0f;
    RectF box;
    StringFormat fmt;
    fmt.SetFormatFlags(StringFormatFlagsNoWrap | StringFormatFlagsMeasureTrailingSpaces);
    gfx.MeasureString(s.c_str(), -1, f, PointF(0.0f, 0.0f), &fmt, &box);
    return box.Width;
}

// ------------------------------------------------------------------- diagnostics
FILE* g_logFile = nullptr;

void shellLog(const char* fmt, ...)
{
    if (!g_logFile) return;
    va_list args;
    va_start(args, fmt);
    std::vfprintf(g_logFile, fmt, args);
    va_end(args);
    std::fputc('\n', g_logFile);
    std::fflush(g_logFile);
}

// The editor repaints itself when its own state gives it a reason to, so a view
// change made out here has to tell it explicitly.
void touchEditor()
{
    if (g.gui) g.gui->markDirty();
}

void setStatus(const std::wstring& text)
{
    g.status = text;
    g.statusUntil = GetTickCount64() + 6000;
    if (g.hwnd) InvalidateRect(g.hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------------- geometry
void layout()
{
    const float s = g.scale;
    // a compact top bar: the cells and the caption buttons are all it holds now that the
    // mark and the wordmark are gone
    g.barH = (int)std::lround(36.0f * s);
    g.actH = (int)std::lround(48.0f * s);

    GdiResources& fonts = melscope::fonts(s);
    HDC dc = GetDC(nullptr);
    Graphics gfx(dc);
    gfx.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
    const float pad = 16.0f * s;

    // ---- app bar: one strip of cells, starting at the bar's padding
    const float x = pad;
    const float cellH = 24.0f * s;
    const float cellPad = 13.0f * s;
    float mx = x;
    // Settings is the editor's own panel button, moved up here so the editor keeps a
    // single row of content: it is a button, not a menu, and it is drawn as one.
    const float settingsW = textWidth(gfx, upper(L"Settings").c_str(), fonts.group.get()) + cellPad * 2.0f;
    // left to right: the app menu, the settings button, then File / Playback / View
    auto placeCell = [&](int index) {
        const float w =
            textWidth(gfx, upper(kMenuLabels[index]).c_str(), fonts.group.get()) + cellPad * 2.0f;
        g.menuCells[index] = RectF(mx, (float)g.barH * 0.5f - cellH * 0.5f, w, cellH);
        mx += w;
    };
    placeCell(kMenuMelScope);
    g.settingsCell = RectF(mx, (float)g.barH * 0.5f - cellH * 0.5f, settingsW, cellH);
    mx += settingsW;
    for (int i = 1; i < kMenuCount; ++i) placeCell(i);
    g.menuStrip = RectF(x, (float)g.barH * 0.5f - cellH * 0.5f, mx - x, cellH);

    // ---- window buttons: edge to edge, the full height of the bar and flush to the
    // top-right corner, the way a title bar's own buttons behave
    const float wbW = 46.0f * s, wbH = (float)g.barH;
    const float wbX = (float)g.width - wbW * 3.0f;
    for (int i = 0; i < 3; ++i)
        g.winButtons[i] = RectF(wbX + wbW * (float)i, 0.0f, wbW, wbH);

    const float statusLeft = g.menuStrip.GetRight() + 20.0f * s;
    const float statusRight = wbX - 16.0f * s;
    g.statusRect = RectF(statusLeft, 0.0f, std::max(20.0f, statusRight - statusLeft), (float)g.barH);

    // ---- action bar: play, stop, timeline, readout, loop, full range, volume
    const float abY = (float)(g.height - g.actH);
    const float btn = 28.0f * s;
    const float btnY = abY + ((float)g.actH - btn) * 0.5f;
    g.playBtn = RectF(pad, btnY, btn, btn);
    g.stopBtn = RectF(pad + btn + 6.0f * s, btnY, btn, btn);

    const float right = (float)g.width - pad;
    g.speakerBtn = RectF(right - btn, btnY, btn, btn);
    const float rangeW = textWidth(gfx, upper(L"Full range").c_str(), fonts.group.get()) + 24.0f * s;
    g.fullRangeBtn = RectF(g.speakerBtn.X - 6.0f * s - rangeW, abY + ((float)g.actH - 24.0f * s) * 0.5f,
                           rangeW, 24.0f * s);
    const float loopW = textWidth(gfx, upper(L"Loop").c_str(), fonts.group.get()) + 24.0f * s;
    g.loopBtn = RectF(g.fullRangeBtn.X - 10.0f * s - loopW, abY + ((float)g.actH - 24.0f * s) * 0.5f,
                      loopW, 24.0f * s);
    const float timeW = textWidth(gfx, L"00:00.0 / 00:00.0", fonts.value.get()) + 6.0f * s;
    g.timeText = RectF(g.loopBtn.X - 18.0f * s - timeW, abY, timeW, (float)g.actH);
    const float tlLeft = g.stopBtn.GetRight() + 18.0f * s;
    g.timeline = RectF(tlLeft, abY + (float)g.actH * 0.5f - 9.0f * s,
                       std::max(40.0f, g.timeText.X - 18.0f * s - tlLeft), 18.0f * s);

    ReleaseDC(nullptr, dc);
}

void ensureBuffer()
{
    if (g.width <= 0 || g.height <= 0) return;
    if (g.bufW == g.width && g.bufH == g.height && g.memDC) return;
    HDC screen = GetDC(g.hwnd);
    if (g.memDC) {
        if (g.oldBitmap) SelectObject(g.memDC, g.oldBitmap);
        g.oldBitmap = nullptr;
        DeleteDC(g.memDC);
        g.memDC = nullptr;
    }
    if (g.bitmap) {
        DeleteObject(g.bitmap);
        g.bitmap = nullptr;
    }
    g.memDC = CreateCompatibleDC(screen);
    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = g.width;
    bmi.bmiHeader.biHeight = -g.height; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    g.bitmap = CreateDIBSection(g.memDC, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (g.bitmap) g.oldBitmap = (HBITMAP)SelectObject(g.memDC, g.bitmap);
    g.pixels = bits;
    g.bufW = g.width;
    g.bufH = g.height;
    ReleaseDC(g.hwnd, screen);
}

// ------------------------------------------------------------------- chrome paint
void drawMark(Graphics& gfx, float x, float y, float size, ARGB fill, ARGB ink)
{
    SolidBrush box{ Color(fill) };
    gfx.FillRectangle(&box, x, y, size, size);
    Pen pen{ Color(ink), 1.0f };
    gfx.DrawRectangle(&pen, x + 0.5f, y + 0.5f, size - 1.0f, size - 1.0f);
    gfx.DrawLine(&pen, x, y + size * 0.5f, x + size, y + size * 0.5f);
    gfx.DrawLine(&pen, x + size * 0.5f, y, x + size * 0.5f, y + size);
}

void drawCaptionButtons(Graphics& gfx)
{
    for (int i = 0; i < 3; ++i) {
        const RectF r = g.winButtons[i];
        const bool hover = g.hoverWin == i;
        const bool close = i == 2;
        if (hover) {
            SolidBrush fill{ Color(close ? argb(0xC0, 0x2b, 0x2b) : kSurfaceMuted) };
            gfx.FillRectangle(&fill, r);
        }
        const ARGB ink = (hover && close) ? argb(0xff, 0xff, 0xff) : kInk;
        Pen pen{ Color(ink), 1.0f };
        const float cx = r.X + r.Width * 0.5f, cy = r.Y + r.Height * 0.5f;
        const float h = 4.0f * g.scale;
        if (i == 0) {
            gfx.DrawLine(&pen, cx - h, cy + 0.5f, cx + h, cy + 0.5f);
        } else if (i == 1) {
            gfx.DrawRectangle(&pen, cx - h + 0.5f, cy - h + 0.5f, h * 2.0f - 1.0f, h * 2.0f - 1.0f);
        } else {
            gfx.DrawLine(&pen, cx - h, cy - h, cx + h, cy + h);
            gfx.DrawLine(&pen, cx + h, cy - h, cx - h, cy + h);
        }
    }
}

// What the app bar says about the open file, most important first: the bar drops
// items from the end rather than cutting one in half.
std::vector<std::wstring> fileParts()
{
    std::vector<std::wstring> parts;
    OfflineSourcePtr audio = g.app.audioFile();
    if (!audio || audio->empty()) return parts;
    // Most useful first: what is open, how long, and what else is loaded. The
    // technical tail is what gets dropped when the bar is narrow.
    parts.push_back(baseName(audio->path));
    parts.push_back(durationText(audio->duration()));
    if (g.app.haveReferenceFile()) parts.push_back(L"+ reference");
    if (g.app.haveNoteFile()) parts.push_back(L"+" + std::to_wstring(g.app.noteFileCount()) + L" notes");
    wchar_t buf[96];
    std::swprintf(buf, 96, L"%.1f kHz", audio->sampleRate / 1000.0);
    parts.push_back(buf);
    std::swprintf(buf, 96, L"%d ch", audio->channels);
    parts.push_back(buf);
    if (!audio->format.empty()) parts.push_back(audio->format);
    return parts;
}

void drawAppBar(Graphics& gfx)
{
    GdiResources& fonts = melscope::fonts(g.scale);
    const float s = g.scale;

    SolidBrush paper{ Color(kBg) };
    gfx.FillRectangle(&paper, 0.0f, 0.0f, (float)g.width, (float)g.barH);
    {
        Pen rule{ Color(kBorder), 1.0f };
        gfx.DrawLine(&rule, 0.0f, (float)g.barH - 0.5f, (float)g.width, (float)g.barH - 0.5f);
    }

    // no mark and no wordmark: the bar is the controls and nothing else
    const float pad = 16.0f * s;
    (void)pad;

    // one bordered strip: Settings, then the menus
    {
        Pen frame{ Color(kInk), 1.0f };
        gfx.DrawRectangle(&frame, g.menuStrip.X + 0.5f, g.menuStrip.Y + 0.5f, g.menuStrip.Width - 1.0f,
                          g.menuStrip.Height - 1.0f);

        const bool panelOpen = g.gui && g.gui->panelOpen();
        {
            const RectF c = g.settingsCell;
            if (panelOpen || g.hoverSettings) {
                SolidBrush fill{ Color(panelOpen ? kMark : kSurfaceMuted) };
                gfx.FillRectangle(&fill, c.X + 1.0f, c.Y + 1.0f, c.Width - 2.0f, c.Height - 2.0f);
            }
            // On the mark the ink has to be the on-mark ink: `kInk` is near-white in the
            // dark theme and vanishes into the yellow.
            const ARGB cellInk = panelOpen ? kOnMark : kInk;
            if (panelOpen) {
                Pen edge{ Color(cellInk), 1.0f };
                gfx.DrawRectangle(&edge, c.X + 2.0f, c.Y + 2.0f, c.Width - 4.0f, c.Height - 4.0f);
            }
            drawText(gfx, upper(L"Settings").c_str(), c, fonts.group.get(), cellInk,
                     StringAlignmentCenter, StringAlignmentCenter);
            Pen div{ Color(kBorder), 1.0f };
            gfx.DrawLine(&div, c.X + c.Width + 0.5f, c.Y + 1.0f, c.X + c.Width + 0.5f, c.Y + c.Height - 1.0f);
        }

        for (int i = 0; i < kMenuCount; ++i) {
            const RectF c = g.menuCells[i];
            const bool open = g.openMenu == i;
            const bool hover = g.hoverMenu == i;
            if (open || hover) {
                SolidBrush fill{ Color(open ? kInk : kSurfaceMuted) };
                gfx.FillRectangle(&fill, c.X + 1.0f, c.Y + 1.0f, c.Width - 2.0f, c.Height - 2.0f);
            }
            if (i > 0) {
                Pen div{ Color(kBorder), 1.0f };
                gfx.DrawLine(&div, c.X + 0.5f, c.Y + 1.0f, c.X + 0.5f, c.Y + c.Height - 1.0f);
            }
            drawText(gfx, upper(kMenuLabels[i]).c_str(), c, fonts.group.get(), open ? kPaper : kInk,
                     StringAlignmentCenter, StringAlignmentCenter);
        }
    }

    // status: analysis progress first, then a transient message, then the file
    std::wstring text;
    ARGB ink = kMuted;
    if (g.app.analysing()) {
        const float frac = std::max(0.0f, g.app.analysisProgress());
        wchar_t buf[64];
        std::swprintf(buf, 64, L"Analysing  %d %%", (int)(frac * 100.0f + 0.5f));
        text = buf;
        ink = kText;
    } else if (!g.status.empty() && GetTickCount64() < g.statusUntil) {
        text = g.status;
        ink = kText;
    } else if (!g.app.offlineMessage().empty()) {
        text = g.app.offlineMessage();
        ink = argb(0xC0, 0x2b, 0x2b);
    } else {
        const std::vector<std::wstring> parts = fileParts();
        std::wstring built;
        for (size_t i = 0; i < parts.size(); ++i) {
            const std::wstring next = built.empty() ? parts[i] : built + L"  -  " + parts[i];
            if (textWidth(gfx, next, fonts.tiny.get()) > g.statusRect.Width) break;
            built = next;
        }
        // Even when the bar is too narrow for more than the name, the name wins: the
        // drawing trims it with an ellipsis.
        text = parts.empty() ? L"No file open  -  File > Open audio" : (built.empty() ? parts[0] : built);
    }
    drawText(gfx, text, g.statusRect, fonts.tiny.get(), ink, StringAlignmentFar, StringAlignmentCenter);

    drawCaptionButtons(gfx);
}

void drawTransportButton(Graphics& gfx, const RectF& r, TransportIndex kind, bool hover)
{
    const ARGB fill = hover ? kSurfaceMuted : kSurface;
    SolidBrush b{ Color(fill) };
    gfx.FillRectangle(&b, r);
    Pen edge{ Color(kInk), 1.0f };
    gfx.DrawRectangle(&edge, r.X + 0.5f, r.Y + 0.5f, r.Width - 1.0f, r.Height - 1.0f);

    // Material Symbols Sharp on the transport, FILL 1, 18 px (DESIGN.md ﾂｧ11)
    const float s = g.scale;
    const float size = std::floor(18.0f * s + 0.5f);
    const RectF glyph(r.X + (r.Width - size) * 0.5f, r.Y + (r.Height - size) * 0.5f, size, size);
    const char* path = (kind == kPlay) ? (g.player.playing() ? icons::kPause : icons::kPlayArrow)
                                       : icons::kStop;
    icons::draw(gfx, path, glyph, kInk);
}

void drawSpeakerIcon(Graphics& gfx, const RectF& r, bool hover)
{
    const float s = g.scale;
    const ARGB fill = hover ? kSurfaceMuted : kSurface;
    SolidBrush box{ Color(fill) };
    gfx.FillRectangle(&box, r);
    Pen edge{ Color(kInk), 1.0f };
    gfx.DrawRectangle(&edge, r.X + 0.5f, r.Y + 0.5f, r.Width - 1.0f, r.Height - 1.0f);

    // 18 px of glyph in a 28 px button, from Google's Material Symbols Sharp set
    const float size = std::floor(18.0f * s + 0.5f);
    const RectF glyph(r.X + (r.Width - size) * 0.5f, r.Y + (r.Height - size) * 0.5f, size, size);
    const bool muted = g.player.volume() <= 0.001f;
    icons::draw(gfx, muted ? icons::kVolumeOff : icons::kVolumeUp, glyph, kInk);
}

void drawActionBar(Graphics& gfx)
{
    GdiResources& fonts = melscope::fonts(g.scale);
    const float s = g.scale;
    const float abY = (float)(g.height - g.actH);

    SolidBrush paper{ Color(kBg) };
    gfx.FillRectangle(&paper, 0.0f, abY, (float)g.width, (float)g.actH);
    {
        Pen rule{ Color(kBorder), 1.0f };
        gfx.DrawLine(&rule, 0.0f, abY + 0.5f, (float)g.width, abY + 0.5f);
    }

    drawTransportButton(gfx, g.playBtn, kPlay, g.hoverTransport == kPlay);
    drawTransportButton(gfx, g.stopBtn, kStop, g.hoverTransport == kStop);

    // timeline: the whole file, the played part in ink, a knob at the playhead
    const double duration = std::max(0.001, g.app.duration());
    const double head = std::min(duration, std::max(0.0, g.player.position()));
    const float inner = g.timeline.Width;
    const float centreY = g.timeline.Y + g.timeline.Height * 0.5f;
    {
        SolidBrush track{ Color(kTrackBg) };
        gfx.FillRectangle(&track, g.timeline.X, centreY - 2.0f * s, inner, 4.0f * s);
        const float used = (float)(head / duration) * inner;
        SolidBrush fill{ Color(kInk) };
        gfx.FillRectangle(&fill, g.timeline.X, centreY - 2.0f * s, std::max(0.0f, used), 4.0f * s);
        Pen tick{ Color(kBorder), 1.0f };
        for (int i = 0; i <= 10; ++i) {
            const float tx = g.timeline.X + inner * (float)i / 10.0f;
            gfx.DrawLine(&tick, tx, centreY - 7.0f * s, tx, centreY + 7.0f * s);
        }
        const float knobW = 3.0f * s;
        const float knobX = g.timeline.X + used - knobW * 0.5f;
        SolidBrush knob{ Color(kAccent) }; // the playhead's colour, so the two read as one
        Pen edge{ Color(kInk), 1.0f };
        gfx.FillRectangle(&knob, knobX, centreY - 6.0f * s, knobW, 12.0f * s);
        gfx.DrawRectangle(&edge, knobX, centreY - 6.0f * s, knobW, 12.0f * s);
    }

    drawText(gfx, timecode(head) + L" / " + timecode(duration), g.timeText, fonts.value.get(), kText,
             StringAlignmentFar, StringAlignmentCenter);

    chromeButton(gfx, g.loopBtn, upper(L"Loop").c_str(), fonts.group.get(), g.hoverTransport == kLoop,
                 g.player.loop());
    chromeButton(gfx, g.fullRangeBtn, upper(L"Full range").c_str(), fonts.group.get(),
                 g.hoverTransport == kFullRange, false);
    drawSpeakerIcon(gfx, g.speakerBtn, g.hoverTransport == kSpeaker);
}

void applyDwmBorderColour(); // the window's one visible border, below

// ------------------------------------------------------------------ audio settings sheet
// A card over the whole window, the same furniture as the help sheet: title, rows, a foot
// button. It is the shell's own because the player is: the editor has no device to talk to.

struct AudioRow {
    RectF rect;
    int kind = 0;   // 0 = output device, 1 = buffer choice, 2 = close
    int index = 0;  // device index, or the buffer in ms
};

void audioSheetLayout(std::vector<AudioRow>& rows, RectF& card)
{
    const float s = g.scale;
    const float w = std::min((float)g.width - 80.0f * s, 560.0f * s);
    const float rowH = 30.0f * s;
    const float headH = 46.0f * s;
    const float footH = 52.0f * s;
    const int deviceCount = (int)g.audioDevices.size();
    const float h = headH + rowH * (float)(deviceCount + 3) + footH;
    card = RectF(((float)g.width - w) * 0.5f, std::max(12.0f * s, ((float)g.height - h) * 0.5f), w, h);

    rows.clear();
    float y = card.Y + headH;
    for (int i = 0; i < deviceCount; ++i) {
        rows.push_back(AudioRow{ RectF(card.X + 10.0f * s, y, w - 20.0f * s, rowH), 0, i });
        y += rowH;
    }
    // the buffer chips share one row
    const float chipW = (w - 20.0f * s - 3.0f * 6.0f * s) / 4.0f;
    for (int i = 0; i < 4; ++i) {
        rows.push_back(AudioRow{
            RectF(card.X + 10.0f * s + (chipW + 6.0f * s) * (float)i, y, chipW, rowH - 6.0f * s), 1,
            (int)(10 * std::pow(2.0f, (float)i)) });
    }
    rows.push_back(AudioRow{ RectF(card.X + w - 110.0f * s, card.Y + h - footH + 8.0f * s,
                                   96.0f * s, 28.0f * s), 2, 0 });
}

void refreshAudioDevices()
{
    g.audioDevices = melscope::Player::outputDevices();
    g.audioSel = -1;
    const std::wstring wantId = g.player.outputId();
    for (int i = 0; i < (int)g.audioDevices.size(); ++i) {
        if (!wantId.empty() && g.audioDevices[(size_t)i].id == wantId) g.audioSel = i;
        if (wantId.empty() && g.audioDevices[(size_t)i].isDefault) g.audioSel = i;
    }
}

void openAudioSheet()
{
    refreshAudioDevices();
    g.audioSheet = true;
    g.audioHover = -1;
    // The card is drawn by this window, and the editor child would cover it: a sheet is
    // modal, so the canvas steps aside behind the scrim until it closes.
    if (g.gui && g.gui->hwnd()) ShowWindow(g.gui->hwnd(), SW_HIDE);
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

void closeAudioSheet()
{
    g.audioSheet = false;
    if (g.gui && g.gui->hwnd()) {
        ShowWindow(g.gui->hwnd(), SW_SHOWNA);
        g.gui->markDirty();
        InvalidateRect(g.gui->hwnd(), nullptr, FALSE);
    }
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

// Switching devices means reopening the stream: keep the place and whether it was playing.
void applyAudioChoice(int deviceIndex, int bufferMs)
{
    const std::wstring id = (deviceIndex >= 0 && deviceIndex < (int)g.audioDevices.size())
                                ? g.audioDevices[(size_t)deviceIndex].id
                                : std::wstring();
    g.player.setOutput(id, bufferMs);
    const double was = g.player.position();
    const bool playing = g.player.playing();
    g.audioBufferMs = g.player.bufferMs();
    if (!g.app.haveAudioFile()) {
        // nothing open to switch: remember the choice for the next file
        g.audioStatus = L"Saved. It is used when a file opens.";
        InvalidateRect(g.hwnd, nullptr, FALSE);
        return;
    }
    g.player.closeDocument();
    std::wstring error;
    if (g.player.open(g.app.audioFile(), error)) {
        g.player.seek(was);
        if (playing) g.player.play();
        g.audioStatus = L"Playing through " + g.player.openedName();
    } else {
        g.audioStatus = L"Could not open that device: " + error;
    }
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

// The card, drawn with the same colours and rules as the rest of the chrome.
void drawAudioSheet(Graphics& gfx)
{
    const float s = g.scale;
    GdiResources& fonts = melscope::fonts(s);
    std::vector<AudioRow> rows;
    RectF card;
    audioSheetLayout(rows, card);

    // dim what is behind it, so the card reads as a sheet
    SolidBrush scrim{ Color(0x99, 0x0d, 0x0e, 0x1c) };
    gfx.FillRectangle(&scrim, 0.0f, 0.0f, (float)g.width, (float)g.height);

    SolidBrush paper{ Color(kSurface) };
    gfx.FillRectangle(&paper, card.X, card.Y, card.Width, card.Height);
    Pen edge{ Color(kBorder), 1.0f };
    gfx.DrawRectangle(&edge, card.X + 0.5f, card.Y + 0.5f, card.Width - 1.0f, card.Height - 1.0f);

    drawText(gfx, L"AUDIO SETTINGS", RectF(card.X + 16.0f * s, card.Y + 10.0f * s,
                                          card.Width - 32.0f * s, 24.0f * s),
             fonts.group.get(), kInk, StringAlignmentNear, StringAlignmentCenter);
    {
        Pen rule{ Color(kBorder), 1.0f };
        gfx.DrawLine(&rule, card.X + 1.0f, card.Y + 40.0f * s, card.X + card.Width - 1.0f,
                     card.Y + 40.0f * s);
    }

    for (const AudioRow& row : rows) {
        if (row.kind == 0) {
            const bool selected = row.index == g.audioSel;
            const bool hover = row.index == g.audioHover;
            if (selected || hover) {
                SolidBrush fill{ Color(selected ? kMark : kSurfaceMuted) };
                gfx.FillRectangle(&fill, row.rect.X, row.rect.Y + 1.0f, row.rect.Width,
                                  row.rect.Height - 2.0f);
            }
            const ARGB ink = selected ? kOnMark : kInk;
            const std::wstring& name = g.audioDevices[(size_t)row.index].name;
            drawText(gfx, name.c_str(),
                     RectF(row.rect.X + 6.0f * s, row.rect.Y, row.rect.Width - 12.0f * s,
                           row.rect.Height),
                     fonts.body.get(), ink, StringAlignmentNear, StringAlignmentCenter);
            if (g.audioDevices[(size_t)row.index].isDefault)
                drawText(gfx, L"system default",
                         RectF(row.rect.X, row.rect.Y, row.rect.Width - 6.0f * s, row.rect.Height),
                         fonts.group.get(), selected ? kOnMark : kMuted, StringAlignmentFar,
                         StringAlignmentCenter);
        } else if (row.kind == 1) {
            const bool selected = row.index == g.audioBufferMs;
            const bool hover = g.audioHover == (int)g.audioDevices.size() + (row.index == 40 ? 2
                                                                    : row.index == 80   ? 3
                                                                    : row.index == 20   ? 1
                                                                                        : 0);
            SolidBrush fill{ Color(selected ? kInk : (hover ? kSurfaceMuted : kBg)) };
            gfx.FillRectangle(&fill, row.rect.X, row.rect.Y, row.rect.Width, row.rect.Height);
            Pen box{ Color(kBorder), 1.0f };
            gfx.DrawRectangle(&box, row.rect.X + 0.5f, row.rect.Y + 0.5f, row.rect.Width - 1.0f,
                              row.rect.Height - 1.0f);
            wchar_t label[16];
            std::swprintf(label, 16, L"%d ms", row.index);
            drawText(gfx, label, row.rect, fonts.group.get(), selected ? kPaper : kInk,
                     StringAlignmentCenter, StringAlignmentCenter);
        } else {
            const bool hover = g.audioHover == (int)g.audioDevices.size() + 4;
            SolidBrush fill{ Color(hover ? kSurfaceMuted : kBg) };
            gfx.FillRectangle(&fill, row.rect.X, row.rect.Y, row.rect.Width, row.rect.Height);
            Pen box{ Color(kInk), 1.0f };
            gfx.DrawRectangle(&box, row.rect.X + 0.5f, row.rect.Y + 0.5f, row.rect.Width - 1.0f,
                              row.rect.Height - 1.0f);
            drawText(gfx, L"CLOSE", row.rect, fonts.group.get(), kInk, StringAlignmentCenter,
                     StringAlignmentCenter);
        }
    }

    // what the device actually opened, under the chips
    {
        wchar_t line[256];
        const std::wstring opened = g.player.openedName();
        if (opened.empty())
            std::swprintf(line, 256, L"no stream open yet - the choice applies to the next one");
        else
            std::swprintf(line, 256, L"%s - %.1f kHz - %d frames - %d ms buffer",
                          opened.c_str(), (double)g.player.openedRate() / 1000.0,
                          g.player.openedFrames(), g.player.openedBufferMs());
        drawText(gfx, line,
                 RectF(card.X + 16.0f * s, card.Y + card.Height - 78.0f * s,
                       card.Width - 32.0f * s, 20.0f * s),
                 fonts.group.get(), kMuted, StringAlignmentNear, StringAlignmentCenter);
        if (!g.audioStatus.empty())
            drawText(gfx, g.audioStatus.c_str(),
                     RectF(card.X + 16.0f * s, card.Y + card.Height - 60.0f * s,
                           card.Width - 32.0f * s, 20.0f * s),
                     fonts.group.get(), kInk, StringAlignmentNear, StringAlignmentCenter);
    }
}

bool audioSheetClick(int x, int y)
{
    std::vector<AudioRow> rows;
    RectF card;
    audioSheetLayout(rows, card);
    const bool insideCard = (float)x >= card.X && (float)x <= card.X + card.Width
                            && (float)y >= card.Y && (float)y <= card.Y + card.Height;
    if (!insideCard) {
        closeAudioSheet();
        return true;
    }
    for (const AudioRow& row : rows) {
        if ((float)x < row.rect.X || (float)x > row.rect.X + row.rect.Width || (float)y < row.rect.Y
            || (float)y > row.rect.Y + row.rect.Height)
            continue;
        if (row.kind == 0) {
            applyAudioChoice(row.index, g.audioBufferMs);
        } else if (row.kind == 1) {
            applyAudioChoice(g.audioSel, row.index);
        } else {
            closeAudioSheet();
        }
        return true;
    }
    return true;   // a click inside the card but not on a row is still the sheet's
}

void paintChrome()
{
    if (!g.memDC) return;
    // The palette is global to the process and the editor swaps it per theme; the
    // chrome around that editor has to be drawn with the same one.
    applyTheme(g.app.getInt(mel::pTheme));
    GdiResources& fonts = melscope::fonts(g.scale);
    fonts.ensure(g.scale);
    Graphics gfx(g.memDC);
    gfx.SetSmoothingMode(SmoothingModeAntiAlias);
    gfx.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
    gfx.SetPixelOffsetMode(PixelOffsetModeHalf);
    // Every pixel the parent owns is defined here, including the ones the editor child
    // does not cover while a resize is in flight. Leaving them painted once and never
    // again is what produced the stale border that disappeared when the mouse moved.
    SolidBrush bg{ Color(kBg) };
    gfx.FillRectangle(&bg, 0.0f, 0.0f, (float)g.width, (float)g.height);
    drawAppBar(gfx);
    drawActionBar(gfx);
    if (g.audioSheet) drawAudioSheet(gfx);
    // No frame line of its own: DWM draws the single 1 px border (applyDwmBorderColour),
    // so the edge is the same pixel around the bars and around the canvas.
    applyDwmBorderColour();
}

// ------------------------------------------------------------------ DPI and screen
// The window's own work area, in physical pixels: the one rectangle every size rule in
// this file is measured against.
RECT workAreaFor(HWND hwnd)
{
    MONITORINFO mi = { sizeof(mi) };
    const HMONITOR monitor = hwnd ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST)
                                  : MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
    if (GetMonitorInfoW(monitor, &mi)) return mi.rcWork;
    RECT r;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &r, 0);
    return r;
}

// Per-monitor v2 where the OS has it: without this the app is DPI-unaware, Windows
// bitmap-scales the whole window on a scaled display, and the maximise maths runs in
// virtual pixels -- the same code behaving differently on different screens.
void enableDpiAwareness()
{
    if (HMODULE user32 = GetModuleHandleW(L"user32.dll")) {
        using SetCtx = BOOL(WINAPI*)(void*);
        if (auto setCtx = (SetCtx)GetProcAddress(user32, "SetProcessDpiAwarenessContext")) {
            // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
            if (setCtx((void*)-4)) return;
        }
    }
    if (HMODULE shcore = LoadLibraryW(L"shcore.dll")) {
        using SetAwareness = HRESULT(WINAPI*)(int);
        if (auto setAwareness = (SetAwareness)GetProcAddress(shcore, "SetProcessDpiAwareness")) {
            if (SUCCEEDED(setAwareness(2 /* PROCESS_PER_MONITOR_DPI_AWARE */))) return;
        }
        FreeLibrary(shcore);
    }
    SetProcessDPIAware(); // the oldest form, still better than being scaled
}

// The monitor's scale at the window (falls back to the system DPI on older builds).
float dpiScaleFor(HWND hwnd)
{
    if (hwnd) {
        using GetDpi = UINT(WINAPI*)(HWND);
        if (HMODULE user32 = GetModuleHandleW(L"user32.dll"))
            if (auto getDpi = (GetDpi)GetProcAddress(user32, "GetDpiForWindow")) {
                const UINT dpi = getDpi(hwnd);
                if (dpi > 0) return (float)dpi / 96.0f;
            }
    }
    HDC screen = GetDC(nullptr);
    const float scale = (float)GetDeviceCaps(screen, LOGPIXELSY) / 96.0f;
    ReleaseDC(nullptr, screen);
    return scale > 0.1f ? scale : 1.0f;
}

// ------------------------------------------------------------------- file loading
void fitWindowToEditor();

// DWM's 1 px frame line, in the theme's rule colour: the window's one visible border.
void applyDwmBorderColour()
{
    static int applied = -1;
    const int theme = g.app.getInt(mel::pTheme);
    if (theme == applied) return;
    applied = theme;
    applyTheme(theme);
    if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll")) {
        using SetAttr = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
        if (auto setAttr = (SetAttr)GetProcAddress(dwm, "DwmSetWindowAttribute"))
            setAttr(g.hwnd, 34 /* DWMWA_BORDER_COLOR */, &kBorder, sizeof(kBorder));
    }
}

// The window's outer size for a wanted client size. Measured from this window rather than
// from AdjustWindowRectEx: the non-client area is custom (1 px, kept so DWM draws the drop
// shadow), so the standard frame metrics would over-add by the whole sizing border.
SIZE windowSizeForClient(int cw, int ch)
{
    RECT wr, cr;
    if (!g.hwnd || !GetWindowRect(g.hwnd, &wr) || !GetClientRect(g.hwnd, &cr))
        return SIZE{ cw, ch };
    const int fx = (int)((wr.right - wr.left) - cr.right);
    const int fy = (int)((wr.bottom - wr.top) - cr.bottom);
    return SIZE{ cw + std::max(0, fx), ch + std::max(0, fy) };
}

void openAudioDialog()
{
    wchar_t buf[MAX_PATH] = L"";
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = g.hwnd;
    ofn.lpstrFile = buf;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrFilter = L"Audio files\0*.wav;*.mp3;*.flac;*.m4a;*.aac;*.ogg;*.opus;*.wma;*.aif;*.aiff\0"
                      L"WAV (*.wav)\0*.wav\0All files\0*.*\0\0";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return;

    OfflineSource src;
    std::wstring error;
    if (!loadAudioFile(buf, src, error)) {
        setStatus(L"Open audio failed: " + error);
        return;
    }
    const std::wstring name = baseName(src.path);
    g.player.closeDocument();
    g.app.setAudioFile(std::move(src));
    std::wstring playError;
    g.player.open(g.app.audioFile(), playError);
    setStatus(playError.empty() ? (L"Opened " + name) : (L"Opened " + name + L" - playback: " + playError));
    SetWindowTextW(g.hwnd, (L"Mel Scope - " + name).c_str());
    if (g.gui) SetFocus(g.gui->hwnd());
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

void openReferenceDialog()
{
    wchar_t buf[MAX_PATH] = L"";
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = g.hwnd;
    ofn.lpstrFile = buf;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrFilter = L"Audio files\0*.wav;*.mp3;*.flac;*.m4a;*.aac;*.ogg;*.opus;*.wma;*.aif;*.aiff\0"
                      L"WAV (*.wav)\0*.wav\0All files\0*.*\0\0";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return;

    OfflineSource src;
    std::wstring error;
    if (!loadAudioFile(buf, src, error)) {
        setStatus(L"Open reference failed: " + error);
        return;
    }
    const std::wstring name = baseName(src.path);
    g.app.setReferenceFile(std::move(src));
    setStatus(L"Reference " + name);
}

void openMidiDialog()
{
    wchar_t buf[MAX_PATH] = L"";
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = g.hwnd;
    ofn.lpstrFile = buf;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrFilter = L"MIDI files\0*.mid;*.midi\0All files\0*.*\0\0";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return;

    std::vector<mel::MidiNote> notes;
    std::wstring error;
    if (!loadMidiFile(buf, notes, error)) {
        setStatus(L"Open MIDI failed: " + error);
        return;
    }
    const int count = (int)notes.size();
    g.app.setNoteFile(std::move(notes));
    setStatus(L"MIDI: " + std::to_wstring(count) + L" notes");
}

// The editor paints itself, so its picture is taken by asking it to print into a
// bitmap: the same pixels the window shows, with no screen capture involved.
// Why the last capture failed: the stage it reached and the GDI+ status. A bare
// GetLastError() after a GDI+ call reports an earlier call's code, which is how a save
// failure got reported as "access denied" when it was nothing of the kind.
std::wstring g_captureError;

bool captureEditor(const wchar_t* path)
{
    g_captureError.clear();
    if (!g.gui || !g.gui->hwnd()) {
        g_captureError = L"the editor window is not there";
        return false;
    }
    RECT rc;
    GetClientRect(g.gui->hwnd(), &rc);
    const int w = rc.right, h = rc.bottom;
    if (w <= 0 || h <= 0) return false;
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(mem, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib || !bits) {
        g_captureError = L"could not allocate the image buffer";
        if (dib) DeleteObject(dib);
        DeleteDC(mem);
        ReleaseDC(nullptr, screen);
        return false;
    }
    HGDIOBJ old = SelectObject(mem, dib);
    SendMessageW(g.gui->hwnd(), WM_PRINTCLIENT, (WPARAM)mem, PRF_CLIENT);
    bool ok = false;
    {
        Bitmap bmp(w, h, PixelFormat32bppRGB);
        Rect r(0, 0, w, h);
        BitmapData bd;
        const Status lockStatus = bmp.LockBits(&r, ImageLockModeWrite, PixelFormat32bppRGB, &bd);
        if (lockStatus != Ok) {
            wchar_t msg[128];
            std::swprintf(msg, 128, L"the image could not be locked (GDI+ %d)", (int)lockStatus);
            g_captureError = msg;
        }
        if (lockStatus == Ok) {
            for (int y = 0; y < h; ++y)
                std::memcpy((unsigned char*)bd.Scan0 + (size_t)y * (size_t)bd.Stride,
                            &((uint32_t*)bits)[(size_t)y * (size_t)w], sizeof(uint32_t) * (size_t)w);
            bmp.UnlockBits(&bd);
            CLSID png = {};
            CLSIDFromString(L"{557CF406-1A04-11D3-9A73-0000F81EF32E}", &png);
            SetLastError(0);
            const Status saveStatus = bmp.Save(path, &png, nullptr);
            ok = saveStatus == Ok;
            if (!ok) {
                wchar_t msg[192];
                std::swprintf(msg, 192, L"the PNG could not be written (GDI+ %d, Windows %lu)",
                              (int)saveStatus, (unsigned long)GetLastError());
                g_captureError = msg;
            }
        }
    }
    SelectObject(mem, old);
    DeleteObject(dib);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return ok;
}

// Shows the window at a known place and captures the desktop around it. The only way to
// see what is really on screen: the app's own buffer says nothing about DWM's frame, its
// shadow, or a client inset.
bool probeWindow(const std::wstring& path)
{
    ShowWindow(g.hwnd, SW_SHOWNOACTIVATE);
    if (g.probeMaximised) {
        ShowWindow(g.hwnd, SW_MAXIMIZE);
    } else {
        SetWindowPos(g.hwnd, HWND_TOP, 160, 120, 1000, 640, SWP_SHOWWINDOW | SWP_NOACTIVATE);
    }
    const ULONGLONG t0 = GetTickCount64();
    while (GetTickCount64() - t0 < 1400) {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        Sleep(5);
    }

    RECT wr, cr, ext;
    GetWindowRect(g.hwnd, &wr);
    GetClientRect(g.hwnd, &cr);
    ext = wr;
    if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll")) {
        using GetAttr = HRESULT(WINAPI*)(HWND, DWORD, LPVOID, DWORD);
        if (auto getAttr = (GetAttr)GetProcAddress(dwm, "DwmGetWindowAttribute")) {
            RECT e;
            if (SUCCEEDED(getAttr(g.hwnd, 9 /* DWMWA_EXTENDED_FRAME_BOUNDS */, &e, sizeof(e)))) ext = e;
        }
    }
    shellLog("window %ld,%ld..%ld,%ld  client %ldx%ld  extended %ld,%ld..%ld,%ld  zoomed %d  dpi %.2f",
             wr.left, wr.top, wr.right, wr.bottom, (long)(cr.right - cr.left),
             (long)(cr.bottom - cr.top), ext.left, ext.top, ext.right, ext.bottom, (int)IsZoomed(g.hwnd),
             (double)g.dpi);

    if (g.probeMaximised) {
        // the edge pixels: a 1 px line of the wrong colour is the whole question
        HDC dc = GetDC(nullptr);
        for (int i = 0; i < 4; ++i) {
            const COLORREF top = GetPixel(dc, 200 + i * 400, i);
            const COLORREF left = GetPixel(dc, i, 200 + i * 200);
            const COLORREF bottom = GetPixel(dc, 200 + i * 400, (int)(wr.bottom - 1 - i));
            const COLORREF right = GetPixel(dc, (int)(wr.right - 1 - i), 300 + i * 150);
            shellLog("edge %d: top %06lX left %06lX bottom %06lX right %06lX", i,
                     (unsigned long)top, (unsigned long)left, (unsigned long)bottom,
                     (unsigned long)right);
        }
        ReleaseDC(nullptr, dc);
    }
    const int margin = 48;
    const int w = (wr.right - wr.left) + margin * 2;
    const int h = (wr.bottom - wr.top) + margin * 2;
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    HBITMAP dib = CreateCompatibleBitmap(screen, w, h);
    HGDIOBJ old = SelectObject(mem, dib);
    BitBlt(mem, 0, 0, w, h, screen, wr.left - margin, wr.top - margin, SRCCOPY);

    bool ok = false;
    {
        Bitmap bmp(w, h, PixelFormat32bppRGB);
        Graphics gfx(&bmp);
        HDC dst = gfx.GetHDC();
        BitBlt(dst, 0, 0, w, h, mem, 0, 0, SRCCOPY);
        gfx.ReleaseHDC(dst);
        CLSID png = {};
        CLSIDFromString(L"{557CF406-1A04-11D3-9A73-0000F81EF32E}", &png);
        ok = bmp.Save(path.c_str(), &png, nullptr) == Ok;
    }
    SelectObject(mem, old);
    DeleteObject(dib);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return ok;
}

// A folder this process can write without elevation: the user's Pictures, else Documents,
// else the temp folder. Never the program directory -- that is what made saving depend on
// an elevated launch.
bool canWriteDirectory(const std::wstring& dir);   // defined below, used by the folder choice

// Is this process running with the administrator token? The answer decides what the save
// failure message offers.
bool isElevated()
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION elevation = {};
    DWORD size = sizeof(elevation);
    const bool ok = GetTokenInformation(token, TokenElevation, &elevation, size, &size) != FALSE
                    && elevation.TokenIsElevated != 0;
    CloseHandle(token);
    return ok;
}

// The app's own export folder: created by this process, owned by this user, always writable
// without elevation. This is where a save goes when the chosen folder refuses.
std::wstring appSaveDirectory()
{
    wchar_t* base = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &base))
        && base)
        dir = base;
    CoTaskMemFree(base);
    if (dir.empty()) {
        wchar_t tmp[MAX_PATH] = L"";
        if (GetTempPathW(MAX_PATH, tmp) > 0) dir = tmp;
    }
    if (dir.empty()) return std::wstring();
    dir += L"\\Mel Scope";
    CreateDirectoryW(dir.c_str(), nullptr);
    return canWriteDirectory(dir) ? dir : std::wstring();
}

std::wstring directoryOf(const std::wstring& path)
{
    const size_t cut = path.find_last_of(L'\\');
    return cut == std::wstring::npos ? std::wstring() : path.substr(0, cut);
}

std::wstring fileNameOf(const std::wstring& path)
{
    const size_t cut = path.find_last_of(L'\\');
    return cut == std::wstring::npos ? path : path.substr(cut + 1);
}

// Restart elevated: the only way to write into a folder the ordinary token cannot.
void restartAsAdministrator()
{
    wchar_t exe[MAX_PATH] = L"";
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    // everything after the executable on this process's command line
    const std::wstring full = GetCommandLineW();
    std::wstring args;
    const size_t end = full.find(L"\"", 1);
    if (!full.empty() && full[0] == L'\"' && end != std::wstring::npos && end + 1 < full.size())
        args = full.substr(end + 2);
    const HINSTANCE r = ShellExecuteW(nullptr, L"runas", exe, args.empty() ? nullptr : args.c_str(),
                                      nullptr, SW_SHOWNORMAL);
    if ((INT_PTR)r > 32) {
        PostMessageW(g.hwnd, WM_CLOSE, 0, 0);   // the elevated copy takes over
    } else {
        setStatus(L"Administrator launch was cancelled");
    }
}

bool canWriteDirectory(const std::wstring& dir)
{
    if (dir.empty()) return false;
    CreateDirectoryW(dir.c_str(), nullptr);   // a missing known folder is created here
    const DWORD attrs = GetFileAttributesW(dir.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) return false;
    // The only honest test, and it has to include the case that actually failed: REPLACING a
    // file that is already there. A folder can allow new names and refuse to overwrite.
    const std::wstring probe = dir + L"\\mel-scope-write-test.tmp";
    for (int pass = 0; pass < 2; ++pass) {
        const HANDLE f = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                     FILE_ATTRIBUTE_TEMPORARY, nullptr);
        if (f == INVALID_HANDLE_VALUE) return false;
        DWORD written = 0;
        if (!WriteFile(f, "x", 1, &written, nullptr)) {
            CloseHandle(f);
            DeleteFileW(probe.c_str());
            return false;
        }
        CloseHandle(f);
    }
    DeleteFileW(probe.c_str());
    // and a file nobody but another account can delete is exactly what was in the way
    return GetFileAttributesW(probe.c_str()) == INVALID_FILE_ATTRIBUTES;
}

// A folder this process can actually write: Pictures if it really exists, else Documents, else
// the temp folder. Never the program directory (that needed elevation), and never a shell
// library -- a known folder can be library-backed and have no filesystem path at all.
std::wstring userSaveDirectory()
{
    const KNOWNFOLDERID* const known[] = { &FOLDERID_Pictures, &FOLDERID_Documents };
    for (const KNOWNFOLDERID* id : known) {
        wchar_t* home = nullptr;
        std::wstring dir;
        if (SUCCEEDED(SHGetKnownFolderPath(*id, 0, nullptr, &home)) && home) dir = home;
        CoTaskMemFree(home);
        if (canWriteDirectory(dir)) return dir;
    }
    wchar_t tmp[MAX_PATH] = L"";
    if (GetTempPathW(MAX_PATH, tmp) > 0) {
        std::wstring dir = tmp;
        if (!dir.empty() && dir.back() == L'\\') dir.pop_back();
        // The probe is stricter than reality - a folder can refuse to overwrite a probe file and
        // still accept the picture - so the temp folder is used even when it does not pass.
        // Returning nothing left the save dialog with no folder at all.
        return dir;
    }
    return std::wstring();
}

// A folder refused the file. Say that it needs administrator rights, then offer the two ways
// out: the app's own folder (always writable), or a restart with the administrator token.
void explainSaveRefusal(const std::wstring& path)
{
    const std::wstring dir = directoryOf(path);
    const std::wstring own = appSaveDirectory();
    std::wstring text = L"Could not save to:\n" + (dir.empty() ? path : dir);
    text += L"\n\nThat folder needs administrator rights: this copy of Mel Scope is running as an "
            L"ordinary user, so Windows does not let it write there.";
    if (!own.empty()) {
        text += L"\n\nMel Scope has its own folder, which always works without administrator "
                L"rights:\n" + own;
        text += L"\n\nSave there instead?\n\n(No = restart Mel Scope as administrator, so the "
                L"folder you picked can be used.)";
    } else {
        text += L"\n\nRestart Mel Scope as administrator to use it.";
    }
    const int answer = MessageBoxW(g.hwnd, text.c_str(), L"Save image",
                                   own.empty() ? MB_OK | MB_ICONWARNING
                                               : MB_YESNOCANCEL | MB_ICONWARNING);
    if (!own.empty() && answer == IDYES) {
        const std::wstring target = own + L"\\" + fileNameOf(path);
        if (captureEditor(target.c_str())) {
            setStatus(L"Image saved to " + own);
            MessageBoxW(g.hwnd, (L"Saved to:\n" + target).c_str(), L"Save image",
                        MB_ICONINFORMATION);
        } else {
            MessageBoxW(g.hwnd, (L"That folder refused the file too.\n\n" + g_captureError).c_str(),
                        L"Save image", MB_ICONWARNING);
        }
        return;
    }
    if (!own.empty() && answer != IDNO) return;   // cancelled
    if (isElevated()) {
        MessageBoxW(g.hwnd,
                    L"The app is already running as administrator, so that folder is being "
                    L"refused for another reason -- it may be read-only, or the file may be open "
                    L"in another program.",
                    L"Save image", MB_ICONWARNING);
        return;
    }
    if (MessageBoxW(g.hwnd,
                    L"Restart Mel Scope as administrator now?\n\nThe window closes and reopens "
                    L"with the administrator token, and you can save into the folder you picked. "
                    L"Windows will ask for permission.",
                    L"Restart as administrator", MB_YESNO | MB_ICONQUESTION)
        == IDYES) {
        restartAsAdministrator();
    }
}

void saveImageDialog()
{
    // IFileSaveDialog, not GetSaveFileName: the legacy dialog can answer with a shell
    // namespace path ("C") instead of a filesystem one, and writing that fails as if the
    // folder were protected. A shell item's filesystem path is either real or an error.
    IFileSaveDialog* dialog = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&dialog));
    if (FAILED(hr) || !dialog) {
        MessageBoxW(g.hwnd, L"The save dialog could not be created.", L"Save image",
                    MB_ICONWARNING);
        return;
    }
    std::wstring path;
    {
        const COMDLG_FILTERSPEC types[] = { { L"PNG image", L"*.png" } };
        dialog->SetFileTypes(1, types);
        dialog->SetDefaultExtension(L"png");
        // the first free name in that folder: replacing an existing file is the one thing a
        // redirected folder may refuse, and it is never necessary for a fresh export
        {
            const std::wstring dir = userSaveDirectory();
            std::wstring name = L"mel-scope.png";
            for (int i = 2; i < 1000; ++i) {
                const std::wstring candidate = dir + L"\\" + name;
                if (GetFileAttributesW(candidate.c_str()) == INVALID_FILE_ATTRIBUTES) break;
                wchar_t next[64];
                std::swprintf(next, 64, L"mel-scope-%d.png", i);
                name = next;
            }
            dialog->SetFileName(name.c_str());
        }
        dialog->SetTitle(L"Save image");
        // start in the user's Pictures folder when the shell can give us an item for it
        IShellItem* folder = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(userSaveDirectory().c_str(), nullptr,
                                                 IID_PPV_ARGS(&folder)))
            && folder) {
            dialog->SetDefaultFolder(folder);
            dialog->SetFolder(folder);
            folder->Release();
        }
        if (SUCCEEDED(dialog->Show(g.hwnd))) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dialog->GetResult(&item)) && item) {
                wchar_t* out = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &out)) && out) {
                    path = out;
                    CoTaskMemFree(out);
                }
                item->Release();
            }
        }
    }
    dialog->Release();
    if (path.empty()) return;   // cancelled, or the shell had no filesystem path to give

    if (g.gui) {
        InvalidateRect(g.gui->hwnd(), nullptr, FALSE);
        UpdateWindow(g.gui->hwnd());
    }
    // pre-flight: never start a write into a folder this process cannot write, and never
    // replace a file it cannot replace
    const std::wstring target = directoryOf(path);
    if (!target.empty() && !canWriteDirectory(target)) {
        explainSaveRefusal(path);
        return;
    }
    if (captureEditor(path.c_str())) {
        setStatus(L"Image saved");
        return;
    }
    // every rung refused: name the folder and the reason, and point at administrator rights
    wchar_t msg[768];
    std::swprintf(msg, 768, L"Could not write\n%s\n\n%s\n\nThe file is %s.", path.c_str(),
                  g_captureError.empty() ? L"no reason was recorded" : g_captureError.c_str(),
                  GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES ? L"absent"
                                                                             : L"there, but empty");
    MessageBoxW(g.hwnd, msg, L"Save image", MB_ICONWARNING);
    setStatus(L"Could not write that image");
}

// ------------------------------------------------------------------ window layout
void fitWindowToEditor()
{
    if (!g.gui) return;
    int ew = g.app.editorWidth();
    int eh = g.app.editorHeight();
    if (ew <= 0 || eh <= 0) {
        ew = (int)std::lround(1180.0f * g.scale); // the design size at this scale
        eh = (int)std::lround(700.0f * g.scale);
    }
    // A remembered size from a bigger screen must not open off the edge of this one.
    const RECT work = workAreaFor(g.hwnd);
    const int maxW = (int)(work.right - work.left);
    const int maxH = (int)(work.bottom - work.top) - g.barH - g.actH;
    ew = std::min(ew, std::max(320, maxW));
    eh = std::min(eh, std::max(240, maxH));
    RECT wr;
    GetWindowRect(g.hwnd, &wr);
    // ew x eh is the editor's CLIENT size, so the window has to be that plus its frame
    const SIZE outer = windowSizeForClient(ew, eh + g.barH + g.actH);
    SetWindowPos(g.hwnd, nullptr, wr.left, wr.top, (int)outer.cx, (int)outer.cy,
                 SWP_NOZORDER | SWP_NOACTIVATE);
}

// ----------------------------------------------------------------------- commands
void togglePlay()
{
    if (!g.player.ready()) {
        std::wstring error;
        if (!g.player.open(g.app.audioFile(), error)) {
            setStatus(L"No playback: " + error);
            return;
        }
    }
    if (g.player.playing()) {
        g.player.pause();
    } else {
        if (g.player.position() >= g.app.duration() - 0.01) g.player.seek(0.0);
        g.player.play();
    }
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

void goTo(double t)
{
    t = std::max(0.0, std::min(g.app.duration(), t));
    g.player.seek(t);
    g.app.setPlayhead(t);
    g.app.followPlayhead();
    touchEditor();
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

void runCommand(int id)
{
    switch (id) {
    case kCmdOpenAudio: openAudioDialog(); break;
    case kCmdOpenReference: openReferenceDialog(); break;
    case kCmdOpenMidi: openMidiDialog(); break;
    case kCmdCloseReference:
        g.app.clearReferenceFile();
        setStatus(L"Reference closed");
        break;
    case kCmdCloseMidi:
        g.app.clearNoteFile();
        setStatus(L"MIDI notes closed");
        break;
    case kCmdSaveImage: saveImageDialog(); break;
    case kCmdExit: PostMessageW(g.hwnd, WM_CLOSE, 0, 0); break;
    case kCmdPlayPause: togglePlay(); break;
    case kCmdStop:
        g.player.stop();
        g.app.setPlayhead(0.0);
        g.app.setViewEnd(std::min(g.app.duration(), (double)g.app.get(mel::pSpan)));
        break;
    case kCmdLoop: g.player.setLoop(!g.player.loop()); break;
    case kCmdGoStart: goTo(0.0); break;
    case kCmdGoEnd: goTo(g.app.duration()); break;
    case kCmdFollow:
        g.followPlayhead = !g.followPlayhead;
        setStatus(g.followPlayhead ? L"Following the playhead" : L"The view stays where it is");
        break;
    case kCmdZoomFit: g.app.zoomToFit(); break;
    case kCmdFullRange:
        g.app.resetRange();
        g.app.applyIfNeeded();
        break;
    case kCmdHelp:
        if (g.gui) g.gui->showHelp(!g.gui->helpOpen());
        break;
    case kCmdRestartAdmin:
        if (isElevated()) {
            MessageBoxW(g.hwnd, L"Mel Scope is already running as administrator.", L"Mel Scope",
                        MB_ICONINFORMATION);
        } else if (MessageBoxW(g.hwnd,
                               L"Restart Mel Scope as administrator?\n\nUseful when a folder will "
                               L"not accept saved files. Windows will ask for permission.",
                               L"Restart as administrator", MB_YESNO | MB_ICONQUESTION)
                   == IDYES) {
            restartAsAdministrator();
        }
        break;
    case kCmdAudioSettings:
        if (g.audioSheet) closeAudioSheet();
        else openAudioSheet();
        break;
    case kCmdAbout: {
        std::wstring about = L"Mel Scope - offline mel spectrogram and harmonic tracer.\n\n"
                             L"0BSD. The editor is the same code the CLAP and VST3 builds run; "
                             L"this window adds the file inputs (audio, reference, MIDI) and the "
                             L"transport.\n\n";
        about += isElevated()
                     ? L"Running as administrator.\n"
                     : L"Running as an ordinary user. Folders that need administrator rights are "
                       L"refused when saving; the Mel Scope menu can restart the app with them.\n";
        about += L"\nAudio: Windows Media Foundation decodes MP3 / FLAC / M4A / OGG, WAV is read "
                 L"directly. Playback: WASAPI shared mode.";
        MessageBoxW(g.hwnd, about.c_str(), L"About Mel Scope", MB_OK | MB_ICONINFORMATION);
        break;
    }
    default: break;
    }
    touchEditor();
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

// --------------------------------------------------------------------- hit testing
// Settings is a cell in the same strip, but it is a button, not a menu: it toggles the
// editor's control panel.
bool hitSettingsCell(int x, int y)
{
    return (float)x >= g.settingsCell.X && (float)x <= g.settingsCell.GetRight()
           && (float)y >= g.settingsCell.Y && (float)y <= g.settingsCell.GetBottom();
}

int hitMenuCell(int x, int y)
{
    for (int i = 0; i < kMenuCount; ++i) {
        const RectF& c = g.menuCells[i];
        if ((float)x >= c.X && (float)x < c.X + c.Width && (float)y >= c.Y && (float)y < c.Y + c.Height)
            return i;
    }
    return -1;
}

int hitCaption(int x, int y)
{
    for (int i = 0; i < 3; ++i) {
        const RectF& r = g.winButtons[i];
        if ((float)x >= r.X && (float)x < r.X + r.Width && (float)y >= r.Y && (float)y < r.Y + r.Height)
            return i;
    }
    return -1;
}

// A menu bar that behaves like a window menu bar: the panel stays open while the
// pointer moves across the cells and switches to whichever cell it is over.
// TrackPopupMenu cannot do that -- it is modal and never reports pointer movement
// outside itself -- so the panel is an ordinary popup window here.

struct MenuEntry {
    int id = 0;
    std::wstring label;
    std::wstring accel;
    bool separator = false;
    bool checked = false;
    bool enabled = true;
};

std::vector<MenuEntry> g_menuItems;
int g_menuHover = -1;

// Motion. The panel fades and slides in over 240 ms on the site's enter curve; each
// row's highlight has its own alpha so the old row fades out while the new one fades in.
constexpr double kMenuOpenMs = 240.0;
constexpr double kMenuHoverMs = 150.0;
float g_menuOpenT = 1.0f;          // 0..1 of the opening animation
double g_menuOpenStart = 0.0;
double g_menuTickLast = 0.0;
std::vector<float> g_menuRowAlpha; // per row, 0..1 of the hover fill
int g_menuFinalX = 0, g_menuFinalY = 0;
int g_menuPanelW = 0, g_menuPanelH = 0;
bool g_menuAnimating = false;

// cubic-bezier(x1, y1, x2, y2) evaluated at x = t, the way CSS does it: solve for the
// curve parameter and return the curve's y.
float bezierEase(float t, float x1, float y1, float x2, float y2)
{
    if (t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return 1.0f;
    auto sample = [](float u, float a, float b) {
        const float v = 1.0f - u;
        return 3.0f * v * v * u * a + 3.0f * v * u * u * b + u * u * u;
    };
    float lo = 0.0f, hi = 1.0f, u = t;
    for (int i = 0; i < 24; ++i) {
        const float x = sample(u, x1, x2);
        if (std::fabs(x - t) < 1e-4f) break;
        if (x < t) lo = u;
        else hi = u;
        u = (lo + hi) * 0.5f;
    }
    return sample(u, y1, y2);
}

float menuShadowSize() { return 10.0f * g.scale; }

void paintMenuPopup(Graphics& gfx); // below: the panel's content

// The panel is composited offscreen into a 32-bit premultiplied bitmap whose background
// is transparent, so the shadow can be a real shadow and the corners can be empty.
struct MenuSurface {
    HDC dc = nullptr;
    HBITMAP dib = nullptr;
    HBITMAP old = nullptr;
    void* bits = nullptr;
    std::unique_ptr<Bitmap> bitmap;
    int w = 0, h = 0, stride = 0;
};
MenuSurface g_menuSurface;

void releaseMenuSurface()
{
    if (g_menuSurface.old && g_menuSurface.dc) SelectObject(g_menuSurface.dc, g_menuSurface.old);
    g_menuSurface.old = nullptr;
    g_menuSurface.bitmap.reset();
    if (g_menuSurface.dib) DeleteObject(g_menuSurface.dib);
    if (g_menuSurface.dc) DeleteDC(g_menuSurface.dc);
    g_menuSurface = MenuSurface();
}

bool ensureMenuSurface(int w, int h)
{
    if (w <= 0 || h <= 0) return false;
    if (g_menuSurface.bitmap && g_menuSurface.w == w && g_menuSurface.h == h) return true;
    releaseMenuSurface();

    HDC screen = GetDC(nullptr);
    g_menuSurface.dc = CreateCompatibleDC(screen);
    ReleaseDC(nullptr, screen);
    if (!g_menuSurface.dc) return false;

    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    g_menuSurface.dib = CreateDIBSection(g_menuSurface.dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!g_menuSurface.dib || !bits) {
        releaseMenuSurface();
        return false;
    }
    g_menuSurface.old = (HBITMAP)SelectObject(g_menuSurface.dc, g_menuSurface.dib);
    g_menuSurface.bits = bits;
    g_menuSurface.w = w;
    g_menuSurface.h = h;
    // a Bitmap sharing the DIB's memory: GDI+ then draws with real alpha into it, and the
    // same memory is what UpdateLayeredWindow takes
    g_menuSurface.stride = w * 4;
    g_menuSurface.bitmap.reset(new Bitmap(w, h, g_menuSurface.stride, PixelFormat32bppPARGB,
                                          (BYTE*)bits));
    if (g_menuSurface.bitmap->GetLastStatus() != Ok) {
        releaseMenuSurface();
        return false;
    }
    return true;
}

// Recomposites and pushes the panel: pixels, position and opacity in one atomic call.
void updateMenuWindow()
{
    if (!g.menuWindow || g_menuPanelW <= 0 || g_menuPanelH <= 0) return;
    const int shadow = (int)std::lround(menuShadowSize());
    const int w = g_menuPanelW + shadow;
    const int h = g_menuPanelH + shadow;
    if (!ensureMenuSurface(w, h)) {
        shellLog("menu surface FAILED %dx%d (panel %dx%d)", w, h, g_menuPanelW, g_menuPanelH);
        return;
    }

    {
        Graphics gfx(g_menuSurface.bitmap.get());
        gfx.SetSmoothingMode(SmoothingModeAntiAlias);
        gfx.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
        gfx.SetPixelOffsetMode(PixelOffsetModeHalf);
        gfx.Clear(Color(0, 0, 0, 0)); // transparent, not black
        paintMenuPopup(gfx);
    }

    const float e = (g_menuOpenT >= 1.0f) ? 1.0f : bezierEase(g_menuOpenT, 0.2f, 0.7f, 0.3f, 1.0f);
    const BYTE alpha = (BYTE)std::min(255, std::max(0, (int)std::lround(255.0f * (0.15f + 0.85f * e))));
    const int dy = (int)std::lround((1.0f - e) * 8.0f * g.scale);
    POINT dst = { g_menuFinalX, g_menuFinalY - dy };
    SIZE size = { w, h };
    POINT src = { 0, 0 };
    BLENDFUNCTION blend = { AC_SRC_OVER, 0, alpha, AC_SRC_ALPHA };
    UpdateLayeredWindow(g.menuWindow, nullptr, &dst, &size, g_menuSurface.dc, &src, 0, &blend,
                        ULW_ALPHA);
}
// The release of the press that opened the panel is not a click away from it: the
// popup holds the capture, so that UP arrives outside its own rect.
bool g_menuSwallowUp = false;

std::vector<MenuEntry> buildMenuEntries(int which)
{
    std::vector<MenuEntry> items;
    const bool haveAudio = g.app.haveAudioFile();
    auto add = [&](int id, const wchar_t* label, const wchar_t* accel = L"", bool enabled = true,
                   bool checked = false) {
        MenuEntry e;
        e.id = id;
        e.label = label;
        e.accel = accel;
        e.enabled = enabled;
        e.checked = checked;
        items.push_back(e);
    };
    auto separator = [&]() {
        MenuEntry e;
        e.separator = true;
        items.push_back(e);
    };

    if (which == kMenuFile) {
        add(kCmdOpenAudio, L"Open audio...", L"Ctrl+O");
        add(kCmdOpenReference, L"Open reference...", L"Ctrl+R");
        add(kCmdOpenMidi, L"Open MIDI...", L"Ctrl+M");
        separator();
        add(kCmdCloseReference, L"Close reference", L"", g.app.haveReferenceFile());
        add(kCmdCloseMidi, L"Close MIDI notes", L"", g.app.haveNoteFile());
        separator();
        add(kCmdSaveImage, L"Save image as PNG...", L"Ctrl+S", haveAudio);
        separator();
        add(kCmdExit, L"Exit", L"Alt+F4");
    } else if (which == kMenuPlayback) {
        add(kCmdPlayPause, g.player.playing() ? L"Pause" : L"Play", L"Space");
        add(kCmdStop, L"Stop", L"", haveAudio);
        add(kCmdLoop, L"Loop", L"", true, g.player.loop());
        separator();
        add(kCmdGoStart, L"Go to start", L"Home", haveAudio);
        add(kCmdGoEnd, L"Go to end", L"End", haveAudio);
        separator();
        add(kCmdFollow, L"Follow the playhead", L"", true, g.followPlayhead);
        separator();
        add(kCmdAudioSettings, L"Audio settings...", L"Ctrl+,");
        add(kCmdRestartAdmin, L"Restart as administrator", L"", !isElevated());
        add(kCmdAbout, L"About Mel Scope", L"");
    } else if (which == kMenuView) {
        add(kCmdZoomFit, L"Zoom to fit the file", L"F", haveAudio);
        add(kCmdFullRange, L"Full range", L"Ctrl+F");
        separator();
        add(kCmdHelp, L"Help sheet", L"F1");
    } else {
        add(kCmdHelp, L"Help sheet", L"F1");
        separator();
        add(kCmdAbout, L"About Mel Scope");
    }
    return items;
}

void menuRowMetrics(float& rowH, float& padY, float& padX)
{
    const float s = g.scale;
    rowH = 25.0f * s;
    padY = 6.0f * s;
    padX = 14.0f * s;
}

int menuRowAt(int y)
{
    float rowH = 0, padY = 0, padX = 0;
    menuRowMetrics(rowH, padY, padX);
    (void)padX;
    const int row = (int)std::floor(((float)y - padY) / rowH);
    if (row < 0 || row >= (int)g_menuItems.size()) return -1;
    return row;
}

// The panel's own size; the window is this plus the shadow offset.
void menuSize(int& w, int& h)
{
    GdiResources& fonts = melscope::fonts(g.scale);
    HDC dc = GetDC(nullptr);
    Graphics gfx(dc);
    gfx.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
    float rowH = 0, padY = 0, padX = 0;
    menuRowMetrics(rowH, padY, padX);
    float labelW = 0, accelW = 0;
    for (const auto& e : g_menuItems) {
        if (e.separator) continue;
        labelW = std::max(labelW, textWidth(gfx, e.label, fonts.body.get()));
        accelW = std::max(accelW, textWidth(gfx, e.accel, fonts.tiny.get()));
    }
    ReleaseDC(nullptr, dc);
    // the check column on the left, the label, then the shortcut on the right
    w = (int)std::ceil(padX * 2.0f + 18.0f * g.scale + labelW
                       + (accelW > 0.0f ? 34.0f * g.scale + accelW : 0.0f));
    h = (int)std::ceil(padY * 2.0f + rowH * (float)g_menuItems.size());
    w = std::max(w, (int)std::lround(170.0f * g.scale));
}

void paintMenuPopup(Graphics& gfx)
{
    GdiResources& fonts = melscope::fonts(g.scale);
    const float s = g.scale;
    float rowH = 0, padY = 0, padX = 0;
    menuRowMetrics(rowH, padY, padX);

    int w = 0, h = 0;
    menuSize(w, h);
    // the popover's only elevation: a hard 10px offset in ink at 12 % (--shadow-pop)
    const float shadow = menuShadowSize();
    SolidBrush shadowBrush{ Color(kShadow) };
    gfx.FillRectangle(&shadowBrush, shadow, shadow, (float)w, (float)h);
    SolidBrush face{ Color(kSurface) };
    gfx.FillRectangle(&face, 0.0f, 0.0f, (float)w, (float)h);
    Pen edge{ Color(kInk), 1.0f };
    gfx.DrawRectangle(&edge, 0.5f, 0.5f, (float)w - 1.0f, (float)h - 1.0f);

    float y = padY;
    for (size_t i = 0; i < g_menuItems.size(); ++i) {
        const MenuEntry& e = g_menuItems[i];
        if (e.separator) {
            // one row tall with a hairline through the middle: the row maths stays even
            Pen rule{ Color(kBorder), 1.0f };
            const float ly = y + rowH * 0.5f;
            gfx.DrawLine(&rule, padX * 0.5f, ly, (float)w - padX * 0.5f, ly);
            y += rowH;
            continue;
        }
        const float hot = e.enabled && i < g_menuRowAlpha.size() ? g_menuRowAlpha[i] : 0.0f;
        if (hot > 0.002f) {
            // the row fill is the muted surface at the animation's alpha
            const ARGB base = kSurfaceMuted;
            const int a = (int)std::lround((float)((base >> 24) & 0xFF) * hot);
            SolidBrush fill{ Color((ARGB)a << 24 | (base & 0x00FFFFFFu)) };
            gfx.FillRectangle(&fill, 2.0f * s, y, (float)w - 4.0f * s, rowH);
        }
        const ARGB ink = e.enabled ? kText : kDisabled;
        if (e.checked) {
            const float size = 14.0f * s;
            const RectF box(padX * 0.5f + 2.0f * s, y + (rowH - size) * 0.5f, size, size);
            icons::draw(gfx, icons::kCheck, box, ink);
        }
        drawText(gfx, e.label, RectF(padX + 16.0f * s, y, (float)w - padX * 2.0f - 16.0f * s, rowH),
                 fonts.body.get(), ink, StringAlignmentNear, StringAlignmentCenter);
        if (!e.accel.empty()) {
            drawText(gfx, e.accel, RectF(padX, y, (float)w - padX * 2.0f, rowH), fonts.tiny.get(),
                     e.enabled ? kMuted : kDisabled, StringAlignmentFar, StringAlignmentCenter);
        }
        y += rowH;
    }
}

void closeMenuPopup();
void openMenuAt(int which, bool fromPress = false);
void hoverMenuFromScreen(int sx, int sy);
void clickMenuFromScreen(int sx, int sy);

// Advances the two animations and returns true while anything is still moving.
bool menuTick(HWND hwnd, double nowMs)
{
    const double dt = std::max(0.0, nowMs - g_menuTickLast);
    g_menuTickLast = nowMs;
    bool moved = false;

    if (g_menuOpenT < 1.0f) {
        const float t = (float)std::min(1.0, (nowMs - g_menuOpenStart) / kMenuOpenMs);
        const bool wasOpen = g_menuOpenT >= 1.0f;
        g_menuOpenT = t;
        if (!wasOpen) moved = true; // the position and opacity are applied with the pixels
    }

    if (!g_menuRowAlpha.empty()) {
        // exponential smoothing with a time constant, so the fade takes the same 150 ms
        // whatever the tick rate is (a plain dt/duration step undershoots: it would need
        // half a second to look finished)
        const float step = (float)(1.0 - std::exp(-dt / (kMenuHoverMs / 4.6)));
        for (size_t i = 0; i < g_menuRowAlpha.size(); ++i) {
            const float target = ((int)i == g_menuHover && g_menuItems[i].enabled) ? 1.0f : 0.0f;
            const float a = g_menuRowAlpha[i];
            if (std::fabs(a - target) < 0.004f) {
                g_menuRowAlpha[i] = target;
                continue;
            }
            // ease out the rest of the way, so a fast pass over the rows still reads
            g_menuRowAlpha[i] = a + (target - a) * step;
            moved = true;
        }
    }
    return moved;
}

LRESULT CALLBACK menuProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_TIMER:
        if (menuTick(hwnd, (double)GetTickCount64())) {
            updateMenuWindow();
        } else {
            KillTimer(hwnd, 1);
            g_menuAnimating = false;
        }
        return 0;
    case WM_NCPAINT:
        // The client is the whole window (see WM_NCCALCSIZE), so any frame Windows wants
        // to paint would land on top of it as a stray band.
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        // nothing is painted to the window itself: the pixels arrive via
        // UpdateLayeredWindow, and a stray WM_PAINT must not draw over them
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        const int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        POINT pt = { x, y };
        ClientToScreen(hwnd, &pt);
        RECT rc;
        GetClientRect(hwnd, &rc);
        const bool inside = x >= 0 && y >= 0 && x < rc.right && y < rc.bottom;
        const int row = inside ? menuRowAt(y) : -1;
        if (row != g_menuHover) {
            g_menuHover = row;
            if (!g_menuAnimating) {
                g_menuAnimating = true;
                g_menuTickLast = (double)GetTickCount64();
                SetTimer(hwnd, 1, 15, nullptr);
            }
        }
        hoverMenuFromScreen(pt.x, pt.y);
        return 0;
    }
    case WM_LBUTTONUP: {
        const int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        RECT rc;
        GetClientRect(hwnd, &rc);
        POINT pt = { x, y };
        ClientToScreen(hwnd, &pt);
        if (x < 0 || y < 0 || x >= rc.right || y >= rc.bottom) {
            // the first release after opening belongs to the click that opened the panel
            if (g_menuSwallowUp) {
                g_menuSwallowUp = false;
                return 0;
            }
            clickMenuFromScreen(pt.x, pt.y);
            return 0;
        }
        const int row = menuRowAt(y);
        if (row >= 0) {
            const MenuEntry e = g_menuItems[(size_t)row];
            if (!e.separator && e.enabled) {
                closeMenuPopup();
                runCommand(e.id);
            }
        }
        return 0;
    }
    case WM_RBUTTONUP:
        closeMenuPopup();
        return 0;
    case WM_MOUSEWHEEL:
        return 0;
    case WM_KEYDOWN:
        switch (wp) {
        case VK_ESCAPE:
            closeMenuPopup();
            return 0;
        case VK_UP:
        case VK_DOWN: {
            const int dir = (wp == VK_DOWN) ? 1 : -1;
            int row = g_menuHover;
            for (int guard = 0; guard < (int)g_menuItems.size(); ++guard) {
                row += dir;
                if (row < 0) row = (int)g_menuItems.size() - 1;
                if (row >= (int)g_menuItems.size()) row = 0;
                if (!g_menuItems[(size_t)row].separator && g_menuItems[(size_t)row].enabled) break;
            }
            g_menuHover = row;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case VK_RETURN:
            if (g_menuHover >= 0 && g_menuHover < (int)g_menuItems.size()) {
                const MenuEntry e = g_menuItems[(size_t)g_menuHover];
                if (!e.separator && e.enabled) {
                    closeMenuPopup();
                    runCommand(e.id);
                }
            }
            return 0;
        case VK_LEFT:
        case VK_RIGHT: {
            const int dir = (wp == VK_RIGHT) ? 1 : -1;
            const int which = (g.openMenu + dir + kMenuCount) % kMenuCount;
            closeMenuPopup();
            openMenuAt(which);
            return 0;
        }
        default:
            break;
        }
        // everything else belongs to the window: its shortcuts also move this menu bar
        PostMessageW(g.hwnd, msg, wp, lp);
        return 0;
    case WM_MOUSEACTIVATE:
        // Never take the activation away from the window: the caption, the keyboard and
        // the transport must keep working while a menu is open.
        return MA_NOACTIVATE;
    case WM_ACTIVATE:
        // The panel is shown without activating (a menu bar does not take the caption
        // away from its window), so WA_INACTIVE here means another application took
        // over. Any other activation churn while it opens is not a reason to close it.
        if (LOWORD(wp) == WA_INACTIVE) {
            const HWND foreground = GetForegroundWindow();
            if (foreground && (foreground == g.hwnd || foreground == g.menuWindow)) return 0;
            closeMenuPopup();
        }
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void createMenuPopup(HINSTANCE inst)
{
    static bool registered = false;
    if (registered) return;
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = menuProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"MelScopeMenuPopup";
    RegisterClassExW(&wc);
    registered = true;

    // the window itself is made once and then only ever moved and shown
    // layered: a plain window cannot blend with the canvas behind it, so the opening
    // fade would have nothing to fade into
    g.menuWindow = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED,
                                   L"MelScopeMenuPopup", L"Menu", WS_POPUP, 0, 0, 10, 10, g.hwnd,
                                   nullptr, inst, nullptr);
}

void closeMenuPopup()
{
    if (g.menuWindow) {
        KillTimer(g.menuWindow, 1);
        ShowWindow(g.menuWindow, SW_HIDE);
        if (GetCapture() == g.menuWindow) ReleaseCapture();
    }
    g_menuAnimating = false;
    g_menuOpenT = 1.0f;
    releaseMenuSurface();
    g.openMenu = -1;
    g.hoverMenu = -1;
    g_menuHover = -1;
    g_menuSwallowUp = false;
    g_menuItems.clear();
    if (g.hwnd) InvalidateRect(g.hwnd, nullptr, FALSE);
}

void openMenuAt(int which, bool fromPress)
{
    if (which < 0 || which >= kMenuCount || !g.menuWindow) return;
    closeMenuPopup();
    g_menuSwallowUp = fromPress;

    g_menuItems = buildMenuEntries(which);
    if (g_menuItems.empty()) return;

    int w = 0, h = 0;
    menuSize(w, h);
    const RectF cell = g.menuCells[which];
    POINT pt = { (LONG)cell.X, (LONG)(cell.Y + cell.Height + 2.0f) };
    ClientToScreen(g.hwnd, &pt);
    MONITORINFO mi = { sizeof(mi) };
    if (GetMonitorInfoW(MonitorFromWindow(g.hwnd, MONITOR_DEFAULTTONEAREST), &mi)) {
        if (pt.x + w > mi.rcWork.right) pt.x = mi.rcWork.right - w;
        if (pt.x < mi.rcWork.left) pt.x = mi.rcWork.left;
        if (pt.y + h > mi.rcWork.bottom) pt.y = mi.rcWork.bottom - h;
    }
    g_menuHover = -1;
    g.openMenu = which;

    // the window carries the panel plus the shadow it casts
    const int shadow = (int)std::lround(menuShadowSize());
    g_menuPanelW = w;
    g_menuPanelH = h;
    g_menuFinalX = pt.x;
    g_menuFinalY = pt.y;
    g_menuRowAlpha.assign(g_menuItems.size(), 0.0f);

    // opening: start at the site's 0.15 opacity, a few pixels high, and settle. The
    // first update places the window as well as filling it.
    g_menuOpenT = 0.0f;
    g_menuOpenStart = (double)GetTickCount64();
    g_menuTickLast = g_menuOpenStart;
    ShowWindow(g.menuWindow, SW_SHOWNOACTIVATE);
    updateMenuWindow();
    if (!g_menuAnimating) {
        g_menuAnimating = true;
        SetTimer(g.menuWindow, 1, 15, nullptr);
    }
    SetCapture(g.menuWindow);
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

// The pointer moved: if it is over a menu cell, the open panel follows it there. This is
// the whole point of the popup being ours rather than TrackPopupMenu's.
void hoverMenuFromScreen(int sx, int sy)
{
    if (g.openMenu < 0) return;
    POINT pt = { sx, sy };
    ScreenToClient(g.hwnd, &pt);
    const int cell = hitMenuCell(pt.x, pt.y);
    if (cell >= 0 && cell != g.openMenu) {
        openMenuAt(cell);
        return;
    }
    const int hover = (cell >= 0) ? cell : -1;
    if (hover != g.hoverMenu) {
        g.hoverMenu = hover;
        InvalidateRect(g.hwnd, nullptr, FALSE);
    }
}

// A click outside the panel: on a cell it switches (or closes that cell's menu), on
// Settings it toggles the panel, anywhere else it just dismisses.
void clickMenuFromScreen(int sx, int sy)
{
    POINT pt = { sx, sy };
    ScreenToClient(g.hwnd, &pt);
    const int cell = hitMenuCell(pt.x, pt.y);
    if (cell >= 0) {
        const bool same = (cell == g.openMenu);
        closeMenuPopup();
        if (!same) openMenuAt(cell);
        return;
    }
    if (hitSettingsCell(pt.x, pt.y)) {
        closeMenuPopup();
        if (g.gui) g.gui->openPanel(!g.gui->panelOpen());
        InvalidateRect(g.hwnd, nullptr, FALSE);
        return;
    }
    closeMenuPopup();
}

int hitTransport(int x, int y)
{
    const auto in = [&](const RectF& r) {
        return (float)x >= r.X - 2.0f && (float)x <= r.X + r.Width + 2.0f && (float)y >= r.Y - 2.0f
               && (float)y <= r.Y + r.Height + 2.0f;
    };
    if (in(g.playBtn)) return kPlay;
    if (in(g.stopBtn)) return kStop;
    if (in(g.loopBtn)) return kLoop;
    if (in(g.fullRangeBtn)) return kFullRange;
    if (in(g.speakerBtn)) return kSpeaker;
    return -1;
}

void seekFromX(int x)
{
    const double duration = std::max(0.001, g.app.duration());
    const float frac = mel::clampf(((float)x - g.timeline.X) / std::max(1.0f, g.timeline.Width), 0.0f, 1.0f);
    const double t = (double)frac * duration;
    g.player.seek(t);
    g.app.setPlayhead(t);
    g.app.followPlayhead();
    touchEditor();
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

// ------------------------------------------------------------------ volume popup
// The action bar only has room for a speaker button, so the slider itself lives in a
// popup beside it and is four times as long as the old inline one.
RectF volumeTrack()
{
    const float s = g.scale;
    const float pad = 16.0f * s;
    const float w = (float)std::lround(260.0f * s);
    return RectF(pad, 46.0f * s, w - pad * 2.0f, 6.0f * s);
}

void hideVolumePopup()
{
    if (g.volumePopup) ShowWindow(g.volumePopup, SW_HIDE);
    g.volumePopupOpen = false;
    g.draggingVolume = false;
    if (g.speakerBtn.Width > 0.0f) InvalidateRect(g.hwnd, nullptr, FALSE);
}

void setVolumeFromMouse(int clientX)
{
    const RectF track = volumeTrack();
    const float frac = mel::clampf(((float)clientX - track.X) / std::max(1.0f, track.Width), 0.0f, 1.0f);
    g.player.setVolume(frac);
    if (g.volumePopup) InvalidateRect(g.volumePopup, nullptr, FALSE);
    if (g.hwnd) InvalidateRect(g.hwnd, nullptr, FALSE);
}

// The popup's face, drawn from one place so a screenshot can include it.
void paintVolumePopup(Graphics& gfx, float width, float height)
{
    const float s = g.scale;
    GdiResources& fonts = melscope::fonts(s);
    gfx.SetSmoothingMode(SmoothingModeAntiAlias);
    gfx.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
    gfx.SetPixelOffsetMode(PixelOffsetModeHalf);
    SolidBrush face{ Color(kSurface) };
    gfx.FillRectangle(&face, 0.0f, 0.0f, width, height);
    Pen edge{ Color(kInk), 1.0f };
    gfx.DrawRectangle(&edge, 0.5f, 0.5f, width - 1.0f, height - 1.0f);

    const RectF track = volumeTrack();
    drawText(gfx, upper(L"Volume").c_str(), RectF(16.0f * s, 10.0f * s, 130.0f * s, 18.0f * s),
             fonts.group.get(), kMuted, StringAlignmentNear, StringAlignmentCenter);
    wchar_t buf[32];
    std::swprintf(buf, 32, L"%d %%", (int)(g.player.volume() * 100.0f + 0.5f));
    drawText(gfx, buf, RectF(width - 110.0f * s, 10.0f * s, 94.0f * s, 18.0f * s), fonts.value.get(),
             kText, StringAlignmentFar, StringAlignmentCenter);

    SolidBrush back{ Color(kTrackBg) };
    gfx.FillRectangle(&back, track.X, track.Y, track.Width, track.Height);
    SolidBrush fill{ Color(kInk) };
    gfx.FillRectangle(&fill, track.X, track.Y, track.Width * g.player.volume(), track.Height);
    // a tick every ten percent, so a level can be found again
    Pen tick{ Color(kBorder), 1.0f };
    for (int i = 0; i <= 10; ++i) {
        const float tx = track.X + track.Width * (float)i / 10.0f;
        gfx.DrawLine(&tick, tx, track.Y - 3.0f * s, tx, track.Y + track.Height + 3.0f * s);
    }
    const float knobW = 4.0f * s;
    const float knobX = track.X + track.Width * g.player.volume() - knobW * 0.5f;
    SolidBrush knob{ Color(kMark) };
    gfx.FillRectangle(&knob, knobX, track.Y - 6.0f * s, knobW, 18.0f * s);
    gfx.DrawRectangle(&edge, knobX, track.Y - 6.0f * s, knobW, 18.0f * s);
}

LRESULT CALLBACK volumeProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        const int pw = (int)rc.right, ph = (int)rc.bottom;
        if (pw > 0 && ph > 0) {
            // double buffered: GDI+ onto the window DC meant every repaint flashed the
            // half-drawn panel for a frame while the slider was being dragged
            HDC mem = CreateCompatibleDC(dc);
            HBITMAP back = CreateCompatibleBitmap(dc, pw, ph);
            if (mem && back) {
                HGDIOBJ old = SelectObject(mem, back);
                {
                    Graphics gfx(mem);
                    gfx.SetSmoothingMode(SmoothingModeAntiAlias);
                    gfx.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
                    gfx.SetPixelOffsetMode(PixelOffsetModeHalf);
                    paintVolumePopup(gfx, (float)pw, (float)ph);
                }
                BitBlt(dc, 0, 0, pw, ph, mem, 0, 0, SRCCOPY);
                SelectObject(mem, old);
                DeleteObject(back);
                DeleteDC(mem);
            }
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_LBUTTONDOWN:
        g.draggingVolume = true;
        SetCapture(hwnd);
        setVolumeFromMouse(GET_X_LPARAM(lp));
        return 0;
    case WM_MOUSEMOVE:
        if (g.draggingVolume) setVolumeFromMouse(GET_X_LPARAM(lp));
        return 0;
    case WM_LBUTTONUP:
        g.draggingVolume = false;
        ReleaseCapture();
        return 0;
    case WM_MOUSEWHEEL: {
        const int delta = GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA;
        g.player.setVolume(g.player.volume() + 0.02f * (float)delta);
        InvalidateRect(hwnd, nullptr, FALSE);
        InvalidateRect(g.hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) {
            hideVolumePopup();
            return 0;
        }
        break;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) hideVolumePopup();
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void createVolumePopup(HINSTANCE inst)
{
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof wc;
        wc.lpfnWndProc = volumeProc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
        wc.lpszClassName = L"MelScopeVolumePopup";
        RegisterClassExW(&wc);
        registered = true;
    }
    if (g.volumePopup) return;
    const float s = g.scale;
    g.volumePopup = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"MelScopeVolumePopup", L"Volume",
                                    WS_POPUP, 0, 0, (int)std::lround(260.0f * s), (int)std::lround(78.0f * s),
                                    g.hwnd, nullptr, inst, nullptr);
}

void showVolumePopup()
{
    if (!g.volumePopup) return;
    const float s = g.scale;
    const int w = (int)std::lround(260.0f * s);
    const int h = (int)std::lround(78.0f * s);
    POINT pt = { (LONG)(g.speakerBtn.X + g.speakerBtn.Width), (LONG)(g.speakerBtn.Y + g.speakerBtn.Height) };
    ClientToScreen(g.hwnd, &pt);
    SetWindowPos(g.volumePopup, HWND_TOPMOST, pt.x - w, pt.y - h - 6, w, h,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    g.volumePopupOpen = true;
    InvalidateRect(g.volumePopup, nullptr, FALSE);
    UpdateWindow(g.volumePopup);
    SetFocus(g.volumePopup);
}

// ------------------------------------------------------------------------ wndproc
LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_NCACTIVATE:
        // The caption is never drawn, so there is nothing for Windows to activate: the
        // default would paint a caption over the custom frame on every activation change.
        return TRUE;
    case WM_NCPAINT:
        // Same reason: the client is the whole window, so nothing may be drawn into it.
        return 0;
    case WM_NCCALCSIZE:
        // wParam FALSE: the proposed client rect is used as-is (this is the form a popup
        // gets while it is being created).
        if (!wp) return 0;
        if (IsZoomed(hwnd)) {
            // Maximised there is no shadow and no resizing at the edges, so nothing needs
            // the frame line -- and DWM draws that 1 px in a colour of its own there, which
            // showed as a light line round a dark window. Give it all to the client.
            return 0;
        }
        {
            // One pixel of the frame is deliberately left in place. DWM draws a window's
            // drop shadow only while a frame line still exists: collapsing the client to
            // the whole window (returning 0 with the proposed rect) hides that line, and
            // the shadow goes with it. This is the recipe Qt-Nice-Frameless-Window uses --
            // "leave 1 pixel of border untouched, so the OS can draw a nice shadow".
            auto* params = (NCCALCSIZE_PARAMS*)lp;
            params->rgrc[0].left += 1;
            params->rgrc[0].right -= 1;
            params->rgrc[0].top += 1;
            params->rgrc[0].bottom -= 1;
            return WVR_REDRAW;
        }
    case WM_NCHITTEST: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        RECT wr;
        GetWindowRect(hwnd, &wr);
        // A band wide enough to catch, while the visible border stays one pixel: the
        // editor child asks the same question for its own area, so the sides can be
        // grabbed over the canvas as well as over the bars.
        const int border = (int)std::lround(7.0 * g.scale);
        const bool left = pt.x < wr.left + border, right = pt.x >= wr.right - border;
        const bool top = pt.y < wr.top + border, bottom = pt.y >= wr.bottom - border;
        POINT c = pt;
        ScreenToClient(hwnd, &c);
        // The caption buttons are controls, and they now run the full height of the bar:
        // a click on one is a click on the button, not a grab at the top edge. Windows
        // behaves the same way -- the corner of a title bar is its close button.
        const bool overControl = c.y < g.barH
                                 && (hitMenuCell(c.x, c.y) >= 0 || hitCaption(c.x, c.y) >= 0
                                     || hitSettingsCell(c.x, c.y));
        if (!IsZoomed(hwnd)) {
            if (left && top) return HTTOPLEFT;
            if (right && top) return HTTOPRIGHT;
            if (bottom && left) return HTBOTTOMLEFT;
            if (bottom && right) return HTBOTTOMRIGHT;
            if (left) return HTLEFT;
            if (right) return HTRIGHT;
            if (bottom) return HTBOTTOM;
            if (top && !overControl) return HTTOP;
        }
        if (overControl) return HTCLIENT;
        if (c.y < g.barH) return HTCAPTION;
        return HTCLIENT;
    }
    case WM_GETMINMAXINFO: {
        auto* mmi = (MINMAXINFO*)lp;
        // Everything here is read from the monitor, in physical pixels, so the same rule
        // holds on any resolution: the maximised window IS the work area, and the minimum
        // is a fraction of it (never more than it, or a small screen could not maximise).
        MONITORINFO mi = { sizeof(mi) };
        const HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        if (GetMonitorInfoW(monitor, &mi)) {
            const long workW = mi.rcWork.right - mi.rcWork.left;
            const long workH = mi.rcWork.bottom - mi.rcWork.top;
            mmi->ptMaxPosition.x = mi.rcWork.left - mi.rcMonitor.left;
            mmi->ptMaxPosition.y = mi.rcWork.top - mi.rcMonitor.top;
            mmi->ptMaxSize.x = workW;
            mmi->ptMaxSize.y = workH;
            const long minW = std::lround(760.0 * g.scale);
            const long minH = std::lround(460.0 * g.scale);
            mmi->ptMinTrackSize.x = std::min(minW, workW);
            mmi->ptMinTrackSize.y = std::min(minH, workH);
        } else {
            mmi->ptMinTrackSize.x = (LONG)std::lround(760.0 * g.scale);
            mmi->ptMinTrackSize.y = (LONG)std::lround(460.0 * g.scale);
        }
        return 0;
    }
    case WM_CREATE:
        g.hwnd = hwnd;
        DragAcceptFiles(hwnd, TRUE);
        SetTimer(hwnd, 1, 30, nullptr);
        return 0;
    case WM_SIZE: {
        // A popup is pinned in screen coordinates: once the window moves or resizes under
        // it (maximise, restore, a drag on the frame) it would float over nothing.
        if (g.openMenu >= 0) closeMenuPopup();
        if (g.volumePopupOpen) hideVolumePopup();
        if (g.audioSheet) closeAudioSheet();
        // Minimising reports a 0x0 client: there is nothing to lay out, and laying the
        // editor out at 1x1 is how renderTraces once wrote past its buffer.
        if (wp == SIZE_MINIMIZED) return 0;
        RECT rc;
        GetClientRect(hwnd, &rc);
        g.width = std::max(1, (int)rc.right);
        g.height = std::max(1, (int)rc.bottom);
        layout();
        ensureBuffer();
        if (g.gui && g.gui->hwnd())
            SetWindowPos(g.gui->hwnd(), nullptr, 0, g.barH, g.width,
                         std::max(1, g.height - g.barH - g.actH), SWP_NOZORDER | SWP_NOACTIVATE);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        if (dc && g.memDC) {
            paintChrome();
            // the whole client in one blit; WS_CLIPCHILDREN keeps the editor untouched
            BitBlt(dc, 0, 0, g.width, g.height, g.memDC, 0, 0, SRCCOPY);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_TIMER: {
        // A click or a scrub in the editor asks for a position; this is the one place
        // that owns the transport, so the request is served here and both the player
        // and the playhead move together.
        double seekTo = 0.0;
        if (g.app.takeSeekRequest(seekTo)) {
            g.player.seek(seekTo);
            g.app.setPlayhead(seekTo);
            if (g.followPlayhead) g.app.followPlayhead();
            touchEditor();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        // The player only owns the playhead once it has a stream: without one its
        // position is a stale zero and would drag the view back to the start.
        // Only while it is playing: a stopped or paused player reports the position of its
        // last buffer, which dragged a clicked playhead straight back.
        if (g.app.offline() && g.player.ready() && g.player.playing()) {
            const double pos = g.player.position();
            if (std::fabs(pos - g.app.playhead()) > 1e-9) {
                g.app.setPlayhead(pos);
                if (g.followPlayhead && !g.app.frozen()) g.app.followPlayhead();
            }
            if (g.player.playing()) {
                RECT bar = { 0, g.height - g.actH, g.width, g.height };
                InvalidateRect(hwnd, &bar, FALSE);
            }
        }
        if (g.app.analysing()) {
            g.wasAnalysing = true;
            RECT bar = { 0, 0, g.width, g.barH };
            InvalidateRect(hwnd, &bar, FALSE);
        } else if (g.wasAnalysing) {
            // the document was just installed: the editor is still showing the
            // previous one (or nothing)
            g.wasAnalysing = false;
            touchEditor();
            RECT bar = { 0, 0, g.width, g.barH };
            InvalidateRect(hwnd, &bar, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        // Leaving the window sends no further mouse-move, so the last highlight would stay
        // on: the caption buttons kept looking hovered after the pointer was gone.
        g.hoverMenu = -1;
        g.hoverWin = -1;
        g.hoverTransport = -1;
        g.hoverSettings = false;
        g.mouseTracking = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_MOUSEMOVE: {
        const int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        if (!g.mouseTracking) {
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            g.mouseTracking = true;
        }
        if (g.draggingTimeline) {
            seekFromX(x);
            return 0;
        }
        const int menu = hitMenuCell(x, y);
        const int cap = hitCaption(x, y);
        const int tr = (y >= g.height - g.actH) ? hitTransport(x, y) : -1;
        const bool overSettings = (float)x >= g.settingsCell.X && (float)x <= g.settingsCell.GetRight()
                                  && (float)y >= g.settingsCell.Y && (float)y <= g.settingsCell.GetBottom();
        if (menu != g.hoverMenu || cap != g.hoverWin || tr != g.hoverTransport
            || overSettings != g.hoverSettings) {
            g.hoverMenu = menu;
            g.hoverWin = cap;
            g.hoverTransport = tr;
            g.hoverSettings = overSettings;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        if (menu >= 0 || cap >= 0 || tr >= 0 || overSettings)
            SetCursor(LoadCursorW(nullptr, (LPCWSTR)IDC_HAND));
        else
            SetCursor(LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW));
        return 0;
    }
    case WM_SETCURSOR:
        // over the editor the editor decides; over the chrome the mouse-move handler does
        if (LOWORD(lp) == HTCLIENT) break;
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_LBUTTONDOWN: {
        const int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        if (g.audioSheet) {
            audioSheetClick(x, y);
            return 0;
        }
        if (g.volumePopupOpen) hideVolumePopup();
        if ((float)x >= g.settingsCell.X && (float)x <= g.settingsCell.GetRight()
            && (float)y >= g.settingsCell.Y && (float)y <= g.settingsCell.GetBottom()) {
            if (g.gui) g.gui->openPanel(!g.gui->panelOpen());
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        const int menu = hitMenuCell(x, y);
        if (menu >= 0) {
            if (g.openMenu == menu) closeMenuPopup();
            else openMenuAt(menu, true);
            return 0;
        }
        const int cap = hitCaption(x, y);
        if (cap == 0) {
            ShowWindow(hwnd, SW_MINIMIZE);
            return 0;
        }
        if (cap == 1) {
            ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
            return 0;
        }
        if (cap == 2) {
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
            return 0;
        }
        if (y >= g.height - g.actH) {
            const int tr = hitTransport(x, y);
            if (tr == kPlay) {
                togglePlay();
                return 0;
            }
            if (tr == kStop) {
                runCommand(kCmdStop);
                return 0;
            }
            if (tr == kLoop) {
                runCommand(kCmdLoop);
                return 0;
            }
            if (tr == kFullRange) {
                runCommand(kCmdFullRange);
                return 0;
            }
            if (tr == kSpeaker) {
                if (g.volumePopupOpen) hideVolumePopup();
                else showVolumePopup();
                return 0;
            }
            if ((float)x >= g.timeline.X - 2.0f && (float)x <= g.timeline.X + g.timeline.Width + 2.0f) {
                g.draggingTimeline = true;
                SetCapture(hwnd);
                seekFromX(x);
                return 0;
            }
        }
        return 0;
    }
    case WM_LBUTTONUP:
        g.draggingTimeline = false;
        g.draggingVolume = false;
        ReleaseCapture();
        return 0;
    case WM_LBUTTONDBLCLK: {
        const int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        if (y < g.barH && hitMenuCell(x, y) < 0 && hitCaption(x, y) < 0) {
            ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
            return 0;
        }
        return 0;
    }
    case WM_MOUSEWHEEL: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(hwnd, &pt);
        if (g.app.offline() && pt.y >= g.height - g.actH
            && pt.x >= (int)g.timeline.X - 8 && pt.x <= (int)(g.timeline.X + g.timeline.Width) + 8) {
            const int delta = GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA;
            const double step = (double)g.app.get(mel::pSpan) * 0.08 * (double)delta;
            g.app.setViewEnd(g.app.viewEnd() + step);
            touchEditor();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        break;
    }
    case WM_DROPFILES: {
        HDROP drop = (HDROP)wp;
        wchar_t path[MAX_PATH * 2] = L"";
        DragQueryFileW(drop, 0, path, MAX_PATH * 2);
        const bool asReference = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        DragFinish(drop);
        const std::wstring ext = lowerExtension(path);
        if (ext == L"mid" || ext == L"midi") {
            std::vector<mel::MidiNote> notes;
            std::wstring error;
            if (loadMidiFile(path, notes, error)) {
                const int count = (int)notes.size();
                g.app.setNoteFile(std::move(notes));
                setStatus(L"MIDI: " + std::to_wstring(count) + L" notes");
            } else {
                setStatus(L"Open MIDI failed: " + error);
            }
        } else {
            OfflineSource src;
            std::wstring error;
            if (!loadAudioFile(path, src, error)) {
                setStatus(L"Open audio failed: " + error);
            } else if (asReference) {
                g.app.setReferenceFile(std::move(src));
                setStatus(L"Reference: " + baseName(std::wstring(path)));
            } else {
                const std::wstring name = baseName(src.path);
                g.player.closeDocument();
                g.app.setAudioFile(std::move(src));
                std::wstring playError;
                g.player.open(g.app.audioFile(), playError);
                setStatus(playError.empty() ? (L"Opened " + name) : (L"Opened " + name + L" - " + playError));
                SetWindowTextW(hwnd, (L"Mel Scope - " + name).c_str());
                if (g.gui) SetFocus(g.gui->hwnd());
            }
        }
        return 0;
    }
    case WM_KEYDOWN: {
        // A menu bar's panel answers Esc / arrows / Enter even though it never takes the
        // focus; the keys arrive here because the window keeps the focus.
        if (g.openMenu >= 0 && g.menuWindow
            && (wp == VK_ESCAPE || wp == VK_UP || wp == VK_DOWN || wp == VK_LEFT || wp == VK_RIGHT
                || wp == VK_RETURN)) {
            SendMessageW(g.menuWindow, WM_KEYDOWN, wp, lp);
            return 0;
        }
        const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        if (ctrl) {
            switch (wp) {
            case 'O': runCommand(kCmdOpenAudio); return 0;
            case 'R': runCommand(kCmdOpenReference); return 0;
            case 'M': runCommand(kCmdOpenMidi); return 0;
            case 'S': runCommand(kCmdSaveImage); return 0;
            case 'F': runCommand(kCmdFullRange); return 0;
            default: break;
            }
        }
        switch (wp) {
        case VK_SPACE: togglePlay(); return 0;
        case VK_HOME: runCommand(kCmdGoStart); return 0;
        case VK_END: runCommand(kCmdGoEnd); return 0;
        case VK_LEFT:
        case VK_RIGHT: {
            const double step = std::max(0.05, (double)g.app.get(mel::pSpan) * 0.1)
                                * (wp == VK_LEFT ? -1.0 : 1.0);
            goTo(g.app.playhead() + step);
            return 0;
        }
        case VK_F1: runCommand(kCmdHelp); return 0;
        case 'F': runCommand(kCmdZoomFit); return 0;
        default: break;
        }
        break;
    }
    case WM_DPICHANGED: {
        if (g.openMenu >= 0) closeMenuPopup();
        if (g.volumePopupOpen) hideVolumePopup();
        g.dpi = (float)HIWORD(wp) / 96.0f;
        const RECT* suggested = (const RECT*)lp;
        g.uiScale = g.app.get(mel::pUiScale) / 100.0f;
        g.scale = g.dpi * g.uiScale;
        SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                     suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
        if (g.gui) g.gui->setScale(g.scale);
        layout();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_CLOSE:
        closeMenuPopup();
        if (g.volumePopupOpen) hideVolumePopup();
        // ...and the matching close animation, unless the system has animations off.
        if (AnimateWindow(hwnd, 120, AW_HIDE | AW_BLEND)) {
            DestroyWindow(hwnd);
            return 0;
        }
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, 1);
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ------------------------------------------------------------------------ startup
void pumpFor(int milliseconds)
{
    const ULONGLONG until = GetTickCount64() + (ULONGLONG)milliseconds;
    MSG msg;
    while (GetTickCount64() < until) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(4);
    }
}

// Headless render: open the files, analyse, paint the editor and the chrome into one
// image and write it. No visible window, so it can run anywhere.
bool renderShot(const std::wstring& audio, const std::wstring& ref, const std::wstring& midi,
                const std::wstring& out, double startSec, float spanSec, int editorW, int editorH)
{
    shellLog("renderShot: audio=%d ref=%d midi=%d size=%dx%d", (int)audio.size(), (int)ref.size(),
             (int)midi.size(), editorW, editorH);
    OfflineSource src;
    std::wstring error;
    const bool haveAudio = !audio.empty();
    if (haveAudio && !loadAudioFile(audio, src, error)) {
        shellLog("loadAudioFile failed (%d samples, %d ch, %.1f Hz)",
                 src.chans.empty() ? -1 : (int)src.chans[0].size(), src.channels, src.sampleRate);
        return false;
    }
    if (haveAudio) shellLog("loaded: %d ch, %.1f Hz, %.2f s", src.channels, src.sampleRate, src.duration());
    if (!ref.empty()) {
        OfflineSource r;
        const bool ok = loadAudioFile(ref, r, error);
        shellLog("reference load: %d (%d ch, %.1f Hz, %.2f s)", (int)ok, r.channels, r.sampleRate, r.duration());
        if (ok) g.app.setReferenceFile(std::move(r));
    }
    if (!midi.empty()) {
        std::vector<mel::MidiNote> notes;
        const bool ok = loadMidiFile(midi, notes, error);
        shellLog("midi load: %d (%d notes)", (int)ok, (int)notes.size());
        if (ok) g.app.setNoteFile(std::move(notes));
    }
    if (spanSec > 0.0f) g.app.set(mel::pSpan, spanSec);
    if (haveAudio) g.app.setAudioFile(std::move(src));
    shellLog("analysis requested for %.2f s", g.app.duration());
    g.app.waitForAnalysis();
    shellLog("analysis done: %d frames, ref frames %d, notes %d, message='%ls', %dx%d",
             g.app.engine.frames().count, g.app.engineRef.frames().count, g.app.noteFileCount(),
             g.app.offlineMessage().c_str(), g.width, g.height);

    // The window is never shown: the editor paints into its own bitmap, so its
    // picture can be printed without a screen.
    {
        const SIZE outer = windowSizeForClient(std::max(320, editorW), editorH + g.barH + g.actH);
        SetWindowPos(g.hwnd, nullptr, 0, 0, (int)outer.cx, (int)outer.cy,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOMOVE);
    }
    pumpFor(80);
    // the window's monitor is the truth, not the system default
    {
        const float actual = dpiScaleFor(g.hwnd);
        if (std::fabs(actual - g.dpi) > 0.01f) {
            g.dpi = actual;
            g.uiScale = g.app.get(mel::pUiScale) / 100.0f;
            g.scale = g.dpi * g.uiScale;
            g.barH = (int)std::lround(48.0f * g.scale);
            g.actH = (int)std::lround(48.0f * g.scale);
        }
    }
    RECT rc;
    GetClientRect(g.hwnd, &rc);
    g.width = std::max(1, (int)rc.right);
    g.height = std::max(1, (int)rc.bottom);
    layout();
    ensureBuffer();
    if (g.gui) {
        SetWindowPos(g.gui->hwnd(), nullptr, 0, g.barH, g.width, std::max(1, g.height - g.barH - g.actH),
                     SWP_NOZORDER | SWP_NOACTIVATE);
        g.app.setViewEnd(startSec + (double)g.app.get(mel::pSpan));
        g.app.setPlayhead(startSec);
        if (g.shotPanel) g.gui->openPanel(true);
        if (g.shotDropdown >= 0) g.gui->openDropdown(g.shotDropdown);
        if (g.shotHelp) g.gui->showHelp(true);

        if (g.shotMenu >= 0) openMenuAt(g.shotMenu);
        touchEditor();
        InvalidateRect(g.gui->hwnd(), nullptr, FALSE);
        UpdateWindow(g.gui->hwnd());
    }
    pumpFor(220);
    shellLog("after pump: viewEnd=%.3f playhead=%.3f gui=%d", g.app.viewEnd(), g.app.playhead(), (int)(g.gui && g.gui->hwnd()));

    // after the pump: a resize dismisses a sheet, so opening it earlier hides it again
    if (g.shotAudioSheet) openAudioSheet();
    paintChrome();
    // the chrome is drawn into the back buffer: flush it before the screen capture, or the
    // shot shows whatever the window last painted
    InvalidateRect(g.hwnd, nullptr, FALSE);
    UpdateWindow(g.hwnd);
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = g.width;
    bmi.bmiHeader.biHeight = -g.height;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(mem, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    bool ok = false;
    if (dib && bits) {
        HGDIOBJ old = SelectObject(mem, dib);
        BitBlt(mem, 0, 0, g.width, g.barH, g.memDC, 0, 0, SRCCOPY);
        BitBlt(mem, 0, g.height - g.actH, g.width, g.actH, g.memDC, 0, g.height - g.actH, SRCCOPY);
        POINT origin = { 0, 0 };
        SetViewportOrgEx(mem, 0, g.barH, &origin);
        if (g.gui) SendMessageW(g.gui->hwnd(), WM_PRINTCLIENT, (WPARAM)mem, PRF_CLIENT);
        SetViewportOrgEx(mem, origin.x, origin.y, nullptr);
        if (g.shotMenu >= 0 && g.menuWindow && g.openMenu >= 0) {
            POINT mp = { 0, 0 };
            RECT mr;
            GetWindowRect(g.menuWindow, &mr);
            POINT ownerOrigin = { 0, 0 };
            ClientToScreen(g.hwnd, &ownerOrigin);
            mp.x = mr.left - ownerOrigin.x;
            mp.y = mr.top - ownerOrigin.y;
            Graphics gfxMenu(mem);
            gfxMenu.TranslateTransform((REAL)mp.x, (REAL)mp.y);
            paintMenuPopup(gfxMenu);
            gfxMenu.ResetTransform();
        }
        if (g.shotVolume) {
            // the volume popup is its own window: draw it where it would open
            const int pw = (int)std::lround(260.0f * g.scale);
            const int ph = (int)std::lround(78.0f * g.scale);
            const int px = (int)std::lround(g.speakerBtn.X + g.speakerBtn.Width) - pw;
            const int py = (int)std::lround(g.speakerBtn.Y) - ph - 6;
            Graphics gfxPopup(mem);
            gfxPopup.TranslateTransform((REAL)px, (REAL)py);
            paintVolumePopup(gfxPopup, (float)pw, (float)ph);
            gfxPopup.ResetTransform();
        }
        {
            Bitmap bmp(g.width, g.height, PixelFormat32bppRGB);
            Rect r(0, 0, g.width, g.height);
            BitmapData bd;
            if (bmp.LockBits(&r, ImageLockModeWrite, PixelFormat32bppRGB, &bd) == Ok) {
                for (int y = 0; y < g.height; ++y)
                    std::memcpy((unsigned char*)bd.Scan0 + (size_t)y * (size_t)bd.Stride,
                                &((uint32_t*)bits)[(size_t)y * (size_t)g.width],
                                sizeof(uint32_t) * (size_t)g.width);
                bmp.UnlockBits(&bd);
                CLSID png = {};
                CLSIDFromString(L"{557CF406-1A04-11D3-9A73-0000F81EF32E}", &png);
                ok = bmp.Save(out.c_str(), &png, nullptr) == Ok;
            }
        }
        SelectObject(mem, old);
    }
    if (dib) DeleteObject(dib);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return ok;
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int)
{
    // before any window exists: the scale of the display the app opens on
    enableDpiAwareness();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    melscope::initGdiplus();

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; argv && i < argc; ++i) {
        if (std::wstring(argv[i]) == L"--log" && i + 1 < argc) {
            g_logFile = _wfopen(argv[i + 1], L"w");
            shellLog("Mel Scope standalone started");
        }
    }
    std::wstring audio, ref, midi, shotPath;
    std::vector<std::pair<int, float>> presetParams;
    double startSec = 0.0;
    float spanSec = 0.0f;
    int shotW = 0, shotH = 0;
    bool headless = false;
    for (int i = 1; argv && i < argc; ++i) {
        const std::wstring a = argv[i];
        if (a == L"--shot" && i + 1 < argc) {
            shotPath = argv[++i];
            headless = true;
        } else if (a == L"--ref" && i + 1 < argc) {
            ref = argv[++i];
        } else if (a == L"--midi" && i + 1 < argc) {
            midi = argv[++i];
        } else if (a == L"--start" && i + 1 < argc) {
            startSec = _wtof(argv[++i]);
        } else if (a == L"--span" && i + 1 < argc) {
            spanSec = (float)_wtof(argv[++i]);
        } else if (a == L"--w" && i + 1 < argc) {
            shotW = _wtoi(argv[++i]);
        } else if (a == L"--h" && i + 1 < argc) {
            shotH = _wtoi(argv[++i]);
        } else if (a == L"--panel") {
            g.shotPanel = true;
        } else if (a == L"--help-sheet") {
            g.shotHelp = true;
        } else if (a == L"--audio-sheet") {
            g.shotAudioSheet = true;
        } else if (a == L"--dropdown" && i + 1 < argc) {
            g.shotDropdown = _wtoi(argv[++i]);
            g.shotPanel = true;
            headless = true;
        } else if (a == L"--volume-popup") {
            g.shotVolume = true;
        } else if (a == L"--probe-max" && i + 1 < argc) {
            g.probePath = argv[++i];
            g.probeMaximised = true;
            headless = true;
        } else if (a == L"--probe" && i + 1 < argc) {
            g.probePath = argv[++i];
            headless = true;
        } else if (a == L"--menu" && i + 1 < argc) {
            g.shotMenu = _wtoi(argv[++i]);
        } else if (a == L"--window-check") {
            g.windowCheck = true;
            headless = true;
        } else if (a == L"--param" && i + 1 < argc) {
            // --param key=value: the same keys settings.ini and a preset use
            std::wstring kv = argv[++i];
            const size_t eq = kv.find(L'=');
            if (eq != std::wstring::npos) {
                std::string key;
                for (wchar_t c : kv.substr(0, eq)) key.push_back((char)c);
                const int pid = mel::paramIndexForKey(key.c_str());
                if (pid >= 0) presetParams.push_back({ pid, (float)_wtof(kv.c_str() + eq + 1) });
            }
        } else if (a.size() > 1 && a[0] != L'-' && audio.empty()) {
            audio = a;
        }
    }

    // The editor's settings are the plug-in's own (%APPDATA%\MelScope\settings.ini), so
    // both builds open with the same colours, ranges and UI scale. The path is resolved
    // the same way the plug-in resolves it: the %APPDATA% dir, then %LOCALAPPDATA%, then
    // a file beside the binary.
    {
        wchar_t exe[MAX_PATH * 2] = L"";
        if (GetModuleFileNameW(nullptr, exe, MAX_PATH * 2) > 0) {
            std::string ascii;
            for (const wchar_t* p = exe; *p; ++p) ascii.push_back(*p < 128 ? (char)*p : '?');
            App::setPluginPath(ascii.c_str());
        }
    }
    // This shell always draws the chrome, so the editor never shows its own button
    // row -- not even in the empty state before the first file is opened.
    g.app.setShellChrome(true);
    g.dpi = dpiScaleFor(nullptr);
    g.uiScale = g.app.get(mel::pUiScale) / 100.0f;
    g.scale = g.dpi * g.uiScale;
    g.barH = (int)std::lround(48.0f * g.scale);
    g.actH = (int)std::lround(48.0f * g.scale);

    const wchar_t* cls = L"MelScopeStandaloneWindow";
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof wc;
    wc.style = CS_OWNDC | CS_DBLCLKS;
    wc.lpfnWndProc = wndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = cls;
    if (!RegisterClassExW(&wc)) return 1;

    int editorW = g.app.editorWidth();
    int editorH = g.app.editorHeight();
    if (editorW <= 0 || editorH <= 0) {
        editorW = (int)std::lround(1180.0f * g.scale);
        editorH = (int)std::lround(700.0f * g.scale);
    }
    const int winW = std::max(320, editorW);
    const int winH = editorH + g.barH + g.actH; // client size; the frame is added below

    g.hwnd = CreateWindowExW(WS_EX_APPWINDOW, cls, L"Mel Scope",
                             WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU

                                 | WS_CLIPCHILDREN,
                             CW_USEDEFAULT, CW_USEDEFAULT, winW, winH, nullptr, nullptr, inst, nullptr);
    if (!g.hwnd) return 1;

    RECT rc;
    GetClientRect(g.hwnd, &rc);
    g.width = std::max(1, (int)rc.right);
    g.height = std::max(1, (int)rc.bottom);

    // The editor: the plug-in's own window, created inside this one.
    createVolumePopup(inst);
    createMenuPopup(inst);
    g.gui.reset(new Gui(g.app));
    if (!g.gui->create(g.hwnd, g.width, std::max(240, g.height - g.barH - g.actH))) return 1;
    g.gui->show();
    g.gui->setScale(g.scale);
    g.gui->setResizeCallback([] {
        // the panel changed the UI scale: grow or shrink the window with it
        const float before = g.scale;
        g.uiScale = g.app.get(mel::pUiScale) / 100.0f;
        g.scale = g.dpi * g.uiScale;
        RECT client;
        GetClientRect(g.hwnd, &client);
        const int ew = std::max(1, (int)client.right);
        const int eh = std::max(1, (int)client.bottom - g.barH - g.actH);
        const float ratio = before > 0.0f ? g.scale / before : 1.0f;
        g.barH = (int)std::lround(48.0f * g.scale);
        g.actH = (int)std::lround(48.0f * g.scale);
        const int newW = std::max(320, (int)std::lround((float)ew * ratio));
        const int newH = std::max(240, (int)std::lround((float)eh * ratio));
        RECT wr;
        GetWindowRect(g.hwnd, &wr);
        // newW/newH are client sizes: the frame has to be added or the window shrinks
        const SIZE outer = windowSizeForClient(newW, newH + g.barH + g.actH);
        SetWindowPos(g.hwnd, nullptr, wr.left, wr.top, (int)outer.cx, (int)outer.cy,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        layout();
        InvalidateRect(g.hwnd, nullptr, FALSE);
    });
    SetWindowPos(g.gui->hwnd(), nullptr, 0, g.barH, g.width, std::max(1, g.height - g.barH - g.actH),
                 SWP_NOZORDER | SWP_NOACTIVATE);

    layout();
    ensureBuffer();

    g.app.suppressSettingsSave(headless);
    for (const auto& p : presetParams) g.app.set(p.first, p.second);

    if (g.windowCheck) {
        // A borderless window has to answer for itself: 1 px of frame is kept for DWM's
        // shadow, the bars drag it, the cells and buttons do not, the edges resize it.
        RECT wr, cr;
        GetWindowRect(g.hwnd, &wr);
        GetClientRect(g.hwnd, &cr);
        const int w = cr.right, h = cr.bottom;
        std::printf("window %dx%d, client %dx%d\n", (int)(wr.right - wr.left),
                    (int)(wr.bottom - wr.top), w, h);
        int failures = 0;
        auto hit = [&](int x, int y) {
            POINT pt = { x, y };
            ClientToScreen(g.hwnd, &pt);
            return (int)SendMessageW(g.hwnd, WM_NCHITTEST, 0, MAKELPARAM(pt.x, pt.y));
        };
        auto expect = [&](int x, int y, int want, const char* what) {
            const int got = hit(x, y);
            const bool ok = got == want;
            std::printf("  [%s] %-34s (%d,%d) -> %d\n", ok ? "ok  " : "FAIL", what, x, y, got);
            if (!ok) ++failures;
        };

        // ---- the frame: one pixel, and the client is that much smaller
        {
            const int insetX = (int)(wr.right - wr.left) - (int)cr.right;
            const int insetY = (int)(wr.bottom - wr.top) - (int)cr.bottom;
            const bool frame = insetX >= 0 && insetX <= 2 && insetY >= 0 && insetY <= 2;
            std::printf("  [%s] the frame is the 1 px DWM needs (%dx%d)\n", frame ? "ok  " : "FAIL",
                        insetX, insetY);
            if (!frame) ++failures;
        }

        // ---- the edges resize, the bars drag, the controls are controls
        expect(2, 2, HTTOPLEFT, "top-left corner resizes");
        expect(w - 3, 2, HTTOPRIGHT, "top-right corner resizes");
        expect(2, h - 3, HTBOTTOMLEFT, "bottom-left corner resizes");
        expect(w - 3, h / 2, HTRIGHT, "right edge resizes");
        expect(w / 2, h - 3, HTBOTTOM, "bottom edge resizes");
        expect(w / 2, 4, HTTOP, "the top edge above the bar resizes");
        expect(w / 2, (int)(g.barH * 0.5f), HTCAPTION, "the empty bar drags the window");
        expect((int)(g.menuCells[0].X + 4), (int)(g.menuCells[0].Y + 4), HTCLIENT,
               "a menu cell is a control");
        expect((int)(g.winButtons[2].X + 4), (int)(g.winButtons[2].Y + 4), HTCLIENT,
               "the close button is a control");
        expect((int)(g.settingsCell.X + 4), (int)(g.settingsCell.Y + 4), HTCLIENT,
               "the settings cell is a control");
        expect(w / 2, h / 2, HTCLIENT, "the editor area is a client area");
        {
            const RectF cb = g.winButtons[2];
            const bool flush = std::lround(cb.GetRight()) == g.width && std::lround(cb.Y) == 0
                               && std::lround(cb.Height) == g.barH;
            std::printf("  [%s] the close button is edge to edge (right %ld of %d)\n",
                        flush ? "ok  " : "FAIL", (long)std::lround(cb.GetRight()), g.width);
            if (!flush) ++failures;
        }
        {
            // the resize band is reachable over the canvas: the editor steps out of the way
            const int midY = (h - g.barH - g.actH) / 2;
            const LRESULT nearEdge = SendMessageW(g.gui->hwnd(), WM_NCHITTEST, 0,
                                                  MAKELPARAM(2, midY));
            const LRESULT middle = SendMessageW(g.gui->hwnd(), WM_NCHITTEST, 0,
                                               MAKELPARAM(w / 2, midY));
            const bool yields = nearEdge == HTTRANSPARENT && middle == HTCLIENT;
            std::printf("  [%s] the canvas edge yields the resize band (%ld / %ld)\n",
                        yields ? "ok  " : "FAIL", (long)nearEdge, (long)middle);
            if (!yields) ++failures;
        }

        // ---- the menu bar: click opens, the release keeps it, hover switches, settings toggles
        auto clickCell = [&](int index) {
            SendMessageW(g.hwnd, WM_LBUTTONDOWN, MK_LBUTTON,
                         MAKELPARAM((int)g.menuCells[index].X + 4, (int)g.menuCells[index].Y + 4));
            SendMessageW(g.hwnd, WM_LBUTTONUP, 0, MAKELPARAM(0, 0));
        };
        clickCell(kMenuFile);
        const bool opened = (g.openMenu == kMenuFile) && g.menuWindow && IsWindowVisible(g.menuWindow);
        std::printf("  [%s] clicking FILE opens its menu\n", opened ? "ok  " : "FAIL");
        if (!opened) ++failures;
        {
            RECT mr;
            GetWindowRect(g.menuWindow, &mr);
            POINT pt = { (LONG)g.menuCells[kMenuFile].X + 4, (LONG)g.menuCells[kMenuFile].Y + 4 };
            ClientToScreen(g.hwnd, &pt);
            SendMessageW(g.menuWindow, WM_LBUTTONUP, 0, MAKELPARAM(pt.x - mr.left, pt.y - mr.top));
            const bool stillOpen = (g.openMenu == kMenuFile) && IsWindowVisible(g.menuWindow);
            std::printf("  [%s] the release of that click does not close it\n",
                        stillOpen ? "ok  " : "FAIL");
            if (!stillOpen) ++failures;
        }
        if (g.openMenu < 0) openMenuAt(kMenuFile);
        {
            RECT mr;
            GetWindowRect(g.menuWindow, &mr);
            POINT pt = { (LONG)g.menuCells[kMenuPlayback].X + 4,
                         (LONG)g.menuCells[kMenuPlayback].Y + 4 };
            ClientToScreen(g.hwnd, &pt);
            SendMessageW(g.menuWindow, WM_MOUSEMOVE, 0, MAKELPARAM(pt.x - mr.left, pt.y - mr.top));
            RECT mr2;
            GetWindowRect(g.menuWindow, &mr2);
            const bool switched = (g.openMenu == kMenuPlayback) && (mr2.left != mr.left);
            std::printf("  [%s] moving onto PLAYBACK switches the open menu\n",
                        switched ? "ok  " : "FAIL");
            if (!switched) ++failures;
        }
        {
            POINT pt = { (LONG)g.menuCells[kMenuView].X + 4, (LONG)g.menuCells[kMenuView].Y + 4 };
            ClientToScreen(g.hwnd, &pt);
            RECT mr;
            GetWindowRect(g.menuWindow, &mr);
            SendMessageW(g.menuWindow, WM_LBUTTONUP, 0, MAKELPARAM(pt.x - mr.left, pt.y - mr.top));
            const bool viewOpen = (g.openMenu == kMenuView);
            std::printf("  [%s] a click on VIEW opens that menu instead\n", viewOpen ? "ok  " : "FAIL");
            if (!viewOpen) ++failures;
            closeMenuPopup();
        }
        {
            const bool before = g.gui && g.gui->panelOpen();
            SendMessageW(g.hwnd, WM_LBUTTONDOWN, MK_LBUTTON,
                         MAKELPARAM((int)g.settingsCell.X + 4, (int)g.settingsCell.Y + 4));
            SendMessageW(g.hwnd, WM_LBUTTONUP, 0, MAKELPARAM(0, 0));
            const bool after = g.gui && g.gui->panelOpen();
            std::printf("  [%s] clicking SETTINGS toggles the control panel\n",
                        (before != after) ? "ok  " : "FAIL");
            if (before == after) ++failures;
        }

        // ---- the menu animates: part-way at the start, settled 240 ms later, sliding in
        {
            pumpFor(80); // a queued WM_SIZE would dismiss the popup as it opens
            openMenuAt(kMenuFile);
            RECT early;
            GetWindowRect(g.menuWindow, &early);
            const float clock0 = g_menuOpenT;
            // the surface is composited synchronously by openMenuAt; read it before the pump,
            // which can deliver a queued resize that dismisses the popup
            const int sw = g_menuSurface.w, sh = g_menuSurface.h;
            const uint32_t* px = (const uint32_t*)g_menuSurface.bits;
            auto alphaAt = [&](int ax, int ay) -> int {
                if (!px || ax < 0 || ay < 0 || ax >= sw || ay >= sh) return -1;
                return (int)((px[(size_t)ay * (size_t)sw + (size_t)ax] >> 24) & 0xFF);
            };
            const int cornerTR = alphaAt(sw - 1, 0), cornerBL = alphaAt(0, sh - 1);
            const int face = alphaAt(g_menuPanelW / 2, g_menuPanelH / 2);
            const int shadow = alphaAt(sw - 3, sh - 3);
            const bool surfaceOk = cornerTR == 0 && cornerBL == 0 && face == 255 && shadow > 0
                                   && shadow < 255;
            std::printf("  [%s] corners clear (%d,%d), face %d, shadow %d\n",
                        surfaceOk ? "ok  " : "FAIL", cornerTR, cornerBL, face, shadow);
            if (!surfaceOk) ++failures;

            // a row highlight fades rather than switching on. Done here, from one known
            // tick, before any pump can deliver a resize that dismisses the popup.
            {
                POINT rowPt = { 40, (int)(6.0f * g.scale + 25.0f * g.scale * 1.5f) };
                SendMessageW(g.menuWindow, WM_MOUSEMOVE, 0, MAKELPARAM(rowPt.x, rowPt.y));
                const float justHovered = g_menuRowAlpha.empty() ? 1.0f : g_menuRowAlpha[1];
                g_menuTickLast = (double)GetTickCount64() - 100.0;
                menuTick(g.menuWindow, (double)GetTickCount64());
                const float settledRow = g_menuRowAlpha.empty() ? 1.0f : g_menuRowAlpha[1];
                const bool fades = justHovered < 0.5f && settledRow > 0.8f;
                std::printf("  [%s] a row highlight fades in (%.2f -> %.2f)\n",
                            fades ? "ok  " : "FAIL", justHovered, settledRow);
                if (!fades) ++failures;
            }
            pumpFor(360);
            RECT settled;
            GetWindowRect(g.menuWindow, &settled);
            const bool done = g_menuOpenT >= 1.0f;
            const bool slid = settled.top > early.top;
            std::printf("  [%s] the menu opens mid-animation (%.2f) and settles (%ld -> %ld)\n",
                        (clock0 < 0.5f && done && slid) ? "ok  " : "FAIL", clock0, (long)early.top,
                        (long)settled.top);
            if (!(clock0 < 0.5f && done && slid)) ++failures;
            closeMenuPopup();
        }

        // ---- minimising and maximising behave
        {
            ShowWindow(g.hwnd, SW_MINIMIZE);
            pumpFor(300);
            const bool minimised = IsIconic(g.hwnd) != FALSE;
            ShowWindow(g.hwnd, SW_RESTORE);
            pumpFor(300);
            const bool restored = !IsIconic(g.hwnd) && g.width > 100 && g.height > 100;
            std::printf("  [%s] minimising works (%d x %d after restore)\n",
                        (minimised && restored) ? "ok  " : "FAIL", g.width, g.height);
            if (!minimised || !restored) ++failures;
        }
        {
            openMenuAt(kMenuFile);
            pumpFor(80);
            ShowWindow(g.hwnd, SW_MAXIMIZE);
            pumpFor(200);
            std::printf("  [%s] maximising closes an open menu\n", (g.openMenu < 0) ? "ok  " : "FAIL");
            if (g.openMenu >= 0) ++failures;
            ShowWindow(g.hwnd, SW_RESTORE);
            pumpFor(200);
        }
        {
            const RECT work = workAreaFor(g.hwnd);
            RECT windowRect;
            GetWindowRect(g.hwnd, &windowRect);
            const bool fits = windowRect.left >= work.left && windowRect.top >= work.top
                              && windowRect.right <= work.right && windowRect.bottom <= work.bottom;
            std::printf("  [%s] the window opens inside the work area\n", fits ? "ok  " : "FAIL");
            if (!fits) ++failures;
        }
        {
            MONITORINFO mi = { sizeof(mi) };
            GetMonitorInfoW(MonitorFromWindow(g.hwnd, MONITOR_DEFAULTTONEAREST), &mi);
            RECT before;
            GetWindowRect(g.hwnd, &before);
            ShowWindow(g.hwnd, SW_MAXIMIZE);
            pumpFor(200);
            RECT maximised, clientRect;
            GetWindowRect(g.hwnd, &maximised);
            GetClientRect(g.hwnd, &clientRect);
            const bool atWork = maximised.left == mi.rcWork.left && maximised.top == mi.rcWork.top
                                && maximised.right == mi.rcWork.right
                                && maximised.bottom == mi.rcWork.bottom;
            const long workW = mi.rcWork.right - mi.rcWork.left;
            const long workH = mi.rcWork.bottom - mi.rcWork.top;
            const bool clientFills = clientRect.right == workW && clientRect.bottom == workH;
            std::printf("  [%s] maximising fills the work area, not the monitor\n",
                        atWork ? "ok  " : "FAIL");
            std::printf("      work %ldx%ld, window %ldx%ld, client %ldx%ld\n", workW, workH,
                        (long)(maximised.right - maximised.left),
                        (long)(maximised.bottom - maximised.top), (long)clientRect.right,
                        (long)clientRect.bottom);
            std::printf("  [%s] the client fills that work area (no frame line when maximised)\n",
                        clientFills ? "ok  " : "FAIL");
            if (!atWork) ++failures;
            if (!clientFills) ++failures;
            ShowWindow(g.hwnd, SW_RESTORE);
            pumpFor(200);
            RECT after;
            GetWindowRect(g.hwnd, &after);
            const bool back = after.left == before.left && after.top == before.top
                              && after.right == before.right && after.bottom == before.bottom;
            std::printf("  [%s] restoring returns the window where it was\n", back ? "ok  " : "FAIL");
            if (!back) ++failures;
        }

        // ---- the save folder is one this process can provably write
        {
            const std::wstring dir = userSaveDirectory();
            const std::wstring probe = dir + L"\\mel-scope-check.tmp";
            const HANDLE f = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                         FILE_ATTRIBUTE_TEMPORARY, nullptr);
            bool writable = false;
            if (f != INVALID_HANDLE_VALUE) {
                DWORD wrote = 0;
                writable = WriteFile(f, "x", 1, &wrote, nullptr) != FALSE;
                CloseHandle(f);
                DeleteFileW(probe.c_str());
            }
            std::printf("  [%s] the save folder is writable (%ls)\n",
                        (!dir.empty() && writable) ? "ok  " : "FAIL",
                        dir.empty() ? L"none" : dir.c_str());
            if (dir.empty() || !writable) ++failures;
        }

        // ---- hover ends with the pointer
        {
            SendMessageW(g.hwnd, WM_MOUSEMOVE, 0,
                         MAKELPARAM((int)(g.winButtons[2].X + 4), (int)(g.winButtons[2].Y + 4)));
            const bool hot = g.hoverWin == 2;
            SendMessageW(g.hwnd, WM_MOUSELEAVE, 0, 0);
            const bool cleared = g.hoverWin == -1 && g.hoverMenu == -1 && !g.hoverSettings;
            std::printf("  [%s] leaving the window clears the highlight (%s -> %d)\n",
                        (hot && cleared) ? "ok  " : "FAIL", hot ? "2" : "?", g.hoverWin);
            if (!hot || !cleared) ++failures;
        }

        // ---- preferences are written, not only read (redirected, never the real file)
        {
            CreateDirectoryW(L"build\\prefs-check", nullptr);
            SetEnvironmentVariableW(L"MELSCOPE_SETTINGS_DIR", L"build\\prefs-check");
            g.app.suppressSettingsSave(false);
            g.app.set(mel::pGamma, 1.234f);
            Sleep(1600);
            g.app.maybeSaveSettings();
            Sleep(150);
            const HANDLE file = CreateFileW(L"build\\prefs-check\\settings.ini", GENERIC_READ,
                                            FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                            FILE_ATTRIBUTE_NORMAL, nullptr);
            bool hasValue = false;
            if (file != INVALID_HANDLE_VALUE) {
                char text[8192] = {};
                DWORD got = 0;
                ReadFile(file, text, sizeof(text) - 1, &got, nullptr);
                CloseHandle(file);
                hasValue = std::strstr(text, "gamma=1.234") != nullptr;
            }
            g.app.suppressSettingsSave(true);
            std::printf("  [%s] preferences are written, with the changed value\n",
                        hasValue ? "ok  " : "FAIL");
            if (!hasValue) ++failures;
        }

        // ---- the vertical bar's grab rule: holding the thumb must not jump
        {
            const float windowF = 0.2f;
            const float top0 = 0.3f;
            const float grab = 0.5f;
            const float pointerF = top0 + grab * windowF;         // the press, on the thumb
            const float held = Gui::freqPanFraction(pointerF, grab, windowF);
            const bool noJump = std::fabs(held - top0) < 1e-5f;
            const float centred = Gui::freqPanFraction(0.9f, -1.0f, windowF);
            const bool centre = std::fabs(centred - 0.8f) < 1e-5f;
            const float clamped = Gui::freqPanFraction(1.0f, 0.0f, windowF);
            const bool stops = std::fabs(clamped - 0.8f) < 1e-5f;
            std::printf("  [%s] holding the vertical thumb does not jump (%.3f -> %.3f)\n",
                        noJump ? "ok  " : "FAIL", top0, held);
            // a track press centres on the pointer only once it turns into a drag; a plain
            // click pages instead (verified against the real bar further down)
            std::printf("  [%s] and the grab rule clamps at the ends (%.3f, %.3f)\n",
                        (centre && stops) ? "ok  " : "FAIL", centred, clamped);
            if (!noJump) ++failures;
            if (!centre || !stops) ++failures;
        }

        // ---- the palette's ink pairs are legible in both themes
        {
            auto channel = [](double v) {
                v /= 255.0;
                return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
            };
            auto luminance = [&](ARGB c) {
                return 0.2126 * channel((double)((c >> 16) & 0xFF))
                       + 0.7152 * channel((double)((c >> 8) & 0xFF))
                       + 0.0722 * channel((double)(c & 0xFF));
            };
            auto contrast = [&](ARGB a, ARGB b) {
                const double la = luminance(a), lb = luminance(b);
                return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
            };
            const int keep = g.app.getInt(mel::pTheme);
            for (int theme = 0; theme <= 1; ++theme) {
                applyTheme(theme);
                struct Pair { const char* what; ARGB fill, ink; };
                const Pair pairs[] = {
                    { "on the mark", kMark, kOnMark },
                    { "on the ink", kInk, kPaper },
                    { "on a surface", kSurface, kInk },
                    { "on the paper", kBg, kText },
                    { "muted on paper", kBg, kMuted },
                };
                bool ok = true;
                for (const Pair& p : pairs) {
                    const double c = contrast(p.fill, p.ink);
                    if (c < 4.5) {
                        ok = false;
                        std::printf("      [FAIL] %s: %.1f:1\n", p.what, c);
                    }
                }
                std::printf("  [%s] theme %d ink pairs are legible (AA 4.5:1)\n",
                            ok ? "ok  " : "FAIL", theme);
                if (!ok) ++failures;
            }
            applyTheme(keep);
        }

        // ---- the wheel scrolls, the zoom anchors at the pointer, the scrollbar drags
        if (!audio.empty()) {
            OfflineSource doc;
            std::wstring error;
            if (loadAudioFile(audio, doc, error)) {
                g.app.set(mel::pSpan, 4.0f);
                g.app.setAudioFile(std::move(doc));
                g.app.waitForAnalysis();
                g.app.setPlayhead(8.0);
                g.app.setViewEnd(12.0);
                pumpFor(120);
                if (g.gui) g.gui->openPanel(false);
                const int guiH = g.height - g.barH - g.actH;

                // The reported lock: a window as wide as the take. The clamp used to pin
                // it to the last couple of tenths of a second, so the horizontal drag had
                // nowhere to travel while the vertical one moved.
                {
                    const double dur = g.app.duration();
                    const float spanKeep = g.app.get(mel::pSpan);
                    g.app.set(mel::pSpan, (float)(dur * 0.95));
                    g.app.setViewEnd(dur);
                    const double atEnd = g.app.viewEnd();
                    g.app.setViewEnd(dur * 0.5);
                    const double atMid = g.app.viewEnd();
                    const double travel = atEnd - atMid;
                    const bool free = travel > dur * 0.4;
                    std::printf("  [%s] a full-width window still pans (%.2f s of travel over %.2f s)\n",
                                free ? "ok  " : "FAIL", travel, dur);
                    if (!free) ++failures;
                    g.app.set(mel::pSpan, spanKeep);
                    g.app.setViewEnd(12.0);
                }

                const double before = g.app.viewEnd();
                POINT pt = { g.width / 2, guiH / 2 };
                ClientToScreen(g.gui->hwnd(), &pt);
                SendMessageW(g.gui->hwnd(), WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA),
                             MAKELPARAM(pt.x, pt.y));
                pumpFor(60);
                const bool scrolled = std::fabs(g.app.viewEnd() - before) > 1e-6;
                std::printf("  [%s] the wheel scrolls the file\n", scrolled ? "ok  " : "FAIL");
                if (!scrolled) ++failures;

                {
                    const double endStart = 12.0, oldSpan = 4.0, newSpan = 4.0 / 1.18;
                    const double frac = 0.9;
                    const double got = Gui::anchoredViewEnd(endStart, oldSpan, newSpan, frac);
                    const double want = (endStart - oldSpan * frac) + newSpan * frac;
                    const double atRight = Gui::anchoredViewEnd(endStart, oldSpan, newSpan, 0.0);
                    const bool ok = std::fabs(got - want) < 1e-9
                                    && std::fabs(atRight - endStart) < 1e-9;
                    std::printf("  [%s] a zoom keeps the pointer's moment (%.3f)\n",
                                ok ? "ok  " : "FAIL", got);
                    if (!ok) ++failures;
                }

                // ---- the plug-in's own gesture: dragging the plot pans the frequency
                // window. The standalone leaves the canvas to the playhead and the bars, so
                // the same drag must do nothing there.
                {
                    POINT zp = { g.width / 2, guiH / 2 };
                    ClientToScreen(g.gui->hwnd(), &zp);
                    for (int i = 0; i < 4; ++i)
                        SendMessageW(g.gui->hwnd(), WM_MOUSEWHEEL,
                                     MAKEWPARAM(MK_CONTROL, WHEEL_DELTA), MAKELPARAM(zp.x, zp.y));
                    pumpFor(120);
                    const auto dragPlot = [&](bool hostChrome) {
                        g.app.setShellChrome(!hostChrome);
                        pumpFor(60);
                        const float lo0 = g.app.viewLow(), hi0 = g.app.viewHigh();
                        const double head0 = g.app.playhead();
                        const int cx = g.width / 2, cy = guiH / 2;
                        SendMessageW(g.gui->hwnd(), WM_LBUTTONDOWN, MK_LBUTTON,
                                     MAKELPARAM(cx, cy));
                        SendMessageW(g.gui->hwnd(), WM_MOUSEMOVE, MK_LBUTTON,
                                     MAKELPARAM(cx, cy - 60));
                        SendMessageW(g.gui->hwnd(), WM_LBUTTONUP, 0, MAKELPARAM(cx, cy - 60));
                        pumpFor(120);
                        const float lo1 = g.app.viewLow(), hi1 = g.app.viewHigh();
                        const bool moved = std::fabs(lo1 - lo0) > 1.0f || std::fabs(hi1 - hi0) > 1.0f;
                        // a reset collapses the window to the whole band, which changes its
                        // width -- so the width is the thing to hold on to
                        const double w0 = std::log((double)hi0 / (double)lo0);
                        const double w1 = std::log((double)hi1 / (double)lo1);
                        const bool keptWidth = std::fabs(w1 - w0) < 0.05;
                        const bool headMoved = std::fabs(g.app.playhead() - head0) > 1e-6;
                        g.app.setShellChrome(true);
                        std::printf("      %s: %.0f-%.0f -> %.0f-%.0f Hz, width %s, playhead %s\n",
                                    hostChrome ? "plug-in" : "standalone", (double)lo0, (double)hi0,
                                    (double)lo1, (double)hi1, keptWidth ? "kept" : "CHANGED",
                                    headMoved ? "moved" : "still");
                        return std::make_tuple(moved, headMoved, keptWidth);
                    };
                    const auto plug = dragPlot(true);
                    const auto standalone = dragPlot(false);
                    const bool pluginPans = std::get<0>(plug) && std::get<2>(plug);
                    const bool standaloneLeaves = !std::get<0>(standalone);
                    std::printf("  [%s] the plug-in pans on a plot drag, keeping the window width\n",
                                pluginPans ? "ok  " : "FAIL");
                    std::printf("  [%s] the standalone does not (its bars do that)\n",
                                standaloneLeaves ? "ok  " : "FAIL");
                    if (!pluginPans) ++failures;
                    if (!standaloneLeaves) ++failures;
                }

                // ---- middle-drag pans both axes at once
                {
                    // the pure mapping: 40 px of drag is 40 px worth of content
                    const double span = 4.0, plotW = 1000.0;
                    const double right = Gui::pannedViewEnd(12.0, span, plotW, 40);
                    const double left = Gui::pannedViewEnd(12.0, span, plotW, -40);
                    const bool timeOk = std::fabs(right - (12.0 - 0.16)) < 1e-9
                                        && std::fabs(left - (12.0 + 0.16)) < 1e-9;
                    // the frequency half keeps the window's width and follows the pointer
                    const mel::FrequencyRange up =
                        Gui::pannedFrequency(200.0f, 2000.0f, 10.0f, 24000.0f, 1, 400.0f, -50);
                    const mel::FrequencyRange down =
                        Gui::pannedFrequency(200.0f, 2000.0f, 10.0f, 24000.0f, 1, 400.0f, 50);
                    const double w0 = std::log(2000.0 / 200.0);
                    const bool widthKept = std::fabs(std::log(up.fmax / up.fmin) - w0) < 1e-3
                                           && std::fabs(std::log(down.fmax / down.fmin) - w0) < 1e-3;
                    // grab-the-picture: dragging up reveals LOWER frequencies
                    const bool signs = up.fmin < 200.0f * 0.999f && down.fmin > 200.0f * 1.001f;
                    std::printf("  [%s] middle-drag: time follows the drag (%.3f, %.3f)\n",
                                timeOk ? "ok  " : "FAIL", right, left);
                    std::printf("  [%s] middle-drag: frequency follows it too, width kept (%.0f-%.0f)\n",
                                (widthKept && signs) ? "ok  " : "FAIL", up.fmin, up.fmax);
                    if (!timeOk) ++failures;
                    if (!widthKept || !signs) ++failures;

                    // and through the real window: a diagonal drag must move both axes
                    g.app.set(mel::pSpan, 4.0f);
                    pumpFor(80);
                    POINT zp = { g.width / 2, guiH / 2 };
                    ClientToScreen(g.gui->hwnd(), &zp);
                    for (int i = 0; i < 3; ++i)
                        SendMessageW(g.gui->hwnd(), WM_MOUSEWHEEL,
                                     MAKEWPARAM(MK_CONTROL, WHEEL_DELTA), MAKELPARAM(zp.x, zp.y));
                    pumpFor(120);
                    const double end0 = g.app.viewEnd();
                    const float lo0 = g.app.viewLow(), hi0 = g.app.viewHigh();
                    const int cx = g.width / 2, cy = guiH / 2;
                    SendMessageW(g.gui->hwnd(), WM_MBUTTONDOWN, MK_MBUTTON, MAKELPARAM(cx, cy));
                    SendMessageW(g.gui->hwnd(), WM_MOUSEMOVE, MK_MBUTTON,
                                 MAKELPARAM(cx + 90, cy - 70));
                    SendMessageW(g.gui->hwnd(), WM_MBUTTONUP, 0, MAKELPARAM(cx + 90, cy - 70));
                    pumpFor(120);
                    const double end1 = g.app.viewEnd();
                    const float lo1 = g.app.viewLow(), hi1 = g.app.viewHigh();
                    const double wBefore = std::log((double)hi0 / (double)lo0);
                    const double wAfter = std::log((double)hi1 / (double)lo1);
                    const bool timeMoved = std::fabs(end1 - end0) > 1e-3;
                    const bool freqMoved = std::fabs(lo1 - lo0) > 1.0f;
                    const bool kept = std::fabs(wAfter - wBefore) < 0.05;
                    std::printf("  [%s] a diagonal middle-drag moves both axes (%.2f -> %.2f s, %.0f-%.0f -> %.0f-%.0f Hz)\n",
                                (timeMoved && freqMoved && kept) ? "ok  " : "FAIL", end0, end1,
                                (double)lo0, (double)hi0, (double)lo1, (double)hi1);
                    if (!timeMoved || !freqMoved || !kept) ++failures;
                }

                // ---- the bars: one rule, both bars, measured
                {
                    g.app.set(mel::pSpan, 4.0f);
                    pumpFor(80);
                    // zoom the frequency, or the vertical bar has no travel to measure
                    POINT zp = { g.width / 2, guiH / 2 };
                    ClientToScreen(g.gui->hwnd(), &zp);
                    for (int i = 0; i < 4; ++i)
                        SendMessageW(g.gui->hwnd(), WM_MOUSEWHEEL,
                                     MAKEWPARAM(MK_CONTROL, WHEEL_DELTA), MAKELPARAM(zp.x, zp.y));
                    pumpFor(120);

                    for (int which = 0; which < 2; ++which) {
                        const char* name = which ? "vertical" : "horizontal";
                        Gui::BarGeom bg;
                        if (!g.gui->barGeometry(which == 1, bg)) {
                            std::printf("  [FAIL] the %s bar has no geometry\n", name);
                            ++failures;
                            continue;
                        }
                        const float t0 = g.gui->barThumbStart(bg);
                        const float tl = g.gui->barThumbLen(bg);
                        const float frac0 = (t0 + tl * 0.5f) / bg.len;   // the thumb's centre
                        const double range = bg.rangeHi - bg.rangeLo;

                        // 1. holding the thumb does not move the window
                        double lo = 0.0, hi = 0.0;
                        g.gui->barWindowFor(bg, frac0, 0.5f, lo, hi);
                        const bool noJump = std::fabs(lo - bg.winLo) < range * 1e-4
                                            && std::fabs(hi - bg.winHi) < range * 1e-4;
                        std::printf("  [%s] %s: holding the thumb does not jump (%.4f vs %.4f)\n",
                                    noJump ? "ok  " : "FAIL", name, lo, bg.winLo);
                        if (!noJump) ++failures;

                        // 2. a 40 px drag moves exactly 40 px of content
                        double lo1 = 0.0, hi1 = 0.0;
                        g.gui->barWindowFor(bg, frac0 + 40.0f / bg.len, 0.5f, lo1, hi1);
                        const double want = 40.0 / (double)bg.len * range;
                        const double got = hi1 - bg.winHi;
                        const bool exact = std::fabs(got - want) < range * 1e-4;
                        std::printf("  [%s] %s: a 40 px drag moves %.5f (want %.5f)\n",
                                    exact ? "ok  " : "FAIL", name, got, want);
                        if (!exact) ++failures;
                        std::printf("      %s: bar %.0fx%.0f, thumb %.0f px, window %.0f%% of the scale\n",
                                    name, (double)bg.w, (double)bg.h, (double)tl,
                                    100.0 * (bg.winHi - bg.winLo) / range);
                    }

                    // 3. a track click pages one screenful toward the click -- both bars,
                    // through the real mouse path
                    for (int which = 0; which < 2; ++which) {
                        const char* name = which ? "vertical" : "horizontal";
                        Gui::BarGeom bg;
                        if (!g.gui->barGeometry(which == 1, bg)) continue;
                        const float t0 = g.gui->barThumbStart(bg);
                        const float tl = g.gui->barThumbLen(bg);
                        const double span = bg.winHi - bg.winLo;
                        // past the thumb's end, inside the bar
                        const float pixel = std::min(bg.len - 2.0f, t0 + tl + 12.0f);
                        if (pixel <= t0 + tl + 2.0f) continue;   // no track to click there
                        const int px = (int)std::lround(which ? bg.x + bg.w * 0.5f
                                                              : bg.x + pixel);
                        const int py = (int)std::lround(which ? (bg.y + bg.h) - pixel
                                                              : bg.y + bg.h * 0.5f);
                        const double before = which ? (double)g.app.viewLow() : g.app.viewEnd();
                        SendMessageW(g.gui->hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(px, py));
                        SendMessageW(g.gui->hwnd(), WM_LBUTTONUP, 0, MAKELPARAM(px, py));
                        pumpFor(80);
                        const double after = which ? (double)g.app.viewLow() : g.app.viewEnd();
                        // in axis units for the vertical bar
                        Gui::BarGeom after2;
                        double delta = 0.0;
                        if (which) {
                            g.gui->barGeometry(true, after2);
                            delta = after2.winLo - bg.winLo;
                        } else {
                            delta = after - before;
                        }
                        const double page = span * 0.9;
                        const bool paged = std::fabs(delta - page) < span * 0.06;
                        std::printf("  [%s] %s: a track click pages %.4f (one page is %.4f)\n",
                                    paged ? "ok  " : "FAIL", name, delta, page);
                        if (!paged) ++failures;
                    }

                    // 4. same thickness, and clear of the resize band
                    {
                        Gui::BarGeom hb, vb;
                        const bool hs = g.gui->barGeometry(false, hb);
                        const bool vs = g.gui->barGeometry(true, vb);
                        const bool same = hs && vs && std::fabs(hb.h - vb.w) < 0.01f;
                        std::printf("  [%s] both bars are %.1f px thick\n", same ? "ok  " : "FAIL",
                                    hs ? (double)hb.h : -1.0);
                        if (!same) ++failures;
                        const float band = g.gui->edgeBandPx();
                        const bool clear = vs && (vb.x + vb.w) <= (float)g.width - band + 0.5f;
                        std::printf("  [%s] the vertical bar keeps %.1f px clear of the resize band (%.0f px)\n",
                                    clear ? "ok  " : "FAIL",
                                    vs ? (double)((float)g.width - band - (vb.x + vb.w)) : -1.0,
                                    (double)band);
                        if (!clear) ++failures;
                    }
                }
            }
        }

        std::printf("%s (%d failure%s)\n", failures == 0 ? "PASS" : "FAIL", failures,
                    failures == 1 ? "" : "s");
        if (argv) LocalFree(argv);
        g.gui->destroy();
        g.gui.reset();
        g.app.stopAnalysis();
        CoUninitialize();
        ExitProcess(failures == 0 ? 0 : 1);
    }

    if (!g.probePath.empty()) {
        const bool ok = probeWindow(g.probePath);
        shellLog("probe %s", ok ? "written" : "FAILED");
        if (argv) LocalFree(argv);
        g.app.suppressSettingsSave(true);
        if (g.gui) g.gui->destroy();
        g.gui.reset();
        g.app.stopAnalysis();
        CoUninitialize();
        ExitProcess(ok ? 0 : 1);
    }

    if (headless) {
        if (shotW <= 0) shotW = editorW;
        if (shotH <= 0) shotH = editorH;
        const bool ok = renderShot(audio, ref, midi, shotPath, startSec, spanSec, shotW, shotH);
        if (argv) LocalFree(argv);
        g.gui->destroy();
        g.gui.reset();
        g.app.stopAnalysis();
        CoUninitialize();
        ExitProcess(ok ? 0 : 1);
    }

    // Windows 11 rounds a borderless window's corners and draws its own hairline there.
    // Both are wrong for this design (no radius, one own 1px rule) and both change what
    // the edge looks like between repaints.
    if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll")) {
        using SetAttr = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
        // MARGINS lives in dwmapi.h, which this build does not include
        struct Margins { int left, right, top, bottom; };
        using Extend = HRESULT(WINAPI*)(HWND, const Margins*);
        if (auto setAttr = (SetAttr)GetProcAddress(dwm, "DwmSetWindowAttribute")) {
            const DWORD noRound = 1; // DWMWCP_DONOTROUND: this design has no radius
            setAttr(g.hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &noRound, sizeof(noRound));
            // DWM's frame line IS the window's border, painted in the theme's rule colour
            // so the app does not need a second line inside it.
            applyDwmBorderColour();
            const DWORD ncOn = 2; // DWMNCRP_ENABLED: frame rendering, and with it the shadow
            setAttr(g.hwnd, 2 /* DWMWA_NCRENDERING_POLICY */, &ncOn, sizeof(ncOn));
        }
        if (auto extend = (Extend)GetProcAddress(dwm, "DwmExtendFrameIntoClientArea")) {
            const Margins m = { 1, 1, 1, 1 };
            extend(g.hwnd, &m);
        }
    }
    // The standard open animation. A window that draws its own caption gets none from
    // DWM, so it asks for the same blend the shell uses for its own windows.
    AnimateWindow(g.hwnd, 150, AW_BLEND | AW_ACTIVATE);
    ShowWindow(g.hwnd, SW_SHOW);
    UpdateWindow(g.hwnd);
    shellLog("view at start: end=%.3f lo=%.1f hi=%.1f playhead=%.3f span=%.3f",
             g.app.viewEnd(), (double)g.app.viewLow(), (double)g.app.viewHigh(), g.app.playhead(),
             (double)g.app.get(mel::pSpan));

    if (!audio.empty()) {
        OfflineSource src;
        std::wstring error;
        if (loadAudioFile(audio, src, error)) {
            const std::wstring name = baseName(src.path);
            g.app.setAudioFile(std::move(src));
            g.player.open(g.app.audioFile(), error);
            SetWindowTextW(g.hwnd, (L"Mel Scope - " + name).c_str());
        } else {
            setStatus(L"Could not open that file: " + error);
        }
    }
    if (!ref.empty()) {
        OfflineSource r;
        std::wstring error;
        if (loadAudioFile(ref, r, error)) g.app.setReferenceFile(std::move(r));
    }
    if (!midi.empty()) {
        std::vector<mel::MidiNote> notes;
        std::wstring error;
        if (loadMidiFile(midi, notes, error)) g.app.setNoteFile(std::move(notes));
    }
    if (argv) LocalFree(argv);
    if (g.gui) SetFocus(g.gui->hwnd());

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    shellLog("view at exit: end=%.3f lo=%.1f hi=%.1f playhead=%.3f span=%.3f",
             g.app.viewEnd(), (double)g.app.viewLow(), (double)g.app.viewHigh(), g.app.playhead(),
             (double)g.app.get(mel::pSpan));
    g.player.closeDocument();
    if (g.gui) {
        g.gui->destroy();
        g.gui.reset();
    }
    g.app.stopAnalysis();
    CoUninitialize();
    return 0;
}
