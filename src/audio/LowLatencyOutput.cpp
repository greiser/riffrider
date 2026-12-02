#include "audio/LowLatencyOutput.h"

#ifndef _WIN32

namespace rm {
struct LowLatencyOutput::Impl {};
LowLatencyOutput::LowLatencyOutput() = default;
LowLatencyOutput::~LowLatencyOutput() = default;
bool LowLatencyOutput::open(int, Callback, void*) { return false; }
void LowLatencyOutput::close() {}
void LowLatencyOutput::pause() {}
void LowLatencyOutput::resume() {}
std::string LowLatencyOutput::deviceName() const { return {}; }
} // namespace rm

#else

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <avrt.h>
#include <functiondiscoverykeys_devpkey.h>
#include <ksmedia.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <future>
#include <mutex>
#include <thread>
#include <cstdio>
#include <cstdlib>

#pragma comment(lib, "avrt.lib")
#pragma comment(lib, "ole32.lib")

namespace rm {

namespace {

template <class T> void SafeRelease(T*& p)
{
    if (p) { p->Release(); p = nullptr; }
}

// Follows the default output device: a change asks the render thread to re-open the stream.
class DefaultDeviceWatch final : public IMMNotificationClient {
public:
    std::atomic<bool>* reopen = nullptr;
    HANDLE wake = nullptr;
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }       // owned by Impl, not reference counted
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** pp) override
    {
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMMNotificationClient)) { *pp = this; return S_OK; }
        *pp = nullptr;
        return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override
    {
        if (flow == eRender && role == eConsole && reopen) { reopen->store(true); SetEvent(wake); }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
};

} // namespace

struct LowLatencyOutput::Impl {
    LowLatencyOutput* owner = nullptr;
    Callback cb = nullptr;
    void* user = nullptr;
    int rate = 44100;

    std::thread th;
    std::atomic<bool> stop{false};
    std::atomic<bool> wantRun{true};
    std::atomic<bool> reopen{false};
    HANDLE wake = nullptr;          // control: pause / resume / close / device change
    HANDLE ready = nullptr;         // audio: the engine took a period
    HANDLE timer = nullptr;         // the short delay before a top-up (high resolution)

    std::mutex m;                   // guards: name, paused (not taken while streaming)
    std::condition_variable cv;
    bool paused = false;
    std::string name;

    IMMDeviceEnumerator* enumr = nullptr;
    DefaultDeviceWatch watch;
    IAudioClient* client = nullptr;
    IAudioRenderClient* render = nullptr;
    bool started = false;
    UINT32 bufFrames = 0;
    UINT32 period = 441;

    // Adaptive pacing (see the header): the delay after the engine's event, the margin above one period.
    int32_t delayUs = 0;            // measured: a 2 ms wait saved ~2 ms but a late timer wake (up to ~10 ms) dropped out
    int32_t marginUs = 2000;
    UINT32 margin = 0;
    uint32_t settle = 0;            // periods since the stream started (the first ones may run dry while it settles)

    bool openStream();
    void closeStream();
    bool topUp(bool prime);
    void run(std::promise<bool>* opened);
    void setPaused(bool p)
    {
        { std::lock_guard l(m); paused = p; }
        cv.notify_all();
    }
};

bool LowLatencyOutput::Impl::openStream()
{
    IMMDevice* dev = nullptr;
    if (FAILED(enumr->GetDefaultAudioEndpoint(eRender, eConsole, &dev))) return false;
    std::string nm;
    IPropertyStore* props = nullptr;
    if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props))) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR && v.pwszVal) {
            const int n = WideCharToMultiByte(CP_UTF8, 0, v.pwszVal, -1, nullptr, 0, nullptr, nullptr);
            if (n > 1) {
                nm.resize(size_t(n - 1));
                WideCharToMultiByte(CP_UTF8, 0, v.pwszVal, -1, nm.data(), n, nullptr, nullptr);
            }
        }
        PropVariantClear(&v);
        props->Release();
    }
    HRESULT hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client));
    dev->Release();
    if (FAILED(hr)) { client = nullptr; return false; }

    WAVEFORMATEXTENSIBLE wf{};
    wf.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    wf.Format.nChannels = 2;
    wf.Format.nSamplesPerSec = DWORD(rate);
    wf.Format.wBitsPerSample = 32;
    wf.Format.nBlockAlign = 8;
    wf.Format.nAvgBytesPerSec = DWORD(rate) * 8;
    wf.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    wf.Samples.wValidBitsPerSample = 32;
    wf.dwChannelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
    wf.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;

    REFERENCE_TIME defPeriod = 100000, minPeriod = 0;
    client->GetDevicePeriod(&defPeriod, &minPeriod);
    // 40 ms of room: the stream is kept at about one period plus the margin; the rest is headroom for a slow machine.
    const DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                        AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 400000, 0, &wf.Format, nullptr);
    if (FAILED(hr)) { closeStream(); return false; }
    if (FAILED(client->SetEventHandle(ready)) || FAILED(client->GetBufferSize(&bufFrames)) ||
        FAILED(client->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void**>(&render)))) {
        closeStream();
        return false;
    }
    period = UINT32(std::max<int64_t>(64, (int64_t(defPeriod) * rate + 5000000) / 10000000));
    period = std::min(period, bufFrames / 2);
    if (margin == 0) margin = std::max<UINT32>(32, UINT32(int64_t(rate) * marginUs / 1000000));
    owner->m_period.store(period, std::memory_order_relaxed);
    owner->m_bufferFrames.store(bufFrames, std::memory_order_relaxed);
    owner->m_margin.store(margin, std::memory_order_relaxed);
    owner->m_delayUs.store(delayUs, std::memory_order_relaxed);
    { std::lock_guard l(m); name = nm; }
    started = false;
    return true;
}

