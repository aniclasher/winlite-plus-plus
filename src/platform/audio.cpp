#include "platform/audio.hpp"

#include <audiopolicy.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <objbase.h>
#include <propidl.h>
#include <propsys.h>

#include <algorithm>
#include <atomic>
#include <cwchar>
#include <mutex>

namespace winlite {

namespace {

// Avoid duplicate-symbol issues from <initguid.h> by defining PKEY_Device_FriendlyName directly.
const PROPERTYKEY kPkeyDeviceFriendlyName = {
    { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } },
    14
};

class VolumeCallback final : public IAudioEndpointVolumeCallback {
public:
    using NotifyFn = std::function<void(float, bool)>;

    explicit VolumeCallback(NotifyFn fn) : fn_(std::move(fn)) {}

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(refCount_.fetch_add(1, std::memory_order_relaxed) + 1);
    }

    ULONG STDMETHODCALLTYPE Release() override {
        LONG ref = refCount_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (ref == 0) {
            delete this;
            return 0;
        }
        return static_cast<ULONG>(ref);
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override {
        if (!ppvObject) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IAudioEndpointVolumeCallback)) {
            *ppvObject = static_cast<IAudioEndpointVolumeCallback*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA pNotify) override {
        if (!pNotify || !fn_) return S_OK;
        float vol = std::clamp(pNotify->fMasterVolume, 0.0f, 1.0f);
        bool muted = pNotify->bMuted != FALSE;
        fn_(vol, muted);
        return S_OK;
    }

private:
    std::atomic<LONG> refCount_{ 1 };
    NotifyFn fn_;
};

class DeviceNotifyClient final : public IMMNotificationClient {
public:
    explicit DeviceNotifyClient(std::atomic<bool>& flag) : needsRebind_(flag) {}

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(refCount_.fetch_add(1, std::memory_order_relaxed) + 1);
    }

    ULONG STDMETHODCALLTYPE Release() override {
        LONG ref = refCount_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (ref == 0) {
            delete this;
            return 0;
        }
        return static_cast<ULONG>(ref);
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override {
        if (!ppvObject) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMMNotificationClient)) {
            *ppvObject = static_cast<IMMNotificationClient*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }

    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
        if (flow == eRender && role == eConsole) {
            needsRebind_.store(true, std::memory_order_release);
        }
        return S_OK;
    }

private:
    std::atomic<LONG> refCount_{ 1 };
    std::atomic<bool>& needsRebind_;
};

} // namespace

struct AudioService::Impl {
    mutable std::mutex mutex;
    AudioInfo info;
    ChangeCallback onChange;

    bool comOwned = false;
    std::atomic<bool> needsRebind{ false };

    IMMDeviceEnumerator* enumerator = nullptr;
    IMMDevice* device = nullptr;
    IAudioEndpointVolume* endpointVol = nullptr;
    VolumeCallback* volCb = nullptr;
    DeviceNotifyClient* devCb = nullptr;

    void releaseEndpoint() {
        if (endpointVol && volCb) {
            endpointVol->UnregisterControlChangeNotify(volCb);
        }
        if (volCb) {
            volCb->Release();
            volCb = nullptr;
        }
        if (endpointVol) {
            endpointVol->Release();
            endpointVol = nullptr;
        }
        if (device) {
            device->Release();
            device = nullptr;
        }
    }

    static std::wstring queryDeviceName(IMMDevice* dev) {
        if (!dev) return L"Default Audio";
        std::wstring result = L"Speakers";
        IPropertyStore* props = nullptr;
        if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props)) && props) {
            PROPVARIANT var;
            PropVariantInit(&var);
            if (SUCCEEDED(props->GetValue(kPkeyDeviceFriendlyName, &var)) && var.vt == VT_LPWSTR && var.pwszVal) {
                result = var.pwszVal;
            }
            PropVariantClear(&var);
            props->Release();
        }
        return result;
    }

    bool bindEndpoint() {
        releaseEndpoint();
        if (!enumerator) return false;

        HRESULT hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
        if (FAILED(hr) || !device) {
            device = nullptr;
            return false;
        }

        hr = device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                              reinterpret_cast<void**>(&endpointVol));
        if (FAILED(hr) || !endpointVol) {
            endpointVol = nullptr;
            device->Release();
            device = nullptr;
            return false;
        }

        std::wstring devName = queryDeviceName(device);
        float vol = 0.0f;
        BOOL muted = FALSE;
        endpointVol->GetMasterVolumeLevelScalar(&vol);
        endpointVol->GetMute(&muted);

        {
            std::lock_guard<std::mutex> lock(mutex);
            info.volume = std::clamp(vol, 0.0f, 1.0f);
            info.muted = (muted != FALSE);
            info.deviceName = std::move(devName);
        }

        volCb = new VolumeCallback([this](float newVol, bool newMuted) {
            AudioInfo snap;
            ChangeCallback cbCopy;
            bool changed = false;
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (std::abs(info.volume - newVol) > 0.0005f || info.muted != newMuted) {
                    info.volume = newVol;
                    info.muted = newMuted;
                    changed = true;
                }
                snap = info;
                cbCopy = onChange;
            }
            if (changed && cbCopy) {
                cbCopy(snap, true);
            }
        });
        endpointVol->RegisterControlChangeNotify(volCb);
        needsRebind.store(false, std::memory_order_release);
        return true;
    }

    void ensureBound() {
        if (needsRebind.load(std::memory_order_acquire) || !endpointVol) {
            bindEndpoint();
        }
    }
};

