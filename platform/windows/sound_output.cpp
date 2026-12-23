// SPDX-License-Identifier: GPL-3.0-only
#include "platform/windows/sound_output.hpp"

#include <windows.h>
#include <mmsystem.h>
#include <mmdeviceapi.h>
#include <propsys.h>
#include <avrt.h>
#include <algorithm>
#include <array>
#include <optional>

namespace librestory {
namespace {

std::string utf8(const wchar_t* text) {
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(std::max(size, 1)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), size, nullptr, nullptr);
    out.pop_back();
    return out;
}

struct Release {
    void operator()(IUnknown* object) const { object->Release(); }
};
template <class T>
using Com = std::unique_ptr<T, Release>;

// The number that waveOut has for a device now. It changes when others come and go.
std::optional<UINT> number(const std::string& id) {
    // From mmddk.h, which belongs to the driver kit.
    constexpr UINT idText = 0x0800 + 17, idSize = 0x0800 + 18;
    for (UINT i = 0; i < waveOutGetNumDevs(); ++i) {
        const auto device = reinterpret_cast<HWAVEOUT>(static_cast<UINT_PTR>(i));
        ULONG bytes = 0;
        if (waveOutMessage(device, idSize, reinterpret_cast<DWORD_PTR>(&bytes), 0) != MMSYSERR_NOERROR || bytes < sizeof(wchar_t)) continue;
        std::wstring text(bytes / sizeof(wchar_t) + 1, L'\0');
        if (waveOutMessage(device, idText, reinterpret_cast<DWORD_PTR>(text.data()), bytes) != MMSYSERR_NOERROR) continue;
        if (utf8(text.c_str()) == id) return i;
    }
    return std::nullopt;
}

// ponytail: waveOut, as measured in phase 1. WASAPI when a shorter queue is needed.
class WaveOut : public SoundOutput {
public:
    ~WaveOut() override {
        if (!device_) return;
        waveOutReset(device_);
        for (auto& block : blocks_)
            if (block.header.dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(device_, &block.header, sizeof block.header);
        waveOutClose(device_);
    }

    bool open(int rate, UINT device) {
        WAVEFORMATEX format{};
        format.wFormatTag = WAVE_FORMAT_PCM;
        format.nChannels = 2;
        format.nSamplesPerSec = static_cast<DWORD>(rate);
        format.wBitsPerSample = 16;
        format.nBlockAlign = 4;
        format.nAvgBytesPerSec = format.nSamplesPerSec * 4;
        return waveOutOpen(&device_, device, &format, 0, 0, CALLBACK_NULL) == MMSYSERR_NOERROR &&
               waveOutPause(device_) == MMSYSERR_NOERROR;
    }

    bool write(const std::int16_t* stereo, int count) override {
        Block& block = blocks_[next_];
        WAVEHDR& header = block.header;
        if (header.dwFlags & WHDR_PREPARED) {
            if (!(header.dwFlags & WHDR_DONE)) return false;
            waveOutUnprepareHeader(device_, &header, sizeof header);
        }
        count = std::min(count, blockSize);
        std::copy_n(stereo, count * 2, block.samples.begin());
        header = {};
        header.lpData = reinterpret_cast<char*>(block.samples.data());
        header.dwBufferLength = static_cast<DWORD>(count * 4);
        // A device that was unplugged refuses. The caller notices that the clock stopped.
        if (waveOutPrepareHeader(device_, &header, sizeof header) != MMSYSERR_NOERROR) return false;
        if (waveOutWrite(device_, &header, sizeof header) != MMSYSERR_NOERROR) {
            waveOutUnprepareHeader(device_, &header, sizeof header);
            header = {};
            return false;
        }
        next_ = (next_ + 1) % blocks_.size();
        return true;
    }

    void start() override { waveOutRestart(device_); }

    std::int64_t played() override {
        MMTIME time{};
        time.wType = TIME_SAMPLES;
        if (waveOutGetPosition(device_, &time, sizeof time) != MMSYSERR_NOERROR) return played_;
        // The counter has 32 bits. A driver that counts bytes wraps after hours.
        const bool bytes = time.wType == TIME_BYTES;
        const DWORD now = bytes ? time.u.cb : time.u.sample;
        const auto moved = static_cast<std::int32_t>(now - last_);
        if (moved > 0) {
            units_ += moved;
            last_ = now;
        }
        return played_ = bytes ? units_ / 4 : units_;
    }

private:
    struct Block {
        WAVEHDR header{};
        std::array<std::int16_t, blockSize * 2> samples{};
    };
    HWAVEOUT device_ = nullptr;
    std::array<Block, 10> blocks_{}; // about 0.2 seconds at 48 kHz
    std::size_t next_ = 0;
    DWORD last_ = 0;
    std::int64_t units_ = 0;
    std::int64_t played_ = 0;
};

} // namespace

std::vector<SoundDevice> windowsSounds() {
    // Fails harmlessly on a thread that already uses COM in another way.
    struct Apartment {
        HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        ~Apartment() { if (SUCCEEDED(result)) CoUninitialize(); }
    } const apartment;
    std::vector<SoundDevice> found;
    IMMDeviceEnumerator* made = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&made))))
        return found;
    const Com<IMMDeviceEnumerator> enumerator(made);
    IMMDeviceCollection* list = nullptr;
    if (FAILED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &list))) return found;
    const Com<IMMDeviceCollection> devices(list);
    UINT count = 0;
    devices->GetCount(&count);
    for (UINT i = 0; i < count; ++i) {
        IMMDevice* item = nullptr;
        if (FAILED(devices->Item(i, &item))) continue;
        const Com<IMMDevice> device(item);
        LPWSTR id = nullptr;
        IPropertyStore* store = nullptr;
        if (FAILED(device->GetId(&id))) continue;
        const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> text(id, CoTaskMemFree);
        if (FAILED(device->OpenPropertyStore(STGM_READ, &store))) continue;
        const Com<IPropertyStore> properties(store);
        // The full name, because waveOut cuts it after 31 letters.
        const PROPERTYKEY friendlyName{{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
        PROPVARIANT name{};
        if (SUCCEEDED(properties->GetValue(friendlyName, &name)) && name.vt == VT_LPWSTR) found.push_back({utf8(id), utf8(name.pwszVal)});
        PropVariantClear(&name);
    }
    return found;
}

std::unique_ptr<SoundOutput> openWindowsSound(int rate, const std::string& id) {
    const auto device = id.empty() ? std::optional(WAVE_MAPPER) : number(id);
    auto output = std::make_unique<WaveOut>();
    if (!device || !output->open(rate, *device)) return nullptr;
    return output;
}

ShortWait::ShortWait()
    : timer_(CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS)) {}

ShortWait::~ShortWait() {
    if (timer_) CloseHandle(timer_);
}

void ShortWait::operator()() {
    LARGE_INTEGER due{};
    due.QuadPart = -10'000; // 1 ms from now
    if (!timer_ || !SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE) || WaitForSingleObject(timer_, 100) != WAIT_OBJECT_0)
        Sleep(1);
}

PlaybackPriority::PlaybackPriority() {
    DWORD index = 0;
    task_ = AvSetMmThreadCharacteristicsW(L"Playback", &index);
}

PlaybackPriority::~PlaybackPriority() {
    if (task_) AvRevertMmThreadCharacteristics(task_);
}

} // namespace librestory
