// App.h -- the model every shell shares: parameters, persistence, the analysis
// configuration, freeze, and (in the standalone) the offline document and its
// playhead. Declared here; implemented in App.cpp. No host API.
#pragma once

#include "MelCore.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace melscope {

class Gui;

// A decoded audio file: one float vector per channel at its own sample rate.
// Kept as-is (not mixed down) because the Input parameter selects Mix / Left /
// Right, and changing it must not need the file reopened.
struct OfflineSource {
    std::vector<std::vector<float>> chans;
    int channels = 0;
    double sampleRate = 0.0;
    std::wstring path;
    std::wstring format; // "WAV 24-bit", "MP3", ... for the status line

    double duration() const
    {
        if (sampleRate <= 0.0 || chans.empty() || chans[0].empty()) return 0.0;
        return (double)chans[0].size() / sampleRate;
    }
    bool empty() const { return channels <= 0 || chans.empty() || chans[0].empty(); }
    size_t frames() const { return chans.empty() ? 0 : chans[0].size(); }
};

using OfflineSourcePtr = std::shared_ptr<const OfflineSource>;

// Everything the GUI and the audio/analysis side share. All parameter access
// goes through atomics; the engine owns its own locking.
class App {
public:
    App();
    ~App();

    mel::Engine engine;
    mel::NoteTrace notes; // MIDI input, drawn under the spectrum
    // The reference input is analysed by its own engine: separate frames, same config.
    mel::Engine engineRef;

    float get(int pid) const { return values_[pid].load(std::memory_order_relaxed); }
    int getInt(int pid) const { return (int)(get(pid) + 0.5f); }
    bool getBool(int pid) const { return get(pid) >= 0.5f; }
    void set(int pid, float plain, bool notifyHost = true);
    void resetAll();
    // Low cut -> minimum, High cut -> Nyquist of the current sample rate.
    void resetRange();
    void clearHistory();

    // Rebuilds AnalysisConfig from the parameters and pushes it to the engine
    // when it actually changed (which clears the history).
    void applyAnalysis();
    void applyIfNeeded();

    // Persistent settings (survive the plugin, the DAW and a reboot).
    static void setPluginPath(const char* path);
    void loadSettings();
    // explicit preset files (Save / Load buttons in the panel)
    bool writeParams(const char* path) const;
    bool readParams(const char* path);
    void saveSettings() const;
    // The file the parameters live in. The shell keeps its own audio preferences beside it.
    static std::string shellSettingsPath();
    void maybeSaveSettings();
    // A headless run must not overwrite the user's settings with whatever it was
    // asked to render, so the periodic flush can be switched off.
    void suppressSettingsSave(bool on) { settingsWriteEnabled_.store(!on); }
    void setSampleRate(double sr);

    // Absolute dB bounds for the current (range, ceiling, auto) parameters.
    mel::LevelRange levels() const;
    mel::ViewParams viewParams() const;

    // Window state that is not a parameter but must survive: the size the user left
    // the editor at, and the vertical zoom window applied to the frequency axis. Both
    // live here so every shell and both persistence layers see the same values.
    void setEditorSize(int w, int h);       // 0 = "no stored size"
    int editorWidth() const { return editorW_.load(std::memory_order_relaxed); }
    int editorHeight() const { return editorH_.load(std::memory_order_relaxed); }

    void setViewRange(float lo, float hi);  // empty range clears it
    float viewLow() const { return viewLo_.load(std::memory_order_relaxed); }
    float viewHigh() const { return viewHi_.load(std::memory_order_relaxed); }
    bool haveViewRange() const { return viewHigh() > viewLow(); }

    // Host notification for parameter changes made by the GUI.
    void setChangeCallback(void (*fn)(void* ctx, int paramId), void* ctx)
    {
        changeFn_ = fn;
        changeCtx_ = ctx;
    }
    void notify(int paramId);

    double sampleRate() const { return sampleRate_; }
    // What the editor treats as "now": the newest analysed frame when live, the
    // playhead when a file is open. The timer repaints when this moves.
    double now() const
    {
        return offline_.load(std::memory_order_relaxed) ? playhead_.load(std::memory_order_relaxed)
                                                        : engine.latestTime();
    }

    bool frozen() const { return getBool(mel::pFreeze); }
    void toggleFreeze();

    // ------------------------------------------------------------ offline document
    // A shell that never touches these behaves exactly like the plugin: the engines
    // are fed by a host and the view follows the newest frame. A shell that opens a
    // file calls setOffline(true) and the view follows the playhead instead.
    void setOffline(bool on);
    bool offline() const { return offline_.load(std::memory_order_relaxed); }
    // True when a shell window draws the editor's chrome (its own Settings / Help / Full
    // range buttons and the transport). A standalone sets this once at startup, so even
    // the empty state before a file is opened has the shell's chrome, not the plug-in's.
    void setShellChrome(bool on) { shellChrome_.store(on, std::memory_order_relaxed); }
    bool shellChrome() const { return shellChrome_.load(std::memory_order_relaxed); }

