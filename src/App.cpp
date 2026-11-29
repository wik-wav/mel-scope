// App.cpp -- the model every shell shares: parameters, persistence, the analysis
// configuration, freeze, and (in the standalone) the offline document and its
// playhead. No host API in here; the CLAP and VST3 shells and the standalone all
// drive this same object.
#include "App.h"

#include "Colormaps.h"
#include "Gui.h"
#include "MelCore.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace melscope {

App::App()
{
    const auto& defs = mel::paramDefs();
    for (int i = 0; i < mel::pCount && i < (int)defs.size(); ++i) values_[i].store(defs[(size_t)i].def);
    applied_ = mel::AnalysisConfig();
    applied_.sampleRate = sampleRate_;
    loadSettings(); // remembered across restarts; a project's saved state still wins
}

App::~App()
{
    stopAnalysis();
    // Always write: a first run has no file to have loaded, and that used to mean nothing
    // was ever saved -- "the desktop version cannot save preferences".
    saveSettings();
}

// --------------------------------------------------------------- persistence
namespace {

const std::string& settingsPath();

std::string g_pluginDir;

// Settings live in %APPDATA%\MelScope, with fallbacks: %LOCALAPPDATA%, then next
// to the plugin itself. Resolved once, on first use.
bool probeWritable(const std::string& dir, std::string& outFile)
{
    CreateDirectoryA(dir.c_str(), nullptr);
    const std::string file = dir + "\\settings.ini";
    FILE* f = std::fopen(file.c_str(), "ab");
    if (!f) return false;
    std::fclose(f);
    outFile = file;
    return true;
}

const std::string& settingsPath()
{
    static std::string resolved;
    static std::string resolvedOverride;
    // MELSCOPE_SETTINGS_DIR forces the folder: a portable install keeps its settings beside
    // itself, and the standalone's own check can write somewhere harmless instead of into
    // the user's real preferences. Re-resolved when the variable changes, so a caller that
    // sets it at run time (a test) is honoured even though the path is normally cached.
    char ovr[1024];
    const DWORD ovrN = GetEnvironmentVariableA("MELSCOPE_SETTINGS_DIR", ovr, (DWORD)sizeof(ovr));
    const std::string overrideDir = (ovrN > 0 && ovrN < (DWORD)sizeof(ovr)) ? std::string(ovr) : "";
    if (!resolved.empty() && overrideDir == resolvedOverride) return resolved;
    resolved.clear();
    resolvedOverride = overrideDir;
    if (!overrideDir.empty()) {
        if (probeWritable(overrideDir, resolved)) return resolved;
        resolved.clear();
    }
    char buf[1024];
    DWORD n = GetEnvironmentVariableA("APPDATA", buf, (DWORD)sizeof(buf));
    if (n > 0 && n < (DWORD)sizeof(buf) && probeWritable(std::string(buf) + "\\MelScope", resolved))
        return resolved;
    n = GetEnvironmentVariableA("LOCALAPPDATA", buf, (DWORD)sizeof(buf));
    if (n > 0 && n < (DWORD)sizeof(buf) && probeWritable(std::string(buf) + "\\MelScope", resolved))
        return resolved;
    if (!g_pluginDir.empty() && probeWritable(g_pluginDir, resolved)) return resolved;
    resolved = ".\\MelScope\\settings.ini";
    return resolved;
}

} // namespace

void App::setPluginPath(const char* path)
{
    if (!path || !*path) return;
    std::string p(path);
    const size_t slash = p.find_last_of("\\/");
    g_pluginDir = (slash == std::string::npos) ? std::string(".") : p.substr(0, slash);
}

// ---------------------------------------------------------------- window state
void App::setEditorSize(int w, int h)
{
    if (w <= 0 || h <= 0) return;
    const int oldW = editorW_.exchange(w);
    const int oldH = editorH_.exchange(h);
    if (oldW != w || oldH != h) settingsDirty_.store(true, std::memory_order_relaxed);
}

void App::setViewRange(float lo, float hi)
{
    if (!(hi > lo)) {
        viewLo_.store(0.0f, std::memory_order_relaxed);
        viewHi_.store(0.0f, std::memory_order_relaxed);
    } else {
        viewLo_.store(lo, std::memory_order_relaxed);
        viewHi_.store(hi, std::memory_order_relaxed);
    }
    settingsDirty_.store(true, std::memory_order_relaxed);
}

