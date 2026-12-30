/* COM and WinRT stay on a private MTA. The UI thread only submits samples
 * and reads snapshots. No WinRT callbacks can outlive the worker or DLL. */
#include "media.h"
#include <windows.h>
#include <roapi.h>
#include <memory>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Control.h>

namespace {
using namespace winrt::Windows::Media::Control;
using Manager = GlobalSystemMediaTransportControlsSessionManager;
using Status = GlobalSystemMediaTransportControlsSessionPlaybackStatus;
using Async = winrt::Windows::Foundation::AsyncStatus;

SRWLOCK gate = SRWLOCK_INIT;
CONDITION_VARIABLE ready = CONDITION_VARIABLE_INIT;
HANDLE thread;
unsigned requests;
bool stopping;
MediaSample sample{MEDIA_UNAVAILABLE, -1, 0};

bool stop_requested()
{
    AcquireSRWLockShared(&gate);
    bool stop = stopping;
    ReleaseSRWLockShared(&gate);
    return stop;
}

struct Reader {
    Manager sessions{nullptr};
    winrt::com_ptr<IMMDeviceEnumerator> devices;
    winrt::com_ptr<IAudioMeterInformation> meter;
    winrt::hstring current;

    PlaybackState playback()
    {
        try {
            if (!sessions) {
                auto op = Manager::RequestAsync();
                for (int i = 0; op.Status() == Async::Started && i < 100; ++i) {
                    if (stop_requested()) break;
                    Sleep(10);
                }
                if (op.Status() != Async::Completed) {
                    op.Cancel();
                    return MEDIA_UNAVAILABLE;
                }
                sessions = op.GetResults();
                if (!sessions) return MEDIA_UNAVAILABLE;
            }
            if (stop_requested()) return MEDIA_UNAVAILABLE;
            PlaybackState result = MEDIA_NONE;
            for (auto const &session : sessions.GetSessions()) {
                if (stop_requested()) break;
                if (!session) continue;
                auto info = session.GetPlaybackInfo();
                if (!info) continue;
                auto state = info.PlaybackStatus();
                if (state == Status::Playing) return MEDIA_PLAYING;
                if (state == Status::Paused)
                    result = MEDIA_PAUSED;
                else if (result == MEDIA_NONE)
                    result = MEDIA_STOPPED;
            }
            return result;
        } catch (...) {
            sessions = nullptr;
            return MEDIA_UNAVAILABLE;
        }
    }

    float peak()
    {
        try {
            if (!devices)
                winrt::check_hresult(
                    CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(devices.put())));
            winrt::com_ptr<IMMDevice> device;
            winrt::check_hresult(devices->GetDefaultAudioEndpoint(eRender, eMultimedia, device.put()));
            LPWSTR name = nullptr;
            winrt::check_hresult(device->GetId(&name));
            std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> owned(name, CoTaskMemFree);
            bool changed = !meter || current != name;
            if (changed) current = name;
            if (changed) {
                meter = nullptr;
                winrt::check_hresult(
                    device->Activate(__uuidof(IAudioMeterInformation), CLSCTX_ALL, nullptr, meter.put_void()));
            }
            float value;
            winrt::check_hresult(meter->GetPeakValue(&value));
            return value;
        } catch (...) {
            meter = nullptr;
            devices = nullptr;
            return -1;
        }
    }
};

DWORD WINAPI sample_worker(void *wakeup)
{
    HRESULT hr = RoInitialize(RO_INIT_MULTITHREADED);
    if (FAILED(hr)) return 1;
    {
        Reader reader;
        for (;;) {
            AcquireSRWLockExclusive(&gate);
            while (!requests && !stopping)
                SleepConditionVariableSRW(&ready, &gate, INFINITE, 0);
            bool quit = stopping;
            unsigned flags = requests;
            requests = 0;
            MediaSample next = sample;
            ReleaseSRWLockExclusive(&gate);
            if (quit) break;
            if (flags & MEDIA_PLAYBACK) next.state = reader.playback();
            if (stop_requested()) break;
            if (flags & MEDIA_PEAK) {
                next.peak = reader.peak();
                ++next.peak_serial;
            }
            AcquireSRWLockExclusive(&gate);
            quit = stopping;
            if (!quit) sample = next;
            ReleaseSRWLockExclusive(&gate);
            if (quit) break;
            SetEvent(wakeup);
        }
    }
    RoUninitialize();
    return 0;
}
} // namespace

void media_request(unsigned flags, void *wakeup)
{
    if (!thread) thread = CreateThread(nullptr, 0, sample_worker, wakeup, 0, nullptr);
    if (!thread) return;
    AcquireSRWLockExclusive(&gate);
    requests |= flags;
    ReleaseSRWLockExclusive(&gate);
    WakeConditionVariable(&ready);
}

MediaSample media_snapshot()
{
    AcquireSRWLockShared(&gate);
    auto result = sample;
    ReleaseSRWLockShared(&gate);
    return result;
}

void media_shutdown()
{
    if (!thread) return;
    AcquireSRWLockExclusive(&gate);
    stopping = true;
    ReleaseSRWLockExclusive(&gate);
    WakeConditionVariable(&ready);
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
    thread = nullptr;
    requests = 0;
    stopping = false;
    sample = {MEDIA_UNAVAILABLE, -1, 0};
}
