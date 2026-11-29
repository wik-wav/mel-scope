# Mel Scope 1.4.1 - the standalone application
## Download

* **[MelScope-1.4.1-win64.zip](https://github.com/wik-wav/mel-scope/raw/refs/tags/v1.4.1/release/MelScope-1.4.1-win64.zip)** -
  the standalone **and** the CLAP and VST3 plug-ins (recommended).
* **[MelScope-1.4.1-standalone-win64.zip](https://github.com/wik-wav/mel-scope/raw/refs/tags/v1.4.1/release/MelScope-1.4.1-standalone-win64.zip)** -
  `MelScope.exe` on its own.

Both are also attached below as release assets. The archives are committed in
[`release/`](https://github.com/wik-wav/mel-scope/tree/v1.4.1/release), which is why they exist in
the tag as well as on this page.

MelScope.exe takes the plug-in's editor and runs it over a **file**: the take is analysed
once and browsed, with a transport that plays it, the sidechain input as a reference file,
and MIDI notes as a file. Every control, colour, gradient and setting is the plug-in's own
code, so both builds look and behave the same.

## Standalone

* **File** - open audio (WAV natively, MP3/FLAC/M4A/OGG/WMA through Media Foundation),
  a reference, MIDI notes; drop files on the window (Ctrl-drop makes it the reference);
  save the picture as PNG.
* **Window** - a borderless shell that keeps DWM's drop shadow, square corners and one
  visible 1 px border, maximises to the work area at any resolution, and animates open and
  closed. The title bar is a row of menu cells; once a menu is open, moving across the cells
  switches to that menu, with the composited popup and its motion.
* **Two real scrollbars**, one implementation for both: click the track to page, press and
  drag the track to scroll continuously, drag the thumb to move the window - and grabbing
  the thumb never jumps it. Time under the canvas, frequency on the right.
* **Shift+wheel scrolls the frequency range**, wheel scrolls time, Alt+wheel zooms the time
  span, Ctrl+wheel zooms the frequency axis around the pointer.
* **Audio settings** (Mel Scope menu, or Ctrl+,) - output device by name, a 10/20/40/80 ms
  buffer, and what the stream actually opened. Switching either reopens the stream at the
  current position and resumes if it was playing.
* **Saving needs no administrator rights**: the chosen folder, then `%LOCALAPPDATA%\Mel Scope`,
  then `%TEMP%\Mel Scope`, with a message that says where the file went - and an offer to
  restart the app elevated when a folder genuinely requires it.

## Plug-ins

CLAP and VST3 are unchanged in behaviour: a live stream, the plot itself pans on a left
drag, Shift+wheel stays the parameter wheel, and audio passes through bit-exactly.

## Also in this build

* The reference input draws its own spectrum and wash.
* Freeze / reference desync fixed; wash flicker fixed.
* Defaults are the owner's own preferences (dark theme, the analysed ranges and colours
  shipped as the starting point).
* The help sheet now documents both shells accurately - the standalone's scrollbars and
  wheel gestures, and the plug-in's plot drag.

## Assets

* `MelScope.clap` - single-file CLAP plug-in.
* `MelScope.vst3` - VST3 bundle folder (copy the whole folder).
* `MelScope.exe` - the standalone.
* `MelScopeRef.*` - the older reference-only builds, kept for existing projects.