bool App::writeParams(const char* path) const
{
    if (!path || !*path) return false;
    FILE* f = std::fopen(path, "wb");
    if (!f) return false;
    const auto& defs = mel::paramDefs();
    std::fprintf(f, "# Mel Scope settings (key=value, one per line)\n");
    std::fprintf(f, "# version=2\n");
    for (int i = 0; i < (int)defs.size(); ++i)
        std::fprintf(f, "%s=%.6f\n", defs[(size_t)i].key, (double)values_[i].load(std::memory_order_relaxed));
    // window state: not parameters, so they are written explicitly
    std::fprintf(f, "editorw=%d\n", editorWidth());
    std::fprintf(f, "editorh=%d\n", editorHeight());
    std::fprintf(f, "viewlow=%.3f\n", (double)viewLow());
    std::fprintf(f, "viewhigh=%.3f\n", (double)viewHigh());
    std::fclose(f);
    return true;
}

bool App::readParams(const char* path)
{
    if (!path || !*path) return false;
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    char line[512];
    int applied = 0;
    bool sawCmap = false, darkTheme = false;
    bool currentFormat = false;
    // v1 stored the FFT size as an index into a longer list (256 ... 32768). Those
    // indices now mean different sizes, so a v1 file is translated once on load.
    static const int kOldFft[] = { 256, 512, 1024, 2048, 4096, 8192, 16384, 32768 };
    static const int kNewFft[] = { 2048, 4096, 8192, 16384 };
    while (std::fgets(line, sizeof line, f)) {
        if (line[0] == '#') {
            if (std::strstr(line, "version=2")) currentFormat = true;
            continue;
        }
        char* eq = std::strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        if (std::strcmp(line, "editorw") == 0) { editorW_.store(std::max(0, std::atoi(eq + 1))); continue; }
        if (std::strcmp(line, "editorh") == 0) { editorH_.store(std::max(0, std::atoi(eq + 1))); continue; }
        if (std::strcmp(line, "viewlow") == 0) { viewLo_.store((float)std::atof(eq + 1)); continue; }
        if (std::strcmp(line, "viewhigh") == 0) { viewHi_.store((float)std::atof(eq + 1)); continue; }
        const int pid = mel::paramIndexForKey(line);
        if (pid < 0) continue;
        if (pid == mel::pCmap) sawCmap = true;
        const auto& def = mel::paramDefs()[(size_t)pid];
        float v = (float)std::atof(eq + 1);
        if (pid == mel::pFft && !currentFormat) {
            const int old = std::max(0, std::min(7, (int)(v + 0.5f)));
            const int size = kOldFft[old];
            int best = 0;
            for (int i = 0; i < 4; ++i)
                if (size >= kNewFft[i]) best = i;
            v = (float)best;
        }
        values_[pid].store(std::max(def.min, std::min(def.max, v)), std::memory_order_relaxed);
        if (pid == mel::pTheme && v >= 0.5f) darkTheme = true;
        ++applied;
    }
    std::fclose(f);
    // A file that predates the Theme parameter (or simply omits these keys) gets
    // the canvas pointed the way the theme says, instead of a bright canvas on a
    // dark interface.
    if (applied > 0) {

        if (darkTheme && !sawCmap) {
            const int cm = (int)(values_[mel::pCmap].load() + 0.5f);
            if (cm >= 0 && cm < mel::kNumMaps && mel::kMapIsLight[cm])
                values_[mel::pCmap].store(0.0f, std::memory_order_relaxed);
        }
        analysisDirty_.store(true, std::memory_order_relaxed);
        settingsDirty_.store(true, std::memory_order_relaxed);
    }
    return applied > 0;
}

void App::loadSettings()
{
    // Same parser as the Load button, so the theme/canvas normalisation applies
    // to the automatic file too.
    readParams(settingsPath().c_str());
    loadedSettings_ = true; // we may write it back
    analysisDirty_.store(true, std::memory_order_relaxed);
}
std::string App::shellSettingsPath()
{
    return settingsPath();
}

void App::saveSettings() const
{
    if (!settingsWriteEnabled_.load(std::memory_order_relaxed)) return;
    if (writeParams(settingsPath().c_str())) loadedSettings_ = true;
}

void App::maybeSaveSettings()
{
    if (!settingsDirty_.exchange(false)) return;
    const double now = (double)GetTickCount64() / 1000.0;
    if (now - lastSave_.load() < 1.5) {
        settingsDirty_.store(true); // coalesce bursts of drags into one write
        return;
    }
    lastSave_.store(now);
    saveSettings();
}

