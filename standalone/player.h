// player.h -- the file's own transport: WASAPI shared-mode playback.
//
// The analyser itself is offline (the whole file is read once and drawn from a
// document). Playback exists so the picture can move with the sound, which is what
// makes a passage easy to find; the render thread only copies samples and keeps a
// position, it never feeds the analysis.
#pragma once

#include "App.h"

#include <atomic>
#include <memory>
#include <vector>
#include <string>
#include <thread>

namespace melscope {

class Player {
public:
    Player();
    ~Player();

    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;

    // One render endpoint, as the settings sheet lists it.
    struct OutputDevice {
        std::wstring id;      // IMMDevice id, empty for "system default"
        std::wstring name;    // friendly name
        bool isDefault = false;
    };
    // Call from a thread with COM initialised. Empty when enumeration fails.
    static std::vector<OutputDevice> outputDevices();
    // What the next open() will use: empty id = the system default. The buffer is in
    // milliseconds of shared-mode stream, 10..100.
    void setOutput(const std::wstring& deviceId, int bufferMs);
    std::wstring outputId() const { return wantId_; }
    int bufferMs() const { return wantBufferMs_; }
    // What the open() that actually succeeded used.
    std::wstring openedName() const { return openedName_; }
    int openedRate() const { return openedRate_; }
    int openedFrames() const { return openedFrames_; }
    int openedBufferMs() const { return openedBufferMs_; }

    // Opens the chosen output device for this source. False when there is no device
    // or it refuses the format; `error` says which.
    bool open(OfflineSourcePtr src, std::wstring& error);
    void closeDocument();
    bool ready() const { return ready_.load(std::memory_order_relaxed); }

    void play();
    void pause();
    void stop(); // pause and rewind
    bool playing() const { return playing_.load(std::memory_order_relaxed); }

    void seek(double seconds);
    double position() const { return position_.load(std::memory_order_relaxed); }

    void setVolume(float v); // 0..1
    float volume() const { return volume_.load(std::memory_order_relaxed); }
    void setLoop(bool on) { loop_.store(on, std::memory_order_relaxed); }
    bool loop() const { return loop_.load(std::memory_order_relaxed); }

private:
    struct Impl;
    void run();
    void teardown();

    OfflineSourcePtr src_;
    std::unique_ptr<Impl> impl_;
    std::thread thread_;
    std::atomic<bool> quit_{false};
    std::atomic<bool> ready_{false};
    std::atomic<bool> playing_{false};
    std::atomic<bool> loop_{false};
    std::atomic<float> volume_{0.7f};
    std::atomic<double> position_{0.0};
    std::atomic<bool> seekPending_{false};
    std::atomic<double> seekTo_{0.0};
    // chosen in the settings sheet, used by the next open()
    std::wstring wantId_;
    int wantBufferMs_ = 20;
    // what the successful open() actually got
    std::wstring openedName_;
    int openedRate_ = 0;
    int openedFrames_ = 0;
    int openedBufferMs_ = 0;
};

} // namespace melscope
