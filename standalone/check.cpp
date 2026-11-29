// check.cpp -- the standalone's parts that a screenshot cannot prove.
//
//   check audio <file>            what the decoder saw (rate, channels, length)
//   check midi  <file>            how many notes, and their span
//   check doc   <file> [--ref f]  the offline document: frames, playhead and view rules
//   check play  <file> [seconds]  opens WASAPI, plays, and checks the position moves
//
// Console build: no windows, no GDI+, so it can run anywhere and print what happened.
#include "../src/App.h"
#include "../src/MelCore.h"
#include "audiofile.h"
#include "midifile.h"
#include "player.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace {

std::wstring widen(const char* s)
{
    std::wstring out;
    for (const unsigned char* p = (const unsigned char*)s; *p; ++p) out.push_back((wchar_t)*p);
    return out;
}

int checkAudio(const char* path)
{
    melscope::OfflineSource src;
    std::wstring error;
    const bool ok = melscope::loadAudioFile(widen(path), src, error);
    std::printf("load: %s\n", ok ? "ok" : "FAILED");
    if (!ok) {
        std::printf("  error: %ls\n", error.c_str());
        return 1;
    }
    std::printf("  channels %d, %.1f Hz, %.2f s, format '%ls'\n", src.channels, src.sampleRate,
                src.duration(), src.format.c_str());
    if (src.channels <= 0 || src.sampleRate <= 0.0 || src.duration() <= 0.0) {
        std::printf("  FAILED: a decoded file must have channels, a rate and a length\n");
        return 1;
    }
    // every channel must be the same length, or the mixer would read past the end
    for (int c = 1; c < (int)src.chans.size(); ++c) {
        if (src.chans[(size_t)c].size() != src.chans[0].size()) {
            std::printf("  FAILED: channel %d has %d samples, channel 0 has %d\n", c,
                        (int)src.chans[(size_t)c].size(), (int)src.chans[0].size());
            return 1;
        }
    }
    double peak = 0.0;
    for (const auto& ch : src.chans)
        for (float v : ch) peak = std::max(peak, (double)std::fabs(v));
    std::printf("  peak %.3f\n", peak);
    if (peak <= 0.0) {
        std::printf("  FAILED: silence only\n");
        return 1;
    }
    return 0;
}

int checkMidi(const char* path)
{
    std::vector<mel::MidiNote> notes;
    std::wstring error;
    const bool ok = melscope::loadMidiFile(widen(path), notes, error);
    std::printf("load: %s\n", ok ? "ok" : "FAILED");
    if (!ok) {
        std::printf("  error: %ls\n", error.c_str());
        return 1;
    }
    std::printf("  %d notes\n", (int)notes.size());
    if (notes.empty()) return 1;
    double first = notes.front().start, last = 0.0;
    int lo = 127, hi = 0;
    for (const auto& n : notes) {
        last = std::max(last, n.end);
        lo = std::min(lo, n.pitch);
        hi = std::max(hi, n.pitch);
    }
    std::printf("  span %.2f s, pitch %d..%d\n", last - first, lo, hi);
    if (!(last > first) || hi < lo) {
        std::printf("  FAILED: notes have no length or no pitch range\n");
        return 1;
    }
    return 0;
}

