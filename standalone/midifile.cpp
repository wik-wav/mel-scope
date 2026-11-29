// midifile.cpp -- Standard MIDI File -> notes with absolute times in seconds.
#include "midifile.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

namespace melscope {
namespace {

unsigned be32(const unsigned char* p)
{
    return ((unsigned)p[0] << 24) | ((unsigned)p[1] << 16) | ((unsigned)p[2] << 8) | p[3];
}

unsigned be16(const unsigned char* p) { return ((unsigned)p[0] << 8) | p[1]; }

// Reads a variable-length quantity; advances p. Returns 0 when the stream ends.
unsigned readVar(const unsigned char*& p, const unsigned char* end)
{
    unsigned v = 0;
    for (int i = 0; i < 4 && p < end; ++i) {
        const unsigned char b = *p++;
        v = (v << 7) | (b & 0x7F);
        if (!(b & 0x80)) break;
    }
    return v;
}

} // namespace

bool loadMidiFile(const std::wstring& path, std::vector<mel::MidiNote>& out, std::wstring& error)
{
    out.clear();
    error.clear();

    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) {
        error = L"could not open the file";
        return false;
    }
    std::vector<unsigned char> d;
    {
        std::fseek(f, 0, SEEK_END);
        const long n = std::ftell(f);
        std::fseek(f, 0, SEEK_SET);
        if (n > 0) {
            d.resize((size_t)n);
            if (std::fread(d.data(), 1, (size_t)n, f) != (size_t)n) d.clear();
        }
    }
    std::fclose(f);

    if (d.size() < 14 || std::memcmp(d.data(), "MThd", 4) != 0) {
        error = L"not a Standard MIDI File";
        return false;
    }
    const int division = (int)be16(&d[12]);
    const bool smpte = (division & 0x8000) != 0;
    const double smpteRate = smpte ? (double)(256 - ((division >> 8) & 0xFF)) : 0.0;
    const int ticksPerQuarter = smpte ? 0 : (division & 0x7FFF);
    if (!smpte && ticksPerQuarter <= 0) {
        error = L"the MIDI header has no usable time division";
        return false;
    }
    double usPerQuarter = 500000.0; // default tempo until a tempo event says otherwise

    size_t pos = 8 + be32(&d[4]);
    while (pos + 8 <= d.size()) {
        if (std::memcmp(&d[pos], "MTrk", 4) != 0) {
            const unsigned size = be32(&d[pos + 4]);
            if (size == 0) break;
            pos += 8 + size;
            continue;
        }
        const size_t len = be32(&d[pos + 4]);
        const unsigned char* p = d.data() + pos + 8;
        const unsigned char* end = p + std::min(len, d.size() - (pos + 8));
        double t = 0.0;
        unsigned char running = 0;
        std::vector<std::pair<int, double>> held; // pitch -> start time
        while (p < end) {
            const unsigned delta = readVar(p, end);
            t += smpte ? (double)delta / smpteRate : (double)delta * usPerQuarter / 1e6 / (double)ticksPerQuarter;
            if (p >= end) break;
            unsigned char status = *p;
            if (status & 0x80) {
                ++p;
                if (status < 0xF0) running = status;
            } else {
                status = running;
                if (!status) break; // running status with nothing to run
            }
            const unsigned char hi = status & 0xF0;
            if (hi == 0x90 || hi == 0x80) {
                if (p + 1 >= end) break;
                const int pitch = p[0], velocity = p[1];
                p += 2;
                if (hi == 0x90 && velocity > 0) {
                    held.push_back({ pitch, t });
                } else {
                    // Note off: release the most recent note at this pitch.
                    for (size_t i = held.size(); i-- > 0;) {
                        if (held[i].first == pitch) {
                            mel::MidiNote n;
                            n.pitch = pitch;
                            n.start = held[i].second;
                            n.end = std::max(t, held[i].second);
                            out.push_back(n);
                            held.erase(held.begin() + (long)i);
                            break;
                        }
                    }
                }
            } else if (hi == 0xC0 || hi == 0xD0) {
                p += 1;
            } else if (hi == 0xE0 || hi == 0xA0 || hi == 0xB0) {
                p += 2;
            } else if (status == 0xFF) {
                if (p >= end) break;
                const unsigned char meta = *p++;
                const unsigned l = readVar(p, end);
                if (meta == 0x51 && l == 3 && p + 3 <= end)
                    usPerQuarter = (double)(((unsigned)p[0] << 16) | ((unsigned)p[1] << 8) | (unsigned)p[2]);
                p += std::min<size_t>(l, (size_t)(end - p));
            } else if (status == 0xF0 || status == 0xF7) {
                const unsigned l = readVar(p, end);
                p += std::min<size_t>(l, (size_t)(end - p));
            } else {
                p += 2; // system common we do not use
            }
        }
        // A note still held at the end of the track runs to the end of that track.
        for (const auto& h : held) {
            mel::MidiNote n;
            n.pitch = h.first;
            n.start = h.second;
            n.end = std::max(t, h.second);
            out.push_back(n);
        }
        pos = (size_t)(end - d.data());
    }

    std::sort(out.begin(), out.end(), [](const mel::MidiNote& a, const mel::MidiNote& b) {
        if (a.start != b.start) return a.start < b.start;
        return a.pitch < b.pitch;
    });
    if (out.empty()) {
        error = L"the MIDI file holds no notes";
        return false;
    }
    return true;
}

} // namespace melscope