    void setAudioFile(OfflineSource&& src);        // primary document
    void setReferenceFile(OfflineSource&& src);    // the sidechain equivalent
    void clearReferenceFile();
    void setNoteFile(std::vector<mel::MidiNote>&& notes);
    void clearNoteFile();

    OfflineSourcePtr audioFile() const;
    OfflineSourcePtr referenceFile() const;
    bool haveAudioFile() const;
    bool haveReferenceFile() const;
    bool haveNoteFile() const;
    int noteFileCount() const;
    // The notes to draw: the loaded file when offline, the live trace otherwise.
    void snapshotNotes(std::vector<mel::MidiNote>& out) const;

    double duration() const;           // primary file length, 0 when none
    double referenceDuration() const;

    double playhead() const { return playhead_.load(std::memory_order_relaxed); }
    void setPlayhead(double t);
    // A click or a scrub in the editor asks for a position; the shell owns the
    // transport, so it consumes the request and moves both the player and the playhead.
    void requestSeek(double t) { seekRequest_.store(t, std::memory_order_relaxed); }
    bool takeSeekRequest(double& out);
    bool hasSeekRequest() const { return seekRequest_.load(std::memory_order_relaxed) >= 0.0; }
    // Right edge of the time window the editor draws.
    double viewEnd() const { return viewEnd_.load(std::memory_order_relaxed); }
    void setViewEnd(double t);
    // Keeps the playhead inside the window after a seek or a transport tick.
    void followPlayhead();
    // Whole file across the width (no history window left to scroll).
    void zoomToFit();

    // Analysis of the document runs on its own thread so that dragging an analysis
    // parameter never freezes the window: a newer request cancels the running one and
    // the previous document stays on screen until the new one is ready.
    void requestAnalysis();
    bool analysing() const;
    float analysisProgress() const; // 0..1
    void waitForAnalysis();         // headless paths and shutdown
    void stopAnalysis();
    // Why the last request could not be started (too long for the memory budget),
    // empty when there is nothing to report. Cleared by a successful request.
    std::wstring offlineMessage() const;
    void setOfflineMessage(const std::wstring& text);
    size_t offlineDocumentBytes() const; // what the current settings would need

private:
    struct AnalysisRequest {
        OfflineSourcePtr audio;
        OfflineSourcePtr ref;
        mel::AnalysisConfig cfg;
        mel::AnalysisConfig refCfg;
        std::wstring error;
        bool valid = false;
        uint32_t gen = 0;
    };
    void analysisThreadMain();
    // Builds the request the worker should run, or an explanation why it cannot.
    AnalysisRequest makeAnalysisRequest() const;
    mel::AnalysisConfig analysisConfigFor(const OfflineSource& src) const;
    void startAnalysisThread();

    std::atomic<float> values_[mel::pCount];
    std::atomic<int> editorW_{ 0 }, editorH_{ 0 };
    std::atomic<float> viewLo_{ 0.0f }, viewHi_{ 0.0f };
    double sampleRate_ = 48000.0;
    mel::AnalysisConfig applied_;
    bool haveApplied_ = false;
    std::atomic<bool> analysisDirty_{false};
    std::atomic<bool> settingsDirty_{false};
    std::atomic<bool> settingsWriteEnabled_{true};
    std::atomic<double> lastSave_{0.0};
    mutable bool loadedSettings_ = false; // saveSettings() is const and adopts the file
    double frozenTime_ = 0.0;
    bool wasFrozen_ = false;
    void (*changeFn_)(void*, int) = nullptr;
    void* changeCtx_ = nullptr;

    // ---- offline state
    std::atomic<bool> offline_{false};
    std::atomic<bool> shellChrome_{false};
    mutable std::mutex filesMu_; // guards the four members below
    OfflineSourcePtr audioFile_;
    OfflineSourcePtr referenceFile_;
    std::vector<mel::MidiNote> noteFile_;
    std::wstring offlineMessage_;
    std::atomic<double> duration_{0.0};
    std::atomic<double> refDuration_{0.0};
    std::atomic<double> playhead_{0.0};
    std::atomic<double> seekRequest_{-1.0};
    std::atomic<double> viewEnd_{0.0};

    // worker: a request is published under requestMu_, the worker picks up the newest
    std::thread analysisThread_;
    mutable std::mutex requestMu_;
    std::condition_variable requestCv_;
    AnalysisRequest pending_;      // newest request, waiting or running
    uint32_t requestedGen_ = 0;    // bumped by requestAnalysis()
    uint32_t finishedGen_ = 0;     // bumped when a document is installed
    std::atomic<bool> analysisQuit_{false};
    std::atomic<float> analysisProgress_{-1.0f};
};

} // namespace melscope