void App::set(int pid, float plain, bool notifyHost)
{
    if (pid < 0 || pid >= mel::pCount) return;
    const auto& def = mel::paramDefs()[(size_t)pid];
    plain = std::max(def.min, std::min(def.max, plain));
    if (def.stepped) plain = std::round(plain);
    const float old = values_[pid].exchange(plain, std::memory_order_relaxed);
    if (std::fabs(old - plain) < 1e-9f) return;

    if (pid == mel::pFreeze) {
        // the actual freeze / resume happens in applyIfNeeded(), which runs on the
        // timer and also catches presets and state recalls
    }
    if (pid == mel::pChannel) engine.setInputChannel((int)plain);
    if (pid == mel::pFft || pid == mel::pOverlap || pid == mel::pBands || pid == mel::pWindow
        || pid == mel::pFmin || pid == mel::pFmax || pid == mel::pSmooth) {
        analysisDirty_.store(true, std::memory_order_relaxed);
    }
    settingsDirty_.store(true, std::memory_order_relaxed);
    // Switching the theme also points the canvas the same way, and picks a
    // colormap that suits it: dark goes back to the original Ember canvas.
    if (pid == mel::pTheme) {
        const bool dark = plain >= 0.5f;
        // Each theme owns its gradients, so switching picks that theme's default:
        // Ember for dark, Ice for light.
        values_[mel::pCmap].store(dark ? 0.0f : 7.0f, std::memory_order_relaxed);
    }
    if (notifyHost) notify(pid);
}

void App::resetAll()
{
    const auto& defs = mel::paramDefs();
    for (int i = 0; i < mel::pCount; ++i) values_[i].store(defs[(size_t)i].def);
    analysisDirty_.store(true, std::memory_order_relaxed);
}

void App::clearHistory()
{
    if (offline()) {
        // The file is the history: "clear" means read it again.
        requestAnalysis();
        return;
    }
    engine.clearHistory();
    engineRef.clearHistory();
}

void App::resetRange()
{
    const auto& defs = mel::paramDefs();
    const float nyquist = (float)(sampleRate_ * 0.5);
    const float hi = std::min(defs[mel::pFmax].max, nyquist);
    values_[mel::pFmin].store(defs[mel::pFmin].min, std::memory_order_relaxed);
    values_[mel::pFmax].store(std::max(defs[mel::pFmax].min, hi), std::memory_order_relaxed);
    analysisDirty_.store(true, std::memory_order_relaxed);
    settingsDirty_.store(true, std::memory_order_relaxed);
}

void App::setSampleRate(double sr)
{
    if (sr > 0) sampleRate_ = sr;
    haveApplied_ = false;
    analysisDirty_.store(true, std::memory_order_relaxed);
    if (offline()) return; // the document is rebuilt from the file, not streamed
    engine.prepare(sampleRate_);
    engineRef.prepare(sampleRate_);
}

void App::applyIfNeeded()
{
    // Single source of truth: the parameter. Whatever wrote it (the stepper, a preset,
    // project state, Reset all) the analyser follows on the next tick.
    if (!offline()) {
        const bool wantFrozen = frozen();
        if (wantFrozen && !wasFrozen_) {
            frozenTime_ = engine.latestTime();
            engine.setFrozen(true);
            wasFrozen_ = true;
        } else if (!wantFrozen && wasFrozen_) {
            engine.setFrozen(false);
            engine.clearHistory();
            frozenTime_ = 0.0;
            wasFrozen_ = false;
        }
    }
    if (!analysisDirty_.exchange(false, std::memory_order_relaxed)) return;
    applyAnalysis();
}