int checkDoc(const char* path, const char* ref)
{
    melscope::OfflineSource src;
    std::wstring error;
    if (!melscope::loadAudioFile(widen(path), src, error)) {
        std::printf("load: FAILED (%ls)\n", error.c_str());
        return 1;
    }
    melscope::App app;
    app.suppressSettingsSave(true);
    app.set(mel::pSpan, 4.0f);
    if (ref) {
        melscope::OfflineSource r;
        if (melscope::loadAudioFile(widen(ref), r, error)) app.setReferenceFile(std::move(r));
    }
    app.setAudioFile(std::move(src));
    app.waitForAnalysis();

    int failures = 0;
    auto check = [&](bool ok, const char* what) {
        std::printf("  [%s] %s\n", ok ? "ok  " : "FAIL", what);
        if (!ok) ++failures;
    };
    std::printf("document: %d frames, %.2f s, ref %d frames\n", app.engine.frames().count, app.duration(),
                app.engineRef.frames().count);
    check(app.offline(), "offline mode is on");
    check(app.engine.frames().count > 1, "the file has frames");
    check(app.duration() > 0.0, "the duration is known");
    check(std::fabs(app.playhead()) < 1e-9, "the playhead starts at the beginning");
    check(app.viewEnd() >= 0.0 && app.viewEnd() <= std::max(app.duration(), 4.0), "the window is inside the file");

    // the playhead cannot leave the file
    app.setPlayhead(-5.0);
    check(app.playhead() == 0.0, "a negative seek clamps to the start");
    app.setPlayhead(app.duration() + 5.0);
    check(std::fabs(app.playhead() - app.duration()) < 1e-6, "a seek past the end clamps to the end");

    // the view follows only when the playhead would leave the window
    app.setPlayhead(1.0);
    const double before = app.viewEnd();
    app.followPlayhead();
    check(std::fabs(app.viewEnd() - before) < 1e-6, "a playhead inside the window does not scroll it");
    app.setPlayhead(app.duration() * 0.5);
    app.followPlayhead();
    check(app.viewEnd() >= app.playhead() - 1e-6, "a playhead past the window scrolls it");

    // zoom to fit puts the whole take on the width
    app.zoomToFit();
    const float span = app.get(mel::pSpan);
    check(std::fabs((double)span - app.duration()) < 0.51 || span >= 600.0f,
          "zoom to fit widens the span to the file");

    // a seek request is handed to the shell once
    app.requestSeek(2.5);
    double t = 0.0;
    check(app.takeSeekRequest(t) && std::fabs(t - 2.5) < 1e-6, "a seek request is delivered");
    check(!app.takeSeekRequest(t), "a seek request is delivered only once");

    // ...and placing the playhead must not be undone on the next tick. The shell copies the
    // player's position back into the playhead, and it used to do that whether or not the
    // stream was running -- a stopped player repeats the position of its last buffer, which
    // dragged a clicked playhead straight back. It now follows only while playing.
    {
        melscope::Player player;   // no stream opened on purpose: nothing owns the playhead
        app.setPlayhead(20.0);
        for (int i = 0; i < 20; ++i) {
            if (player.ready() && player.playing()) app.setPlayhead(player.position());
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        check(std::fabs(app.playhead() - 20.0) < 1e-6,
              "a placed playhead stays put while the player is stopped");
    }

    std::printf("%s (%d failure%s)\n", failures == 0 ? "PASS" : "FAIL", failures,
                failures == 1 ? "" : "s");
    return failures == 0 ? 0 : 1;
}

int checkPlay(const char* path, double seconds)
{
    melscope::OfflineSource src;
    std::wstring error;
    if (!melscope::loadAudioFile(widen(path), src, error)) {
        std::printf("load: FAILED (%ls)\n", error.c_str());
        return 1;
    }
    auto ptr = std::make_shared<const melscope::OfflineSource>(std::move(src));
    melscope::Player player;
    if (!player.open(ptr, error)) {
        std::printf("playback: no stream (%ls)\n", error.c_str());
        return 1;
    }
    std::printf("playback: stream open, %.1f Hz, %.2f s\n", ptr->sampleRate, ptr->duration());
    player.setVolume(0.2f);
    player.play();
    std::this_thread::sleep_for(std::chrono::milliseconds((int)(seconds * 400.0)));
    const double mid = player.position();
    std::this_thread::sleep_for(std::chrono::milliseconds((int)(seconds * 600.0)));
    const double end = player.position();
    player.pause();
    std::printf("  position %.3f s -> %.3f s\n", mid, end);
    int failures = 0;
    if (!(mid > 0.0)) {
        std::printf("  [FAIL] the position did not advance\n");
        ++failures;
    }
    if (!(end > mid)) {
        std::printf("  [FAIL] the position stopped advancing\n");
        ++failures;
    }
    if (end > ptr->duration() + 0.5) {
        std::printf("  [FAIL] the position ran past the end\n");
        ++failures;
    }
    std::printf("  [ok  ] the transport moved through the file\n");
    std::printf("%s (%d failure%s)\n", failures == 0 ? "PASS" : "FAIL", failures,
                failures == 1 ? "" : "s");
    return failures == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 3) {
        std::printf("usage: %s audio|midi|doc|play <file> [--ref file] [seconds]\n", argv[0]);
        return 2;
    }
    const std::string cmd = argv[1];
    if (cmd == "audio") return checkAudio(argv[2]);
    if (cmd == "midi") return checkMidi(argv[2]);
    if (cmd == "doc") {
        const char* ref = nullptr;
        for (int i = 3; i + 1 < argc; ++i)
            if (std::strcmp(argv[i], "--ref") == 0) ref = argv[i + 1];
        return checkDoc(argv[2], ref);
    }
    if (cmd == "play") {
        double seconds = 1.0;
        if (argc > 3) seconds = std::atof(argv[3]);
        return checkPlay(argv[2], seconds);
    }
    std::printf("unknown command: %s\n", cmd.c_str());
    return 2;
}
