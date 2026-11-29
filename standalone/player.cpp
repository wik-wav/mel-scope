// player.cpp -- WASAPI shared-mode render of the opened file.
#include "player.h"

#include <windows.h>

#include <audioclient.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <propsys.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <thread>
#include <vector>

namespace melscope {
namespace {

template <class T>
void safeRelease(T*& p)
{
    if (p) {
        p->Release();
        p = nullptr;
    }
}

std::wstring hresultText(HRESULT hr)
{
    wchar_t buf[64];
    std::swprintf(buf, 64, L"0x%08X", (unsigned)hr);
    return buf;
}

} // namespace



struct Player::Impl {
    IMMDeviceEnumerator* enumerator = nullptr;
    IMMDevice* device = nullptr;
    IAudioClient* client = nullptr;
    IAudioRenderClient* render = nullptr;
    HANDLE event = nullptr;
    UINT32 bufferFrames = 0;
    int channels = 2;
    bool comInitialised = false;
};

Player::Player() = default;

Player::~Player()
{
    closeDocument();
    teardown();
}

void Player::teardown()
{
    quit_.store(true);
    if (thread_.joinable()) thread_.join();
    if (impl_) {
        if (impl_->event) CloseHandle(impl_->event);
        safeRelease(impl_->render);
        safeRelease(impl_->client);
        safeRelease(impl_->device);
        safeRelease(impl_->enumerator);
        if (impl_->comInitialised) CoUninitialize();
        impl_.reset();
    }
    ready_.store(false);
    playing_.store(false);
}

void Player::closeDocument()
{
    playing_.store(false);
    teardown();
    src_.reset();
    position_.store(0.0);
}

namespace {

std::wstring deviceFriendlyName(IMMDevice* dev)
{
    IPropertyStore* store = nullptr;
    std::wstring name;
    if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &store)) && store) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(store->GetValue(PKEY_Device_FriendlyName, &v)) && v.pwszVal)
            name = v.pwszVal;
        PropVariantClear(&v);
        store->Release();
    }
    return name;
}

} // namespace

std::vector<Player::OutputDevice> Player::outputDevices()
{
    std::vector<OutputDevice> out;
    IMMDeviceEnumerator* enumerator = nullptr;
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool uninit = SUCCEEDED(com);
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                __uuidof(IMMDeviceEnumerator), (void**)&enumerator))
        || !enumerator) {
        if (uninit) CoUninitialize();
        return out;
    }
    // the default one first, so "system default" is always at the top of the list
    IMMDevice* def = nullptr;
    std::wstring defId;
    if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &def)) && def) {
        LPWSTR id = nullptr;
        if (SUCCEEDED(def->GetId(&id)) && id) defId = id;
        if (id) CoTaskMemFree(id);
        def->Release();
    }
    IMMDeviceCollection* collection = nullptr;
    if (SUCCEEDED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &collection))
        && collection) {
        UINT count = 0;
        collection->GetCount(&count);
        for (UINT i = 0; i < count; ++i) {
            IMMDevice* dev = nullptr;
            if (FAILED(collection->Item(i, &dev)) || !dev) continue;
            LPWSTR id = nullptr;
            std::wstring wid;
            if (SUCCEEDED(dev->GetId(&id)) && id) wid = id;
            if (id) CoTaskMemFree(id);
            OutputDevice d;
            d.id = wid;
            d.name = deviceFriendlyName(dev);
            if (d.name.empty()) d.name = L"Output device";
            d.isDefault = (!wid.empty() && wid == defId);
            out.push_back(d);
            dev->Release();
        }
        collection->Release();
    }
    enumerator->Release();
    if (uninit) CoUninitialize();
    std::stable_sort(out.begin(), out.end(),
                     [](const OutputDevice& a, const OutputDevice& b) {
                         return a.isDefault && !b.isDefault;
                     });
    return out;
}

void Player::setOutput(const std::wstring& deviceId, int bufferMs)
{
    wantId_ = deviceId;
    wantBufferMs_ = std::min(100, std::max(10, bufferMs));
}