void App::applyAnalysis()
{
    int fftCount = 0;
    const int* ffts = mel::fftSizeTable(fftCount);
    int bandsCount = 0;
    const int* bands = mel::bandsTable(bandsCount);

    mel::AnalysisConfig c;
    c.fftSize = ffts[std::max(0, std::min(fftCount - 1, getInt(mel::pFft)))];
    c.overlapIndex = std::max(0, std::min(3, getInt(mel::pOverlap)));
    c.bands = bands[std::max(0, std::min(bandsCount - 1, getInt(mel::pBands)))];
    c.window = getInt(mel::pWindow);
    c.channel = getInt(mel::pChannel);
    c.fmin = get(mel::pFmin);
    c.fmax = get(mel::pFmax);
    c.smooth = get(mel::pSmooth);
    c.sampleRate = sampleRate_;

    // While frozen the image belongs to the user: a structural change would rebuild
    // the mel bank and throw it away, so it is deferred until they unfreeze.
    if (frozen()) return;
    if (!haveApplied_ || !c.sameAnalysis(applied_)) {
        applied_ = c;
        haveApplied_ = true;
        if (offline()) {
            // A file cannot be re-streamed: the whole document is analysed again, on
            // the worker, and swapped in when it is ready.
            requestAnalysis();
            return;
        }
        engine.setInputChannel(c.channel);
        engine.setAnalysisConfig(c);
        engineRef.setAnalysisConfig(c);
    }
}

mel::LevelRange App::levels() const
{
    return mel::computeRange(get(mel::pRange), get(mel::pCeil), getBool(mel::pAutoCeil),
                             engine.autoCeilingDb());
}

mel::ViewParams App::viewParams() const
{
    mel::ViewParams vp;
    vp.mode = getInt(mel::pMode); // 0 = spectrum only, 1 = harmonic traces
    vp.cmap = getInt(mel::pCmap);
    vp.light = (getInt(mel::pTheme) == 0) ? 1 : 0; // the canvas always follows the theme
    vp.axis = getInt(mel::pAxis);
    vp.gamma = get(mel::pGamma);
    vp.tilt = get(mel::pTilt);
    vp.glow = get(mel::pGlow);
    vp.span = get(mel::pSpan);
    const mel::LevelRange lr = levels();
    vp.floorDb = lr.floorDb;
    vp.ceilDb = lr.ceilDb;
    vp.lineRange = get(mel::pLineRange);
    if (offline()) {
        // The window is a slice of the file, not a slice of history: its right edge
        // is wherever the user (or the transport) put it, and scrolling back past the
        // start is clamped by setViewEnd rather than by the amount of data.
        vp.now = viewEnd();
        vp.playhead = playhead();
        vp.offline = true;
        return vp;
    }
    vp.now = frozen() ? frozenTime_ : engine.latestTime();
    {
        const auto& fr = engine.frames();
        if (fr.count > 1) {
            const double oldest = fr.timeAt(0);
            const double available = std::max(0.3, vp.now - oldest);
            if (vp.span > available) vp.span = (float)available;
        }
    }
    return vp;
}

void App::toggleFreeze()
{
    if (frozen()) set(mel::pFreeze, 0.0f);
    else set(mel::pFreeze, 1.0f);
}

// ===========================================================================
// Offline document
// ===========================================================================
namespace {

double clampd(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }

// A decoded file costs its samples plus one document per analysis settings choice.
// 512 MB of frames is a long, heavily overlapped file; past it the App refuses the
// analysis and says so instead of quietly allocating gigabytes.
constexpr size_t kMaxDocumentBytes = (size_t)512 << 20;

// Reads a source as one mono stream for the analyser, honouring the Input control.
mel::DocumentSamples monoReader(OfflineSourcePtr src, int channelMode)
{
    return [src, channelMode](float* dst, size_t offset, int maxCount) -> int {
        if (!src || src->chans.empty() || src->chans[0].empty()) return 0;
        const size_t total = src->frames();
        if (offset >= total) return 0;
        const size_t n = std::min((size_t)maxCount, total - offset);
        const int channels = (int)src->chans.size();
        const bool stereo = channels >= 2;
        if (!stereo || channelMode == 1) {
            const auto& c0 = src->chans[0];
            std::memcpy(dst, c0.data() + offset, sizeof(float) * n);
        } else if (channelMode == 2) {
            const auto& c1 = src->chans[1];
            std::memcpy(dst, c1.data() + offset, sizeof(float) * n);
        } else {
            const float gain = 1.0f / (float)channels;
            for (size_t i = 0; i < n; ++i) {
                float s = 0.0f;
                for (int c = 0; c < channels; ++c) s += src->chans[(size_t)c][offset + i];
                dst[i] = s * gain;
            }
        }
        return (int)n;
    };
}

std::wstring formatSeconds(double s)
{
    wchar_t buf[64];
    if (s >= 60.0) {
        const int total = (int)(s + 0.5);
        std::swprintf(buf, 64, L"%d:%02d", total / 60, total % 60);
    } else {
        std::swprintf(buf, 64, L"%.0f s", s);
    }
    return buf;
}

} // namespace

