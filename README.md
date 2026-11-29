# Mel Scope

A mel spectrogram and harmonic-trace display, for Windows x64. It runs three ways from
one codebase:

* **CLAP** and **VST3** — the plug-in, drawing a live stream inside a DAW as it plays.
* **standalone** (`MelScope.exe`) — the same editor over a **file**: the take is analysed
  once and browsed, with a transport that plays it, and the sidechain input and the MIDI
  are files too.

Audio passes through bit-exactly in the plug-ins and is only ever listened to; the
standalone never feeds the analysis in real time.

![Mel Scope](docs/screenshots/harmonic-traces-dark.png)

Display = Harmonics (default) is the intended view for a vocal or any single pitched
source. The analyser finds spectral peaks (local maxima in dB, each refined with a
parabola across its three bins), keeps the ones within 30 dB of the frame's loudest
peak, and draws them on the pitch axis as lines a few pixels thick. Underneath sits the
ordinary mel spectrum at roughly a third of the brightness, so breaths, noise and
consonants still show as context.

Display = Spectrum draws the plain mel spectrogram with no peak tracing, for general
material where you want everything at once.

## Install

Build it (below), or take the
[latest release](https://github.com/wik-wav/mel-scope/releases/latest), which ships the
plug-in builds in one zip.

* **CLAP** - `MelScope.clap` is a single file. Put it wherever your host scans for CLAP
  plug-ins.
* **VST3** - `MelScope.vst3` is a bundle *folder*. Copy the whole folder into your VST3
  folder (normally `C:\Program Files\Common Files\VST3`) and rescan.
* **Standalone** - `MelScope.exe` is one file; there is nothing to install, no runtime
  DLLs and no audio driver of its own.

Windows 10/11 x64.

![Frozen, with the readout](docs/screenshots/frozen-readout.png)

## Using the plug-in

**Settings** (top left) opens the control panel; the wheel scrolls it when the window is
short. Drag a row to change it, double-click to reset it, click a value to type a
number, click a row with a chevron for its menu. **Help** opens a sheet with every
control and key binding.

On the plot: wheel zooms the time span, **Ctrl+wheel** zooms the frequency axis around
the pointer, **Shift+wheel** changes the spectrum range, and dragging pans while zoomed.
With the pointer over the piano keys, a plain wheel zooms frequency too.

**Full range** resets the frequency range to the whole spectrum and clears any zoom.
**Freeze** holds the current image while you keep working on it; the parameters that
would rebuild the analyser are greyed out until you unfreeze.

Played **MIDI notes** are drawn behind the spectrum as bands one semitone tall at their
own pitch, so the note you played lines up with what the analyser shows; the stronger
the spectrum there, the more the band fades behind it. **MIDI notes** in the panel sets
their strength, 0 turns them off. MIDI passes through untouched, like the audio.

Every control is also a host parameter, so it can be automated and is saved with the
project. **Save preset** / **Load preset** write and read the whole setup as a file, and
the last used settings are restored automatically
(`%APPDATA%\MelScope\settings.ini`).

## Using the standalone

`MelScope.exe` opens the same editor with a title bar and a transport around it. The
editor is the plug-in's own code, so every control, colour and readout is the same; what
a host would otherwise provide is here:

* **The Mel Scope menu** is the leftmost cell of the title bar: about, **audio settings**,
  **restart as administrator** and the help sheet. Then Settings (the control panel), File,
  Playback and View.
* **The File menu** opens the audio, a **reference** (the plug-in's sidechain input) and
  a **MIDI** file, closes the last two, and saves the picture as PNG. Dropping a file on
  the window does the same - Ctrl-drop makes it the reference. The menus behave like a
  window menu bar: once one is open, moving across the cells switches to that menu.
* **The canvas is a transport, and nothing else.** Click it to put the playhead where you
  clicked; it does not drag and does not scrub.
* **Middle-drag pans freely in two dimensions** - time and frequency together, in any
  direction, diagonal included; the point under the pointer stays under it. It is the only
  gesture that moves both axes at once, and it never collides with the click that places the
  playhead.
* **Two real scrollbars move the view**, and they behave identically: click the track to
  page one screenful toward the click, press and drag the track to scroll continuously,
  drag the thumb to move the window (grabbing the thumb never jumps it). The bar under the
  canvas scrolls time; the bar on the right scrolls the frequency range and is drawn once
  that range is zoomed in.
* **The wheel** scrolls through the take, **Shift+wheel** scrolls the frequency range up
  and down, **Alt+wheel** zooms the time span and **Ctrl+wheel** zooms the frequency range
  around the pointer. Over the piano keyboard, plain wheel zooms the frequency axis.
* **Audio settings** (`Mel Scope -> Audio settings...`, or Ctrl+,) is a sheet over the
  window: the output device by name, a buffer of 10/20/40/80 ms, and what the stream
  actually opened - device, sample rate, frame count. Changing either reopens the stream
  at the current position and resumes if it was playing.
* **The action bar** has play / pause, stop, the whole file as a timeline (click or drag
  to seek), the running time, loop, Full range and the volume button. Space plays and
  pauses, Left/Right step a second, Home/End jump to the ends.
* **The whole file is analysed once**, so changing an analysis parameter re-reads the
  file instead of clearing a history, and the previous image stays on screen until the
  new one is ready. A 6-minute stereo take takes a couple of seconds.
* **Settings live in the plug-in's own file**, so both builds open with the same colours,
  ranges and UI scale, and opening a file never rewrites those values.

Formats: WAV is read directly (PCM 8/16/24/32 and float 32/64, any sample rate); MP3,
FLAC, M4A/AAC, OGG/Vorbis and WMA go through Windows Media Foundation. Playback is
WASAPI shared mode by default, and any output device may be chosen in the audio settings.

Saving never needs administrator rights. A save tries the folder you chose, then
`%LOCALAPPDATA%\Mel Scope`, then `%TEMP%\Mel Scope`; if a folder refuses the file it says
which folder and why, says where the file went if it fell back, and offers to restart the
app with administrator rights when that is the only way to use the folder you picked.

![Mel Scope standalone](docs/screenshots/standalone.png)

## Building

Windows x64 with MinGW-w64 GCC; no CMake, no framework. Download the toolchain into
`_tools/` (it is not versioned) - MinGW-w64 GCC, and the
[CLAP](https://github.com/free-audio/clap) headers under `_tools/clap/include/` - then:

```
powershell -ExecutionPolicy Bypass -File build.ps1        # -> dist\MelScope.clap, dist\MelScope.exe
```

The VST3 build also needs the [VST3 SDK](https://github.com/steinbergmedia/vst3sdk) in
`_tools/`:

```
git clone --depth 1 --recurse-submodules --shallow-submodules `
    https://github.com/steinbergmedia/vst3sdk.git _tools/vst3sdk
powershell -ExecutionPolicy Bypass -File vst3/build-vst3.ps1    # -> dist\MelScope.vst3
```

All three shells share the engine and the editor in `src/`: `MelCore` (DSP and
rendering), `App` (parameters, persistence, the offline document), `Gui` (the editor),
`Theme` (palette, type and the drawing primitives). `Plugin.cpp` is the CLAP plumbing,
`vst3/` the VST3 wrapper, `standalone/` the app — its file inputs, decoders, transport,
window chrome and the Material Symbols icons.

`vst3/build-vst3.ps1` caches the Steinberg SDK objects but recompiles this repository's
own sources on every run: the cache compares each `.cpp` with its `.o`, so it cannot see
a header change, and an object built against an older `App`/`Gui` layout links into a
binary that corrupts the heap. The 4-file recompile is the cheap end of that trade.

### The window frame

The standalone draws its own chrome, so it needs a window that behaves like a framed one
while showing nothing of a standard frame. Two details are load-bearing:

* **The style keeps `WS_CAPTION`** while `WM_NCCALCSIZE` collapses the non-client area.
  DWM gives a drop shadow only to a window it considers captioned; a bare
  `WS_POPUP | WS_THICKFRAME` gets none.
* **One pixel of the frame is left in place** (`rgrc[0]` inset, `WVR_REDRAW`) and the frame
  is extended into the client (`DwmExtendFrameIntoClientArea(1,1,1,1)`). DWM draws the
  shadow only while a frame line still exists; making the client exactly the window removes
  the line, and the shadow goes with it. This is the recipe
  [Qt-Nice-Frameless-Window](https://github.com/Bringer-of-Light/Qt-Nice-Frameless-Window)
  documents — "leave 1 pixel of border untouched, so the OS can draw a nice shadow".

The consequence for layout code: **the client is not the window** — it is 2 px smaller in
each direction. `windowSizeForClient()` measures that difference from the live window
rather than assuming it; sizing the window with client dimensions (easy to do by accident)
makes it creep smaller on every fit, and each of those resizes dismisses an open menu.

The border is that same DWM frame line, recoloured through `DWMWA_BORDER_COLOR` to the
theme's rule (light theme: `#D7D9D7`), so the visible edge is **one pixel all the way
round** — the app does not draw a second line inside it. Maximised, the client takes the
whole window instead: there is no shadow to keep alive and no edge to resize, and DWM draws
that 1 px in a colour of its own there (a light hairline round a dark window).

The *grab* band is separate and much wider (7 px): the editor child covers the canvas edge to
edge, so it answers `WM_NCHITTEST` with `HTTRANSPARENT` near its sides and the shell's own
hit test runs, which is what lets the window be resized by grabbing the canvas as well as the
bars. The caption buttons are edge to edge (full bar height, flush to the top-right corner),
a click on one is a click on the button rather than a grab at the top edge, and hover state is
cleared on `WM_MOUSELEAVE` so a highlight never outlives the pointer. Opening and closing use
the standard blend (`AnimateWindow`), since a window that draws its own caption gets no
open/close animation from DWM.

### Settings and defaults

Defaults live in `mel::paramDefs()` (shared by all three shells) and currently encode the
owner's working setup: FFT 2048 at 93.75 % overlap, 10 Hz–24 kHz, 120 dB spectrum / 68 dB peak
range, ceiling −21.95 dB, 5.13 s span, dark theme, Ice, gamma 2.06, tilt +0.25 dB/oct, grain
0.34, key guides 0.35, MIDI notes 44 %, reference at 100 % with no reference spectrum, and
legend on. **`freeze` stays off**: a frozen default would start the plug-in not scrolling,
which is the one thing it is there to do.

Preferences are written to `%APPDATA%\MelScope\settings.ini`, then `%LOCALAPPDATA%`, then next
to the executable — and re-saved on every exit, including the first run (it used to save only
if a file had been *loaded*, so a fresh install never wrote one). `MELSCOPE_SETTINGS_DIR`
overrides the folder, which makes a portable install possible and lets the check write to a
scratch folder instead of the real preferences.

The border is that same DWM frame line, recoloured through `DWMWA_BORDER_COLOR` to the
theme's rule (light theme: `#D7D9D7`), so the visible edge is **one pixel all the way
round** — the app does not draw a second line inside it. The *grab* band is separate and
much wider (7 px): the editor child covers the canvas edge to edge, so it answers
`WM_NCHITTEST` with `HTTRANSPARENT` near its sides and the shell's own hit test runs,
which is what lets the window be resized by grabbing the canvas as well as the bars.

The caption buttons are edge to edge (full bar height, flush to the top-right corner) and a
click on one is a click on the button, not a grab at the top edge; the corners and the sides
still resize. Opening and closing use the standard blend (`AnimateWindow`), since a window
that draws its own caption gets no open/close animation from DWM.

## Tests

```
build\selftest.exe                                   # analysis maths across rates and FFT sizes
build\hosttest.exe build\MelScope.clap               # loads the CLAP like a host
build\hosttest.exe build\MelScope.clap --gui out.bmp # ...and screenshots the editor
build\standalone_check.exe doc  <file.wav> [--ref]   # the offline document: frames, playhead rules
build\standalone_check.exe play <file.wav>           # opens WASAPI and checks the transport moves
build\standalone_check.exe audio <file>              # what the decoder saw
build\MelScope.exe --window-check [<file>]           # frame, hit tests, menus, maximise, scroll
build\MelScope.exe --probe out.png [<file>]          # capture the real window and its shadow
powershell -ExecutionPolicy Bypass -File vst3/build-vst3.ps1 -RunTests
```

`MelScope.exe --shot out.png <audio> [--ref f] [--midi f] [--start s] [--span s]` renders
the whole window headlessly, which is how the standalone's chrome is checked.

## License

0BSD - see `LICENSE`. Third-party obligations (the embedded font, the Material Symbols
icon outlines, the CLAP headers, and the Steinberg SDK terms that apply to a compiled
VST3 build) are in `THIRD-PARTY.md`.