AudioService::AudioService() : impl_(std::make_unique<Impl>()) {}

AudioService::~AudioService() {
    shutdown();
}

bool AudioService::init(ChangeCallback onChange) {
    shutdown();
    impl_->onChange = std::move(onChange);

    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (hr == S_OK || hr == S_FALSE) {
        impl_->comOwned = true;
    } else if (hr != RPC_E_CHANGED_MODE) {
        return false;
    }

    hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                          __uuidof(IMMDeviceEnumerator),
                          reinterpret_cast<void**>(&impl_->enumerator));
    if (FAILED(hr) || !impl_->enumerator) {
        impl_->enumerator = nullptr;
        return false;
    }

    impl_->devCb = new DeviceNotifyClient(impl_->needsRebind);
    impl_->enumerator->RegisterEndpointNotificationCallback(impl_->devCb);

    return impl_->bindEndpoint();
}

void AudioService::shutdown() {
    if (!impl_) return;
    impl_->releaseEndpoint();
    if (impl_->enumerator && impl_->devCb) {
        impl_->enumerator->UnregisterEndpointNotificationCallback(impl_->devCb);
    }
    if (impl_->devCb) {
        impl_->devCb->Release();
        impl_->devCb = nullptr;
    }
    if (impl_->enumerator) {
        impl_->enumerator->Release();
        impl_->enumerator = nullptr;
    }
    if (impl_->comOwned) {
        CoUninitialize();
        impl_->comOwned = false;
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->onChange = {};
}

bool AudioService::rebindDefaultDevice() {
    return impl_->bindEndpoint();
}

void AudioService::refresh() {
    impl_->ensureBound();
    if (!impl_->endpointVol) return;

    float vol = 0.0f;
    BOOL muted = FALSE;
    if (SUCCEEDED(impl_->endpointVol->GetMasterVolumeLevelScalar(&vol)) &&
        SUCCEEDED(impl_->endpointVol->GetMute(&muted))) {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->info.volume = std::clamp(vol, 0.0f, 1.0f);
        impl_->info.muted = (muted != FALSE);
    }
}

AudioInfo AudioService::getInfo() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->info;
}

bool AudioService::setVolume(float level01) {
    impl_->ensureBound();
    if (!impl_->endpointVol) return false;

    float clamped = std::clamp(level01, 0.0f, 1.0f);
    HRESULT hr = impl_->endpointVol->SetMasterVolumeLevelScalar(clamped, nullptr);
    if (FAILED(hr)) {
        if (impl_->bindEndpoint()) {
            hr = impl_->endpointVol->SetMasterVolumeLevelScalar(clamped, nullptr);
        }
    }
    if (FAILED(hr)) return false;

    // Unmute when raising volume explicitly above 0 from mute? Keep mute state explicit.
    AudioInfo snap;
    ChangeCallback cbCopy;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->info.volume = clamped;
        snap = impl_->info;
        cbCopy = impl_->onChange;
    }
    if (cbCopy) {
        cbCopy(snap, true);
    }
    return true;
}

bool AudioService::adjustVolume(float delta) {
    AudioInfo cur = getInfo();
    return setVolume(cur.volume + delta);
}

bool AudioService::toggleMute() {
    AudioInfo cur = getInfo();
    return setMute(!cur.muted);
}

bool AudioService::setMute(bool muted) {
    impl_->ensureBound();
    if (!impl_->endpointVol) return false;

    HRESULT hr = impl_->endpointVol->SetMute(muted ? TRUE : FALSE, nullptr);
    if (FAILED(hr)) {
        if (impl_->bindEndpoint()) {
            hr = impl_->endpointVol->SetMute(muted ? TRUE : FALSE, nullptr);
        }
    }
    if (FAILED(hr)) return false;

    AudioInfo snap;
    ChangeCallback cbCopy;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->info.muted = muted;
        snap = impl_->info;
        cbCopy = impl_->onChange;
    }
    if (cbCopy) {
        cbCopy(snap, true);
    }
    return true;
}

void AudioService::hideNativeVolumeFlyout() {
    EnumWindows([](HWND hwnd, LPARAM) -> BOOL {
        if (!IsWindowVisible(hwnd)) return TRUE;

        wchar_t cls[64] = {};
        if (GetClassNameW(hwnd, cls, 63) <= 0) return TRUE;
        if (wcscmp(cls, L"NativeHWNDHost") != 0) return TRUE;

        // Verify it's the compact Win10 audio/brightness OSD host (DirectUIHWND child, no title, small rect).
        if (GetWindowTextLengthW(hwnd) != 0) return TRUE;
        HWND child = FindWindowExW(hwnd, nullptr, L"DirectUIHWND", nullptr);
        if (!child) return TRUE;

        RECT r{};
        if (!GetWindowRect(hwnd, &r)) return TRUE;
        int w = r.right - r.left;
        int h = r.bottom - r.top;
        if (w > 0 && w <= 360 && h > 0 && h <= 280) {
            ShowWindowAsync(hwnd, SW_HIDE);
        }
        return TRUE;
    }, 0);
}

} // namespace winlite