bool Player::open(OfflineSourcePtr src, std::wstring& error)
{
    closeDocument();
    error.clear();
    if (!src || src->empty()) {
        error = L"nothing to play";
        return false;
    }

    impl_.reset(new Impl());
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED | COINIT_DISABLE_OLE1DDE);
    if (SUCCEEDED(hr)) {
        impl_->comInitialised = true;
    } else if (hr != RPC_E_CHANGED_MODE) {
        error = L"COM could not be started: " + hresultText(hr);
        teardown();
        return false;
    }

    hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                          (void**)&impl_->enumerator);
    if (FAILED(hr) || !impl_->enumerator) {
        error = L"no audio device enumerator: " + hresultText(hr);
        teardown();
        return false;
    }
    if (wantId_.empty()) {
        hr = impl_->enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &impl_->device);
    } else {
        hr = impl_->enumerator->GetDevice(wantId_.c_str(), &impl_->device);
        if (FAILED(hr) || !impl_->device) {
            // the saved device is gone: fall back to the default rather than silence
            hr = impl_->enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &impl_->device);
        }
    }
    if (FAILED(hr) || !impl_->device) {
        error = L"no playback device is available";
        teardown();
        return false;
    }
    openedName_ = deviceFriendlyName(impl_->device);
    if (openedName_.empty()) openedName_ = L"Output device";
    hr = impl_->device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&impl_->client);
    if (FAILED(hr) || !impl_->client) {
        error = L"the playback device could not be opened: " + hresultText(hr);
        teardown();
        return false;
    }

    // Always two float channels at the file's rate: Windows' own sample-rate
    // conversion keeps a 44.1 kHz file on a 48 kHz device, and a mono file is simply
    // written to both sides.
    WAVEFORMATEX fmt{};
    fmt.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    fmt.nChannels = 2;
    fmt.nSamplesPerSec = (DWORD)(src->sampleRate > 0.0 ? src->sampleRate : 48000.0);
    fmt.wBitsPerSample = 32;
    fmt.nBlockAlign = (WORD)(fmt.nChannels * fmt.wBitsPerSample / 8);
    fmt.nAvgBytesPerSec = fmt.nSamplesPerSec * fmt.nBlockAlign;
    fmt.cbSize = 0;

    const DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
                        | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    // the sheet's buffer, in 100 ns units
    const REFERENCE_TIME bufferDuration = (REFERENCE_TIME)std::max(10, wantBufferMs_) * 10000;
    hr = impl_->client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, bufferDuration, 0, &fmt, nullptr);
    if (FAILED(hr)) {
        error = L"the device refused the stream format: " + hresultText(hr);
        teardown();
        return false;
    }
    hr = impl_->client->GetBufferSize(&impl_->bufferFrames);
    if (FAILED(hr)) {
        error = L"the device reported no buffer: " + hresultText(hr);
        teardown();
        return false;
    }
    openedRate_ = (int)fmt.nSamplesPerSec;
    openedFrames_ = (int)impl_->bufferFrames;
    openedBufferMs_ = std::max(10, wantBufferMs_);
    hr = impl_->client->GetService(__uuidof(IAudioRenderClient), (void**)&impl_->render);
    if (FAILED(hr) || !impl_->render) {
        error = L"the device has no render service: " + hresultText(hr);
        teardown();
        return false;
    }
    impl_->event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!impl_->event || FAILED(impl_->client->SetEventHandle(impl_->event))) {
        error = L"the device could not deliver a buffer event";
        teardown();
        return false;
    }
    impl_->channels = 2;
    src_ = src;
    position_.store(0.0);
    ready_.store(true);
    quit_.store(false);
    thread_ = std::thread([this] { run(); });
    return true;
}

// The device is started and stopped by the render thread, which is the only thread that
// talks to IAudioClient; these two only set the flag it obeys.
void Player::play()
{
    if (!ready()) return;
    playing_.store(true);
}

