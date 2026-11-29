// audiofile.cpp -- WAV by hand, everything else through Media Foundation.
#include "audiofile.h"

#include <windows.h>

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace melscope {
namespace {

std::string narrow(const std::wstring& w)
{
    std::string out;
    out.reserve(w.size());
    for (wchar_t c : w) out.push_back(c < 128 ? (char)c : '?');
    return out;
}

std::wstring lowerExtension(const std::wstring& path)
{
    const size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos) return std::wstring();
    std::wstring ext = path.substr(dot + 1);
    for (wchar_t& c : ext) c = (wchar_t)towlower(c);
    return ext;
}

// ------------------------------------------------------------------------ WAV
struct WavFormat {
    int format = 0;   // 1 = PCM, 3 = IEEE float, 0xFFFE = extensible
    int channels = 0;
    int sampleRate = 0;
    int bits = 0;
    int blockAlign = 0;
    long dataOffset = 0;
    long dataBytes = 0;
};

bool readWavFormat(FILE* f, WavFormat& fmt)
{
    char riff[12];
    if (std::fread(riff, 1, 12, f) != 12) return false;
    if (std::memcmp(riff, "RIFF", 4) != 0 || std::memcmp(riff + 8, "WAVE", 4) != 0) return false;

    bool haveFmt = false;
    for (;;) {
        char id[4];
        unsigned int size = 0;
        if (std::fread(id, 1, 4, f) != 4) break;
        if (std::fread(&size, 4, 1, f) != 1) break;
        if (std::memcmp(id, "fmt ", 4) == 0) {
            std::vector<unsigned char> b(size);
            if (std::fread(b.data(), 1, size, f) != size) break;
            if (size < 16) break;
            fmt.format = *(short*)&b[0];
            fmt.channels = *(short*)&b[2];
            fmt.sampleRate = *(int*)&b[4];
            fmt.blockAlign = *(short*)&b[12];
            fmt.bits = *(short*)&b[14];
            if (fmt.format == 0xFFFE && size >= 26) fmt.format = *(short*)&b[24]; // sub-format
            haveFmt = true;
        } else if (std::memcmp(id, "data", 4) == 0) {
            fmt.dataOffset = std::ftell(f);
            fmt.dataBytes = (long)size;
            if (haveFmt) break;
            std::fseek(f, (long)size + (long)(size & 1), SEEK_CUR);
        } else {
            std::fseek(f, (long)size + (long)(size & 1), SEEK_CUR);
        }
    }
    return haveFmt && fmt.channels > 0 && fmt.sampleRate > 0 && fmt.bits > 0 && fmt.dataBytes > 0;
}

inline double sampleFromBytes(const unsigned char* p, int format, int bits)
{
    if (format == 3) {
        if (bits == 32) {
            float v;
            std::memcpy(&v, p, 4);
            return (double)v;
        }
        if (bits == 64) {
            double v;
            std::memcpy(&v, p, 8);
            return v;
        }
        return 0.0;
    }
    if (bits == 8) return ((double)p[0] - 128.0) / 128.0; // unsigned
    if (bits == 16) return (double)((short)(p[0] | (p[1] << 8))) / 32768.0;
    if (bits == 24) {
        int s = (int)p[0] | ((int)p[1] << 8) | ((int)p[2] << 16);
        if (s & 0x800000) s |= ~0xFFFFFF;
        return (double)s / 8388608.0;
    }
    if (bits == 32) {
        int s;
        std::memcpy(&s, p, 4);
        return (double)s / 2147483648.0;
    }
    return 0.0;
}

bool readWav(const std::wstring& path, OfflineSource& out, std::wstring& error)
{
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) {
        error = L"could not open the file";
        return false;
    }
    WavFormat fmt;
    if (!readWavFormat(f, fmt)) {
        std::fclose(f);
        error = L"not a WAV file this reader understands";
        return false;
    }
    if (fmt.format != 1 && fmt.format != 3) {
        std::fclose(f);
        error = L"compressed WAV (format " + std::to_wstring(fmt.format) + L") is not supported";
        return false;
    }
    if (fmt.channels > kMaxAudioChannels) {
        std::fclose(f);
        error = L"more than " + std::to_wstring(kMaxAudioChannels) + L" channels";
        return false;
    }
    const int bytesPer = fmt.bits / 8;
    if (bytesPer <= 0 || fmt.blockAlign < bytesPer * fmt.channels) {
        std::fclose(f);
        error = L"malformed WAV header";
        return false;
    }
    std::fseek(f, fmt.dataOffset, SEEK_SET);
    const long frames = fmt.dataBytes / fmt.blockAlign;
    std::vector<unsigned char> block((size_t)fmt.blockAlign * 4096);
    out.chans.assign((size_t)fmt.channels, std::vector<float>());
    for (auto& c : out.chans) c.reserve((size_t)frames);
    long done = 0;
    while (done < frames) {
        const long want = std::min<long>(4096, frames - done);
        const size_t got = std::fread(block.data(), (size_t)fmt.blockAlign, (size_t)want, f);
        if (got == 0) break;
        for (size_t i = 0; i < got; ++i) {
            const unsigned char* frame = &block[i * (size_t)fmt.blockAlign];
            for (int c = 0; c < fmt.channels; ++c)
                out.chans[(size_t)c].push_back((float)sampleFromBytes(frame + (size_t)c * bytesPer,
                                                                     fmt.format, fmt.bits));
        }
        done += (long)got;
    }
    std::fclose(f);
    if (done <= 0) {
        error = L"the WAV holds no samples";
        return false;
    }
    out.channels = fmt.channels;
    out.sampleRate = (double)fmt.sampleRate;
    out.format = fmt.format == 3 ? L"WAV float" : L"WAV";
    if (fmt.format == 3) out.format += L" ";
    if (fmt.format != 3) out.format += std::to_wstring(fmt.bits) + L"-bit";
    return true;
}

