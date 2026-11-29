// midifile.h -- a Standard MIDI File read as notes on the file's own clock.
//
// The plug-in listens to live MIDI; the standalone has to read a .mid instead. Only
// note on/off and tempo matter here: the notes are drawn under the spectrum, nothing
// is played.
#pragma once

#include "MelCore.h"

#include <string>
#include <vector>

namespace melscope {

// Absolute note times in seconds, merged from every track and sorted. `error` is a
// sentence for the user when the file cannot be read.
bool loadMidiFile(const std::wstring& path, std::vector<mel::MidiNote>& out, std::wstring& error);

} // namespace melscope
