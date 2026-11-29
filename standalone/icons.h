// icons.h -- Google Material Symbols Sharp, as vectors.
//
// The design system (AI-Agent-Skills/VDLT-design/DESIGN.md §11) allows exactly one
// icon source -- Google Material Symbols Sharp -- and no hand-drawn glyphs. The font
// build of that set would need a binary download and a ligature shape; the outlines
// below are the same glyphs, taken from the official SVGs
// (material-design-icons/symbols/web/<name>/materialsymbolssharp/<name>_24px.svg) and
// drawn as paths, so what appears is Google's drawing and not an approximation of it.
#pragma once

#include "Theme.h"

#include <gdiplus.h>

namespace melscope {
namespace icons {

// 24 x 24 glyphs on Material's 960-unit grid (the SVG viewBox is "0 -960 960 960").
extern const char* const kVolumeUp;
extern const char* const kVolumeOff;
extern const char* const kPlayArrow;
extern const char* const kPause;
extern const char* const kStop;
extern const char* const kCheck;

// Draws one glyph to fill `box` (the box usually holds 16-20 px of icon inside it).
void draw(Gdiplus::Graphics& g, const char* pathData, Gdiplus::RectF box, Gdiplus::ARGB colour);

} // namespace icons
} // namespace melscope