// ------------------------------------------------------------- Media Foundation
struct MfRuntime {
    bool started = false;
    MfRuntime() { started = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE)); }
    ~MfRuntime()
    {
        if (started) MFShutdown();
    }
};

bool decodeWithMediaFoundation(const std::wstring& path, OfflineSource& out, std::wstring& error)
{
    static MfRuntime runtime;
    if (!runtime.started) {
        error = L"Media Foundation is not available on this system";
        return false;
    }

    IMFSourceReader* reader = nullptr;
    HRESULT hr = MFCreateSourceReaderFromURL(path.c_str(), nullptr, &reader);
    if (FAILED(hr) || !reader) {
        error = L"no decoder for this file (Windows Media Foundation could not open it)";
        return false;
    }

    // What the source offers, so the output type can ask for the same rate.
    UINT32 nativeChannels = 2;
    IMFMediaType* native = nullptr;
    if (SUCCEEDED(reader->GetNativeMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, &native)) && native) {
        native->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &nativeChannels);
        native->Release();
    }
    const UINT32 wantChannels = std::min<UINT32>(std::max<UINT32>(1, nativeChannels), kMaxAudioChannels);

    // Float is what the analysis wants; some decoders only hand out PCM16, which is
    // converted below. Channel count is requested explicitly so surround is mixed
    // down by the reader rather than by us.
    IMFMediaType* outType = nullptr;
    MFCreateMediaType(&outType);
    outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    struct Attempt {
        const GUID* sub;
        UINT32 channels;
    };
    const Attempt attempts[] = { { &MFAudioFormat_Float, wantChannels },
                                 { &MFAudioFormat_Float, 2 },
                                 { &MFAudioFormat_PCM, wantChannels },
                                 { &MFAudioFormat_PCM, 2 } };
    bool set = false;
    for (const Attempt& a : attempts) {
        outType->SetGUID(MF_MT_SUBTYPE, *a.sub);
        outType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, a.channels);
        if (SUCCEEDED(reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, outType))) {
            set = true;
            break;
        }
    }
    outType->Release();
    if (!set) {
        reader->Release();
        error = L"the decoder refused every format this app can read";
        return false;
    }

    IMFMediaType* current = nullptr;
    UINT32 channels = 2, rate = 48000;
    GUID subtype = MFAudioFormat_Float;
    if (SUCCEEDED(reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, &current)) && current) {
        current->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels);
        current->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
        current->GetGUID(MF_MT_SUBTYPE, &subtype);
        current->Release();
    }
    if (channels < 1) channels = 1;
    if (channels > (UINT32)kMaxAudioChannels) {
        reader->Release();
        error = L"more than " + std::to_wstring(kMaxAudioChannels) + L" channels";
        return false;
    }

    out.chans.assign((size_t)channels, std::vector<float>());
    const bool isFloat = IsEqualGUID(subtype, MFAudioFormat_Float);
    DWORD flags = 0;
    LONGLONG timestamp = 0;
    for (;;) {
        IMFSample* sample = nullptr;
        hr = reader->ReadSample(MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, nullptr, &flags, &timestamp, &sample);
        if (FAILED(hr)) break;
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
            if (sample) sample->Release();
            break;
        }
        if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
            // A mid-stream format change is rare for audio files; keep the first one
            // and stop rather than mixing two layouts silently.
            if (sample) sample->Release();
            break;
        }
        if (sample) {
            IMFMediaBuffer* buffer = nullptr;
            if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buffer)) && buffer) {
                BYTE* data = nullptr;
                DWORD length = 0;
                if (SUCCEEDED(buffer->Lock(&data, nullptr, &length)) && data) {
                    if (isFloat) {
                        const size_t frames = (size_t)length / (sizeof(float) * (size_t)channels);
                        const float* src = (const float*)data;
                        for (size_t i = 0; i < frames; ++i)
                            for (UINT32 c = 0; c < channels; ++c)
                                out.chans[(size_t)c].push_back(src[i * channels + c]);
                    } else {
                        const size_t frames = (size_t)length / (sizeof(short) * (size_t)channels);
                        const short* src = (const short*)data;
                        for (size_t i = 0; i < frames; ++i)
                            for (UINT32 c = 0; c < channels; ++c)
                                out.chans[(size_t)c].push_back((float)(src[i * channels + c] / 32768.0));
                    }
                    buffer->Unlock();
                }
                buffer->Release();
            }
            sample->Release();
        }
    }
    reader->Release();

    if (out.chans.empty() || out.chans[0].empty()) {
        error = L"the file decoded to no samples";
        return false;
    }
    out.channels = (int)channels;
    out.sampleRate = (double)rate;
    const std::wstring ext = lowerExtension(path);
    out.format = L"";
    for (wchar_t& c : std::wstring(ext)) out.format.push_back((wchar_t)towupper(c));
    if (out.format.empty()) out.format = L"audio";
    return true;
}

} // namespace