mel::AnalysisConfig App::analysisConfigFor(const OfflineSource& src) const
{
    int fftCount = 0;
    const int* ffts = mel::fftSizeTable(fftCount);
    int bandsCount = 0;
    const int* bands = mel::bandsTable(bandsCount);
    mel::AnalysisConfig c;
    c.fftSize = ffts[std::max(0, std::min(fftCount - 1, getInt(mel::pFft)))];
    c.overlapIndex = std::max(0, std::min(3, getInt(mel::pOverlap)));
    c.bands = bands[std::max(0, std::min(bandsCount - 1, getInt(mel::pBands)))];
    c.window = getInt(mel::pWindow);
    c.channel = getInt(mel::pChannel);
    c.fmin = get(mel::pFmin);
    c.fmax = get(mel::pFmax);
    c.smooth = get(mel::pSmooth);
    c.sampleRate = src.sampleRate > 0.0 ? src.sampleRate : sampleRate_;
    return c;
}

size_t App::offlineDocumentBytes() const
{
    OfflineSourcePtr audio, ref;
    {
        std::lock_guard<std::mutex> lk(filesMu_);
        audio = audioFile_;
        ref = referenceFile_;
    }
    size_t total = 0;
    if (audio && !audio->empty()) {
        const mel::AnalysisConfig c = analysisConfigFor(*audio);
        const int hop = std::max(1, c.hopSize());
        const double frames = (double)audio->frames() / (double)hop + 8.0;
        total += (size_t)frames * mel::documentFrameBytes(c.bands);
    }
    if (ref && !ref->empty()) {
        const mel::AnalysisConfig c = analysisConfigFor(*ref);
        const int hop = std::max(1, c.hopSize());
        const double frames = (double)ref->frames() / (double)hop + 8.0;
        total += (size_t)frames * mel::documentFrameBytes(c.bands);
    }
    return total;
}

App::AnalysisRequest App::makeAnalysisRequest() const
{
    AnalysisRequest req;
    OfflineSourcePtr audio, ref;
    {
        std::lock_guard<std::mutex> lk(filesMu_);
        audio = audioFile_;
        ref = referenceFile_;
    }
    if (!audio || audio->empty()) {
        req.error = L"No audio file open";
        return req;
    }
    req.audio = audio;
    req.cfg = analysisConfigFor(*audio);
    if (ref && !ref->empty()) {
        req.ref = ref;
        req.refCfg = analysisConfigFor(*ref);
    }
    const size_t bytes = offlineDocumentBytes();
    if (bytes > kMaxDocumentBytes) {
        wchar_t msg[256];
        std::swprintf(msg, 256,
                      L"%s needs %u MB of analysis at these settings - raise Overlap or lower "
                      L"Mel bands, or open a shorter file",
                      formatSeconds(audio->duration()).c_str(), (unsigned)(bytes >> 20));
        req.error = msg;
        return req;
    }
    req.valid = true;
    return req;
}

void App::setOffline(bool on)
{
    const bool was = offline_.exchange(on, std::memory_order_relaxed);
    if (was == on) return;
    if (!on) {
        stopAnalysis();
        {
            std::lock_guard<std::mutex> lk(filesMu_);
            audioFile_.reset();
            referenceFile_.reset();
            noteFile_.clear();
            offlineMessage_.clear();
        }
        duration_.store(0.0);
        refDuration_.store(0.0);
        playhead_.store(0.0);
        viewEnd_.store(0.0);
        engine.clearHistory();
        engineRef.clearHistory();
        haveApplied_ = false;
        analysisDirty_.store(true, std::memory_order_relaxed);
    }
}

void App::setAudioFile(OfflineSource&& src)
{
    auto ptr = std::make_shared<OfflineSource>(std::move(src));
    {
        std::lock_guard<std::mutex> lk(filesMu_);
        audioFile_ = ptr;
        offlineMessage_.clear();
    }
    offline_.store(true, std::memory_order_relaxed);
    // A file has no stream to freeze; the transport holds the view instead.
    values_[mel::pFreeze].store(0.0f, std::memory_order_relaxed);
    if (ptr->sampleRate > 0.0) sampleRate_ = ptr->sampleRate;
    const double dur = ptr->duration();
    duration_.store(dur);
    playhead_.store(0.0);
    // Open at the beginning of the file rather than at its end: the first thing a
    // reader wants is the start, which is the opposite of a live stream. The Time span
    // parameter is NOT touched -- both builds share one settings file, and a short take
    // must not rewrite the plug-in's window width. A file shorter than that window
    // simply shows to the right of its own end; Zoom to fit is there for the whole take.
    setViewEnd((double)get(mel::pSpan));
    // The config this document is about to be built with, so the panel's next tick does
    // not think something changed and analyse the file a second time.
    applied_ = analysisConfigFor(*ptr);
    haveApplied_ = true;
    requestAnalysis();
}

