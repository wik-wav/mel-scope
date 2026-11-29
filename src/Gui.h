// Gui.h -- Win32 + GDI+ editor window for the mel spectrogram.
#pragma once

#include "App.h"

#include <windows.h>

// GDI+ needs the COM property-id types, which windows.h does not pull in on its own.
#include <objidl.h>
#include <propidl.h>
#include <gdiplus.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace melscope {

class Gui {
public:
    explicit Gui(App& app);
    ~Gui();

    // All of these run on the host's main (GUI) thread.
    bool create(HWND parent, int width, int height);
    void setResizeCallback(std::function<void()> cb) { onScaleResize_ = std::move(cb); }
    void destroy();
    void show();
    void hide();
    void setSize(int width, int height);
    void getSize(int& width, int& height) const { width = wantW_; height = wantH_; }
    void setScale(double s);
    HWND hwnd() const { return hwnd_; }
    void markDirty() { dirty_ = true; }
    // Shell-facing: a one-line message in the header (file loaded, error, ...), and
    // the sheet and the panel, which a standalone opens from its own chrome instead
    // of from buttons inside the editor.
    void showStatus(const std::string& text) { setStatus(text); }
    void showHelp(bool on) { showHelp_ = on; helpScroll_ = 0.0f; dirty_ = true; }
    bool helpOpen() const { return showHelp_; }
    // Opens the list of one parameter's choices. Public because the shell's --shot and its
    // check both need a picture of an open list, and nothing else can reach it.
    void openDropdown(int pid);
    void closeDropdown();
    void openPanel(bool on)
    {
        showPanel_ = on;
        if (on) showHelp_ = false;
        dirty_ = true;
    }
    bool panelOpen() const { return showPanel_; }

private:
    struct Row {
        int pid = -1;      // parameter id, or -1 for a group header
        float y = 0, h = 0;
        std::string title;
    };
    struct Dropdown {
        bool open = false;
        int pid = -1;
        int hover = -1;
        std::vector<int> items;
        float x = 0, y = 0, w = 0, itemH = 0;
    };

    static LRESULT CALLBACK wndProc(HWND, UINT, WPARAM, LPARAM);
    LRESULT handle(UINT msg, WPARAM wp, LPARAM lp);

    void layout();
    double timeAtX(int x) const;
    // both bars, one thickness: 5 px more than before
    static float barThickness(float scale) { return 11.0f * scale; }
    // the plot's frequency axis, as the bars speak it (linear / mel / log)
    float axisOf(float hz) const;
    float hzOf(float axis) const;

    // thin compatibility wrappers for the drawing code and the checks
    bool scrollBarRect(float& x, float& y, float& w, float& h) const;
    void scrollThumb(float& x, float& w) const;
    bool freqThumbRect(float& x, float& y, float& w, float& h) const;
    void viewEndRange(double& lo, double& hi) const;
    void freqBarRange(float& lo, float& hi) const;
    double viewEndForThumbX(float x, float grab) const;
    void scrollFrequencyTo(float y, float grab = 0.5f);

public:
    // The window's right edge that keeps the moment under `frac` (0 at the right edge,
    // 1 at the left) fixed while the time span changes. Split out because it is the whole
    // rule and it can be checked without a mouse.
    static double anchoredViewEnd(double viewEnd, double oldSpan, double newSpan, double frac);
    // the two halves of the middle-drag pan, as pure rules, so the mapping can be checked
    // without a mouse
    static double pannedViewEnd(double viewEndAtStart, double span, double plotWidth, int dx);
    static mel::FrequencyRange pannedFrequency(float lo, float hi, float bandLo, float bandHi,
                                               int axis, float travelPx, int dy);
    // the window edge's resize band: nothing else may claim pixels inside it
    float edgeBandPx() const;