void LowLatencyOutput::Impl::closeStream()
{
    if (client && started) client->Stop();
    started = false;
    SafeRelease(render);
    SafeRelease(client);
}

// Audio thread: fill the client buffer to one engine period plus the margin. False: the device is gone.
bool LowLatencyOutput::Impl::topUp(bool prime)
{
    UINT32 pad = 0;
    if (FAILED(client->GetCurrentPadding(&pad))) return false;
    if (prime) settle = 0;
    else if (settle < 50) ++settle;
    if (!prime && pad == 0 && settle >= 50) {
        // The engine's pass came before this top-up: the buffer ran dry. From now on: no wait, a larger margin.
        owner->m_late.fetch_add(1, std::memory_order_relaxed);
        delayUs = std::max<int32_t>(0, delayUs - 2000);
        margin = std::min<UINT32>(margin + period / 4, bufFrames / 2);
        owner->m_margin.store(margin, std::memory_order_relaxed);
        owner->m_delayUs.store(delayUs, std::memory_order_relaxed);
    }
    if (!prime && settle >= 50 && pad < owner->m_minPad.load(std::memory_order_relaxed)) owner->m_minPad.store(pad, std::memory_order_relaxed);
    const UINT32 target = std::min(bufFrames, period + margin);
    if (pad >= target) return true;
    UINT32 n = target - pad;
    // The callback's crossfades want a block of at least 256 frames; the next top-up takes correspondingly less.
    n = std::min(std::max<UINT32>(n, 256), bufFrames - pad);
    BYTE* data = nullptr;
    if (FAILED(render->GetBuffer(n, &data))) return false;
    cb(user, reinterpret_cast<float*>(data), n);
    render->ReleaseBuffer(n, 0);
    return true;
}