void App::setReferenceFile(OfflineSource&& src)
{
    auto ptr = std::make_shared<OfflineSource>(std::move(src));
    {
        std::lock_guard<std::mutex> lk(filesMu_);
        referenceFile_ = ptr;
    }
    offline_.store(true, std::memory_order_relaxed);
    refDuration_.store(ptr->duration());
    requestAnalysis();
}

void App::clearReferenceFile()
{
    {
        std::lock_guard<std::mutex> lk(filesMu_);
        referenceFile_.reset();
    }
    refDuration_.store(0.0);
    requestAnalysis();
}

void App::setNoteFile(std::vector<mel::MidiNote>&& notesIn)
{
    std::lock_guard<std::mutex> lk(filesMu_);
    noteFile_ = std::move(notesIn);
}

void App::clearNoteFile()
{
    std::lock_guard<std::mutex> lk(filesMu_);
    noteFile_.clear();
}

OfflineSourcePtr App::audioFile() const
{
    std::lock_guard<std::mutex> lk(filesMu_);
    return audioFile_;
}

OfflineSourcePtr App::referenceFile() const
{
    std::lock_guard<std::mutex> lk(filesMu_);
    return referenceFile_;
}

bool App::haveAudioFile() const
{
    std::lock_guard<std::mutex> lk(filesMu_);
    return audioFile_ && !audioFile_->empty();
}

bool App::haveReferenceFile() const
{
    std::lock_guard<std::mutex> lk(filesMu_);
    return referenceFile_ && !referenceFile_->empty();
}

bool App::haveNoteFile() const
{
    std::lock_guard<std::mutex> lk(filesMu_);
    return !noteFile_.empty();
}

int App::noteFileCount() const
{
    std::lock_guard<std::mutex> lk(filesMu_);
    return (int)noteFile_.size();
}

void App::snapshotNotes(std::vector<mel::MidiNote>& out) const
{
    if (!offline()) {
        notes.snapshot(out);
        return;
    }
    std::lock_guard<std::mutex> lk(filesMu_);
    out = noteFile_;
}

double App::duration() const
{
    if (offline()) return duration_.load(std::memory_order_relaxed);
    return 0.0;
}

double App::referenceDuration() const { return refDuration_.load(std::memory_order_relaxed); }

void App::setPlayhead(double t) { playhead_.store(clampd(t, 0.0, duration()), std::memory_order_relaxed); }

bool App::takeSeekRequest(double& out)
{
    const double t = seekRequest_.exchange(-1.0, std::memory_order_relaxed);
    if (t < 0.0) return false;
    out = std::min(std::max(0.0, t), duration());
    return true;
}

void App::setViewEnd(double t)
{
    // A reference can be longer than the take it is compared with, and its tail is
    // still worth looking at, so the window may reach the longer of the two.
    const double d = std::max(duration(), referenceDuration());
    const double span = (double)get(mel::pSpan);
    // The window may reach one span past the start (so the file begins at the left edge)
    // and, at the other end, half a span past the end. The overshoot is what keeps a drag
    // responsive when the window already covers (almost) the whole file: without it the
    // clamp left a few dozen pixels of travel and horizontal panning read as locked.
    const double overshoot = span * 0.5;
    const double lo = std::min(std::max(span, 0.05), std::max(d, 0.05)) - overshoot;
    const double hi = std::max(span, d) + overshoot;
    viewEnd_.store(clampd(t, lo, hi), std::memory_order_relaxed);
}

void App::followPlayhead()
{
    if (!offline()) return;
    const double p = playhead();
    const double e = viewEnd();
    const double span = (double)get(mel::pSpan);
    if (p > e + 1e-9) setViewEnd(p);
    else if (p < e - span) setViewEnd(p + span * 0.15);
}

void App::zoomToFit()
{
    if (!offline()) return;
    const double d = duration();
    if (d <= 0.0) return;
    const auto& def = mel::paramDefs()[mel::pSpan];
    set(mel::pSpan, (float)clampd(d, def.min, def.max));
    setViewEnd(d);
}