    // ---- scrollbars: ONE implementation, used by both bars -------------------------
    // A bar is a rectangle, the length it scrolls over, the range it spans and the window
    // inside that range. "Pixel 0" is the bar's START: its left edge for the horizontal bar
    // and its BOTTOM edge for the vertical one, so the same arithmetic serves both and they
    // cannot drift apart again.
    struct BarGeom {
        bool vertical = false;
        float x = 0, y = 0, w = 0, h = 0;  // the bar's rectangle, client coords
        float len = 0;                     // length along the scroll axis, pixels
        double rangeLo = 0, rangeHi = 1;   // the content the bar spans
        double winLo = 0, winHi = 1;       // the visible window, inside that range
    };
    bool barGeometry(bool vertical, BarGeom& g) const;
    float barThumbStart(const BarGeom& g) const;
    float barThumbLen(const BarGeom& g) const;
    // the pure rule: where the window starts, as a fraction of the range, when the pointer is
    // at `frac` of the bar holding `grab` of the thumb (0..1)
    static float barStartFraction(float frac, float grab, float thumbShare);
    void barWindowFor(const BarGeom& g, float frac, float grab, double& winLo,
                      double& winHi) const;
    void applyBarWindow(const BarGeom& g, double winLo, double winHi);
    // press / drag / release -- one path for both bars
    bool barPress(int x, int y);
    void barDrag(int x, int y);
    void barRelease();

    // Where the top of the vertical bar's thumb lands, as a fraction from the top: the whole
    // grab rule in one place. grab is where the press landed inside the thumb (0..1), or
    // negative for a click on the track, which centres the window instead of holding it.
    static float freqPanFraction(float pointerFrac, float grab, float windowFrac);

private:
    void ensureBuffer();
    void paint();
    void drawPanel();
    void drawHeader();
    void drawLegend(Gdiplus::Graphics& g);
    void drawGridOverlay();
    void drawDropdown();
    void drawHelp();
    void helpCard(float& x, float& y, float& w, float& h) const;
    void drawKeyboard();
    void collectKeyGuides(std::vector<int>& rows, std::vector<int>& boosts);
    int rowAt(int x, int y) const;
    int dropdownItemAt(int x, int y) const;
    void beginDrag(int pid, int mx);
    void updateDrag(int mx);
    void setStatus(const std::string& text);
    // host DPI scale times the user's UI scale parameter
    void applyUserScale();

    void zoomFrequency(int mouseY, int wheelDelta);
    // Shift+wheel: move the frequency window up or down, keeping its width.
    void scrollFrequencyBy(int notches);
    // Middle-drag: the free 2D pan. `applyMiddlePan` moves both axes from the snapshot taken
    // when the button went down, so a diagonal drag is one gesture and neither axis drifts.
    void applyMiddlePan(int x, int y);

    void panBarRect(float& x, float& y, float& w, float& h) const;
    void clampView();
    void panViewTo(float mouseY);
    void savePresetDialog();
    void loadPresetDialog();
    bool buttonRect(int index, float& x, float& y, float& w, float& h) const;
    bool rowBlocked(int pid) const;
    bool paramEditable(int pid) const;
    void beginEdit(int pid);
    void commitEdit();
    void cancelEdit();
    int editPid_ = -1;
    int editPendingPid_ = -1; // pressed on the value: click types, drag slides
    int editPendingX_ = 0;
    std::string editText_;
    bool editFresh_ = false;
    void stepperRects(float rowY, float rowH, float innerX, float innerW, float* out) const;
    void formatValue(int pid, float v, char* out, int cap) const;

    App& app_;
    HWND hwnd_ = nullptr;
    int width_ = 0, height_ = 0;   // physical pixels
    int wantW_ = 1180, wantH_ = 720; // requested (physical)
    float scale_ = 1.0f;      // effective: host scale * UI scale parameter
    float hostScale_ = 1.0f;  // what the host reported
    bool scaleResizePending_ = false;
    unsigned long long scaleResizeAt_ = 0;
    std::function<void()> onScaleResize_;