bool loadAudioFile(const std::wstring& path, OfflineSource& out, std::wstring& error)
{
    error.clear();
    out = OfflineSource();
    out.path = path;

    const std::wstring ext = lowerExtension(path);
    const bool looksWav = ext == L"wav" || ext == L"wave" || ext == L"bwf";

    // Probe the first four bytes so a WAV with the wrong extension still gets the
    // exact reader.
    bool isRiff = false;
    if (FILE* f = _wfopen(path.c_str(), L"rb")) {
        char head[4] = {};
        if (std::fread(head, 1, 4, f) == 4 && std::memcmp(head, "RIFF", 4) == 0) isRiff = true;
        std::fclose(f);
    } else {
        error = L"could not open the file";
        return false;
    }

    if (isRiff || looksWav) {
        OfflineSource wav;
        wav.path = path;
        std::wstring wavError;
        if (readWav(path, wav, wavError)) {
            out = std::move(wav);
            return true;
        }
        // A WAV the direct reader rejects (RF64, an unusual codec) may still decode
        // through Media Foundation, so keep going instead of failing here.
        if (isRiff && wavError.find(L"compressed") == std::wstring::npos) {
            OfflineSource mf;
            mf.path = path;
            std::wstring mfError;
            if (decodeWithMediaFoundation(path, mf, mfError)) {
                out = std::move(mf);
                return true;
            }
        }
        if (isRiff) {
            error = wavError;
            return false;
        }
    }
    return decodeWithMediaFoundation(path, out, error);
}

} // namespace melscope