void LowLatencyOutput::Impl::run(std::promise<bool>* opened)
{
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool ok = SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                         reinterpret_cast<void**>(&enumr)));
    if (ok) ok = openStream();
    if (ok) {
        watch.reopen = &reopen;
        watch.wake = wake;
        enumr->RegisterEndpointNotificationCallback(&watch);
    }
    opened->set_value(ok);
    if (!ok) {
        closeStream();
        SafeRelease(enumr);
        if (SUCCEEDED(co)) CoUninitialize();
        return;
    }
    LARGE_INTEGER qpf, evAt{}, lastEv{};
    QueryPerformanceFrequency(&qpf);
    DWORD taskIndex = 0;
    HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIndex);
    if (!timer) delayUs = 0;   // no high-resolution timer: hand each period over at once
    owner->m_delayUs.store(delayUs, std::memory_order_relaxed);

    while (!stop.load()) {
        if (reopen.exchange(false)) closeStream();
        if (!wantRun.load()) {
            if (client && started) client->Stop();
            started = false;
            setPaused(true);                                 // no callback runs from here until resume()
            WaitForSingleObject(wake, 100);
            continue;
        }
        if (!client) {
            if (!openStream()) {
                WaitForSingleObject(wake, 300);
                continue;
            }
        }
        if (!started) {
            if (!topUp(true) || FAILED(client->Start())) { closeStream(); continue; }
            started = true;
        }
        HANDLE hs[2] = {ready, wake};
        const DWORD r = WaitForMultipleObjects(2, hs, FALSE, 200);
        if (r == WAIT_OBJECT_0 + 1) continue;               // control
        if (r == WAIT_OBJECT_0) {
            QueryPerformanceCounter(&evAt);
            if (lastEv.QuadPart) {
                const int64_t gap = (evAt.QuadPart - lastEv.QuadPart) * 1000000 / qpf.QuadPart;
                if (gap > owner->m_maxGapUs.load(std::memory_order_relaxed)) owner->m_maxGapUs.store(gap, std::memory_order_relaxed);
            }
            lastEv = evAt;
        }
        if (r == WAIT_OBJECT_0 && delayUs > 0) {
            // Hand the period over shortly before the engine's next pass (it is about one period after this event).
            LARGE_INTEGER due;
            due.QuadPart = -int64_t(delayUs) * 10;
            if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
                HANDLE ts[2] = {timer, wake};
                if (WaitForMultipleObjects(2, ts, FALSE, 100) == WAIT_OBJECT_0 + 1) {
                    CancelWaitableTimer(timer);
                    SetEvent(wake);                          // handle the control request at the loop's top
                    if (!wantRun.load() || stop.load() || reopen.load()) continue;
                }
            }
        }
        if (r == WAIT_OBJECT_0) {
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            const int64_t us = (now.QuadPart - evAt.QuadPart) * 1000000 / qpf.QuadPart - delayUs;
            if (us > owner->m_maxWakeLateUs.load(std::memory_order_relaxed)) owner->m_maxWakeLateUs.store(us, std::memory_order_relaxed);
        }
        if (!topUp(false)) closeStream();                    // device lost: re-open on the (new) default device
    }
    if (enumr) enumr->UnregisterEndpointNotificationCallback(&watch);
    closeStream();
    SafeRelease(enumr);
    if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
    setPaused(true);
    if (SUCCEEDED(co)) CoUninitialize();
}

LowLatencyOutput::LowLatencyOutput() = default;

LowLatencyOutput::~LowLatencyOutput() { close(); }

bool LowLatencyOutput::open(int sampleRate, Callback cb, void* user)
{
    if (m_impl) return true;
    auto im = std::make_unique<Impl>();
    im->owner = this;
    im->cb = cb;
    im->user = user;
    im->rate = sampleRate;
    // Dev: RIFFRIDER_AUDIO_PACE=<delay us>,<margin us> (measurements of the pacing; the defaults are the measured choice).
    if (const char* pace = std::getenv("RIFFRIDER_AUDIO_PACE")) {
        int d = -1, m = -1;
        if (std::sscanf(pace, "%d,%d", &d, &m) == 2 && d >= 0 && d <= 8000 && m >= 500 && m <= 20000) {
            im->delayUs = d;
            im->marginUs = m;
        }
    }
    im->wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    im->ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    im->timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!im->wake || !im->ready) {
        if (im->wake) CloseHandle(im->wake);
        if (im->ready) CloseHandle(im->ready);
        if (im->timer) CloseHandle(im->timer);
        return false;
    }
    std::promise<bool> opened;
    auto ok = opened.get_future();
    Impl* p = im.get();
    im->th = std::thread([p, &opened] { p->run(&opened); });
    if (!ok.get()) {
        im->th.join();
        CloseHandle(im->wake);
        CloseHandle(im->ready);
        if (im->timer) CloseHandle(im->timer);
        return false;
    }
    m_impl = std::move(im);
    return true;
}

void LowLatencyOutput::close()
{
    if (!m_impl) return;
    m_impl->stop = true;
    SetEvent(m_impl->wake);
    m_impl->th.join();
    CloseHandle(m_impl->wake);
    CloseHandle(m_impl->ready);
    if (m_impl->timer) CloseHandle(m_impl->timer);
    m_impl.reset();
}

void LowLatencyOutput::pause()
{
    if (!m_impl) return;
    m_impl->wantRun = false;
    SetEvent(m_impl->wake);
    std::unique_lock l(m_impl->m);
    m_impl->cv.wait_for(l, std::chrono::seconds(2), [this] { return m_impl->paused; });
}

void LowLatencyOutput::resume()
{
    if (!m_impl) return;
    {
        std::lock_guard l(m_impl->m);
        m_impl->paused = false;
        m_impl->wantRun = true;
    }
    SetEvent(m_impl->wake);
}

std::string LowLatencyOutput::deviceName() const
{
    if (!m_impl) return {};
    std::lock_guard l(m_impl->m);
    return m_impl->name;
}

} // namespace rm

#endif