    HDC memDC_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HBITMAP oldBitmap_ = nullptr;
    void* pixels_ = nullptr;
    int bufW_ = 0, bufH_ = 0;

    // layout (physical px)
    int pad_ = 14, headerH_ = 42, panelW_ = 290, rowH_ = 26, groupH_ = 26;
    int plotX_ = 0, plotY_ = 0, plotW_ = 0, plotH_ = 0;
    int keysW_ = 44; // piano gutter on the left of the plot
    int gearX_ = 0, gearY_ = 0, gearW_ = 0, gearH_ = 0;
    int freezeX_ = 0, freezeY_ = 0, freezeW_ = 0, freezeH_ = 0;
    int rangeX_ = 0, rangeY_ = 0, rangeW_ = 0, rangeH_ = 0;
    int helpX_ = 0, helpY_ = 0, helpW_ = 0, helpH_ = 0;
    bool showHelp_ = false;
    float helpScroll_ = 0.0f;
    float helpContent_ = 0.0f;
    float helpView_ = 0.0f;
    std::string statusMsg_;
    double statusUntil_ = 0.0;
    bool showPanel_ = false;
    float scrollY_ = 0.0f;
    float contentH_ = 0.0f;
    int panelX_ = 0, panelY_ = 0, panelH_ = 0;
    int buttonY_ = 0, buttonH_ = 0;
    int listBottom_ = 0;
    std::vector<Row> rows_;
    std::vector<mel::MidiNote> notes_; // snapshot handed to the renderer

    int hoverRow_ = -1, dragPid_ = -1, hoverX_ = -1, hoverY_ = -1;
    bool dirty_ = true;
    float shownFmin_ = 30.0f, shownFmax_ = 1500.0f; // what is on screen (the view window)
    float viewFmin_ = 30.0f, viewFmax_ = 1500.0f;    // zoom window inside the analysed range
    float bankFmin_ = 30.0f, bankFmax_ = 1500.0f;    // the range the mel bank was built for
    bool viewReady_ = false;
    bool offlineChrome_ = false; // the layout currently drawn for a shell-owned chrome
    bool documentOpen_ = false;  // ...and whether a scrollbar belongs under the canvas
    bool keepView_ = false;
    float reqFmin_ = 30.0f, reqFmax_ = 1500.0f;
    // The canvas is a transport: a click places the playhead. Moving the view is the bars'
    // job (see scrollFrequencyTo / viewEndForThumbX).
    // middle-drag pan: the snapshot taken when the button went down
    bool midPan_ = false;
    double midPanEnd_ = 0.0;
    float midPanLo_ = 0.0f;
    float midPanHi_ = 0.0f;
    int midPanX_ = 0;
    int midPanY_ = 0;
    // The plug-ins' own gesture: a left drag on the plot pans the frequency window.
    bool panDrag_ = false;
    float panStartY_ = 0.0f;
    float panStartLo_ = 0.0f;
    float panStartHi_ = 0.0f;
    // the one bar drag, whichever bar it is: -1 none, 0 horizontal, 1 vertical
    int barDragWhich_ = -1;
    float barGrab_ = 0.5f;     // where inside the thumb the press landed, 0..1
    bool barTrackPress_ = false;  // pressed the track: a click pages, a drag follows
    float barPressAt_ = 0.0f;     // the press pixel, to tell a click from a drag
    // the horizontal scrollbar under the canvas, in a file
    int scrollH_ = 0;




    int shownBands_ = 0, shownFft_ = 0, shownHop_ = 0;
    int curAxis_ = 0;
    bool plotLight_ = false;
    int dragStartX_ = 0;
    float dragStartValue_ = 0;
    // what the last frame actually showed, so a click maps to the time it points at
    double shownNow_ = 0.0;
    double shownSpan_ = 1.0;
    double lastPaintMs_ = 0;
    double lastPaintTime_ = 0;
    double fps_ = 0;

    Dropdown dropdown_;

    std::unique_ptr<struct GdiResources> res_;
};

} // namespace melscope