void Player::pause() { playing_.store(false); }

void Player::stop()
{
    pause();
    seek(0.0);
    position_.store(0.0);
}

void Player::seek(double seconds)
{
    const double dur = src_ ? src_->duration() : 0.0;
    seekTo_.store(std::max(0.0, std::min(seconds, dur)));
    seekPending_.store(true);
    position_.store(seekTo_.load());
}

void Player::setVolume(float v) { volume_.store(std::max(0.0f, std::min(1.0f, v))); }

// The render thread: wait for a buffer event, fill what the device asks for, advance
// the position. Quitting, a seek and the end of the file are all handled here so the
// UI thread never touches the stream.
void Player::run()
{
    if (!impl_ || !impl_->client || !impl_->render) return;
    const OfflineSourcePtr src = src_;
    if (!src) return;
    const size_t total = src->frames();
    const int channels = src->channels;

    std::vector<float> scratch((size_t)impl_->bufferFrames * 2u, 0.0f);
    size_t pos = (size_t)std::llround(position_.load() * src->sampleRate);
    if (pos > total) pos = total;

    bool clientRunning = false;
    while (!quit_.load(std::memory_order_relaxed)) {
        const bool wantPlay = playing_.load(std::memory_order_relaxed);
        if (wantPlay && !clientRunning) {
            if (SUCCEEDED(impl_->client->Start())) clientRunning = true;
        } else if (!wantPlay && clientRunning) {
            impl_->client->Stop();
            clientRunning = false;
        }

        const DWORD wait = WaitForSingleObject(impl_->event, wantPlay ? 50 : 20);
        if (quit_.load()) break;

        if (seekPending_.exchange(false)) {
            pos = (size_t)std::llround(seekTo_.load() * src->sampleRate);
            if (pos > total) pos = total;
            position_.store((double)pos / src->sampleRate);
            if (clientRunning) {
                // drop what the device still holds, so the seek is heard at once
                impl_->client->Stop();
                impl_->client->Reset();
                if (FAILED(impl_->client->Start())) clientRunning = false;
            }
        }
        if (wait != WAIT_OBJECT_0) continue;

        UINT32 padding = 0;
        if (FAILED(impl_->client->GetCurrentPadding(&padding))) continue;
        UINT32 frames = impl_->bufferFrames > padding ? impl_->bufferFrames - padding : 0;
        if (frames == 0) continue;

        BYTE* data = nullptr;
        if (FAILED(impl_->render->GetBuffer(frames, &data)) || !data) continue;

        const bool play = playing_.load(std::memory_order_relaxed);
        const float gain = volume_.load(std::memory_order_relaxed);
        if (scratch.size() < (size_t)frames * 2u) scratch.resize((size_t)frames * 2u);
        float* out = scratch.data();

        if (!play) {
            std::memset(out, 0, sizeof(float) * (size_t)frames * 2u);
        } else {
            const size_t available = pos < total ? total - pos : 0;
            for (UINT32 i = 0; i < frames; ++i) {
                float l = 0.0f, r = 0.0f;
                if ((size_t)i < available) {
                    const size_t idx = pos + (size_t)i;
                    if (channels >= 2) {
                        l = src->chans[0][idx];
                        r = src->chans[1][idx];
                    } else {
                        l = r = src->chans[0][idx];
                    }
                }
                out[(size_t)i * 2u] = l * gain;
                out[(size_t)i * 2u + 1u] = r * gain;
            }
            pos += (size_t)std::min<size_t>(frames, available);
            if (pos >= total) {
                if (loop_.load(std::memory_order_relaxed)) {
                    pos = 0;
                } else {
                    // stop at the end; the loop above stops the device next time round
                    playing_.store(false);
                    position_.store((double)total / src->sampleRate);
                }
            }
            position_.store((double)pos / src->sampleRate);
        }
        std::memcpy(data, out, sizeof(float) * (size_t)frames * 2u);
        impl_->render->ReleaseBuffer(frames, 0);
    }
}

} // namespace melscope