std::wstring App::offlineMessage() const
{
    std::lock_guard<std::mutex> lk(filesMu_);
    return offlineMessage_;
}

void App::setOfflineMessage(const std::wstring& text)
{
    std::lock_guard<std::mutex> lk(filesMu_);
    offlineMessage_ = text;
}

void App::startAnalysisThread()
{
    if (analysisThread_.joinable()) return;
    analysisQuit_.store(false);
    analysisThread_ = std::thread([this] { analysisThreadMain(); });
}

void App::requestAnalysis()
{
    if (!offline()) return;
    startAnalysisThread();

    AnalysisRequest req = makeAnalysisRequest();
    {
        std::lock_guard<std::mutex> lk(requestMu_);
        requestedGen_ += 1;
        req.gen = requestedGen_;
        pending_ = req;
    }
    {
        std::lock_guard<std::mutex> lk(filesMu_);
        offlineMessage_ = req.valid ? std::wstring() : req.error;
    }
    analysisProgress_.store(req.valid ? 0.0f : -1.0f);
    requestCv_.notify_all();
}

bool App::analysing() const
{
    std::lock_guard<std::mutex> lk(requestMu_);
    return requestedGen_ != finishedGen_;
}

float App::analysisProgress() const { return analysisProgress_.load(std::memory_order_relaxed); }

void App::waitForAnalysis()
{
    while (analysing()) std::this_thread::sleep_for(std::chrono::milliseconds(4));
}

void App::stopAnalysis()
{
    {
        std::lock_guard<std::mutex> lk(requestMu_);
        analysisQuit_.store(true);
    }
    requestCv_.notify_all();
    if (analysisThread_.joinable()) analysisThread_.join();
}

void App::analysisThreadMain()
{
    for (;;) {
        AnalysisRequest req;
        {
            std::unique_lock<std::mutex> lk(requestMu_);
            requestCv_.wait(lk, [this] {
                return analysisQuit_.load(std::memory_order_relaxed) || requestedGen_ != finishedGen_;
            });
            if (analysisQuit_.load(std::memory_order_relaxed)) return;
            if (!pending_.valid) {
                finishedGen_ = requestedGen_;
                continue;
            }
            req = pending_;
        }
        const uint32_t gen = req.gen;

        auto stillCurrent = [this, gen] {
            if (analysisQuit_.load(std::memory_order_relaxed)) return false;
            std::lock_guard<std::mutex> lk(requestMu_);
            return requestedGen_ == gen;
        };
        auto progressFor = [this, &stillCurrent](double lo, double hi) {
            return [this, &stillCurrent, lo, hi](double frac) {
                if (!stillCurrent()) return false;
                analysisProgress_.store((float)(lo + (hi - lo) * clampd(frac, 0.0, 1.0)),
                                        std::memory_order_relaxed);
                return true;
            };
        };

        const bool wantRef = req.ref && !req.ref->empty();
        mel::AnalysisDocument doc, refDoc;
        const bool ok = mel::analyseBuffer(req.cfg, req.audio->frames(),
                                           monoReader(req.audio, req.cfg.channel), doc,
                                           progressFor(0.0, wantRef ? 0.55 : 1.0));
        if (!ok) {
            if (!stillCurrent()) continue; // superseded: the newer request runs next
            {
                std::lock_guard<std::mutex> lk(filesMu_);
                offlineMessage_ = L"the file produced no analysable frames";
            }
            std::lock_guard<std::mutex> lk(requestMu_);
            finishedGen_ = gen;
            analysisProgress_.store(-1.0f);
            continue;
        }
        if (wantRef) {
            const bool okRef = mel::analyseBuffer(req.refCfg, req.ref->frames(),
                                                  monoReader(req.ref, req.refCfg.channel), refDoc,
                                                  progressFor(0.55, 1.0));
            if (!okRef && !stillCurrent()) continue;
        }
        if (!stillCurrent()) continue;

        engine.installDocument(std::move(doc));
        engineRef.installDocument(std::move(refDoc));
        {
            std::lock_guard<std::mutex> lk(requestMu_);
            finishedGen_ = gen;
        }
        analysisProgress_.store(-1.0f);
    }
}

void App::notify(int paramId)
{
    if (changeFn_) changeFn_(changeCtx_, paramId);
}

} // namespace melscope
