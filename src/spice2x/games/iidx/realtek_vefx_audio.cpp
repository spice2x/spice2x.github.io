#ifndef SPICE64

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <unordered_map>

#include <windows.h>
#include <initguid.h>
#include <mmsystem.h>
#include <dsound.h>
#include <mediaobj.h>
#include <uuids.h>
#include <wrl/client.h>

#include "realtek_vefx_audio.h"
#include "hooks/audio/backends/mmdevice/device.h"
#include "hooks/audio/backends/mmdevice/device_collection.h"
#include "hooks/audio/backends/mmdevice/device_enumerator.h"
#include "hooks/audio/backends/wasapi/audio_client.h"
#include "hooks/audio/backends/wasapi/util.h"
#include "hooks/audio/backends/wasapi/wasapi_private.h"
#include "hooks/audio/util.h"
#include "util/detour.h"
#include "util/logging.h"
#include "util/sysutils.h"

namespace games::iidx::realtek_vefx {
    using Microsoft::WRL::ComPtr;

    static decltype(&CoCreateInstance) dsound_create = nullptr;

    struct Environment {
        int32_t id;
        float delay_ms, decay_ms, hf_ratio;
        float reflection, tail;
    };

    // SetEAXIndex uses I3DL2 timings. Realtek caps each send at 0 dB before applying
    // the environment's wet gain. Reflection and tail below are the resulting linear gains.
    static constexpr Environment environments[] = {
        {}, // off
        { 2,   1,  170, .10f, .250f, 1.00f}, // padded cell
        { 3,   2,  400, .83f, .150f, 1.00f}, // room
        { 5,   3,  500, .10f, .205f, .281f}, // living room
        {15,   7, 1490, .86f, .200f, .796f}, // alley
        {16, 162, 1490, .54f, .052f, .494f}, // forest
        {17,   7, 1490, .67f, .073f, .078f}, // city
        {18, 300, 1490, .21f, .041f, .098f}, // mountains
        {20, 179, 1490, .50f, .058f, .055f}, // plain
    };

    static std::atomic<const Environment *> environment = &environments[0];
    std::atomic<bool> eq_enabled = false;
    std::array<std::atomic<int32_t>, 10> gains {};

    bool set_environment(int32_t id) {
        for (const auto &room : environments) {
            if (room.id == id) {
                environment = &room;
                return true;
            }
        }
        environment = &environments[0];
        log_warning("iidx", "unsupported Realtek environment {}, disabling reverb and echo", id);
        return false;
    }

    static HRESULT WINAPI dsound_create_hook(REFCLSID clsid, IUnknown *outer, DWORD context,
            REFIID iid, void **object);

    bool init_audio() {
        if (dsound_create) {
            return true;
        }

        // never pass a null module to iat_try (all modules).
        auto dsound = GetModuleHandleW(L"dsound.dll");
        if (dsound) {
            dsound_create = detour::iat_try("CoCreateInstance", dsound_create_hook, dsound);
        }
        if (!dsound_create) {
            log_warning("iidx", "cannot install DirectSound effects hook");
            return false;
        }
        return true;
    }

    // configure Windows DirectSound effects as in-place DMOs, once per output stream.
    template<typename Control>
    struct Effect {
        ComPtr<IMediaObject> media;
        ComPtr<IMediaObjectInPlace> processor;
        ComPtr<Control> control;
        int32_t current = 0;

        HRESULT init(REFCLSID clsid, REFIID iid, DMO_MEDIA_TYPE &type) {
            auto hr = CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IMediaObject),
                    reinterpret_cast<void **>(media.GetAddressOf()));
            if (FAILED(hr)) {
                return hr;
            }
            SAFE_CALL("VEFX", "control", media->QueryInterface(iid,
                    reinterpret_cast<void **>(control.GetAddressOf())));
            SAFE_CALL("VEFX", "processor", media->QueryInterface(__uuidof(IMediaObjectInPlace),
                    reinterpret_cast<void **>(processor.GetAddressOf())));
            SAFE_CALL("VEFX", "SetInputType", media->SetInputType(0, &type, 0));
            SAFE_CALL("VEFX", "SetOutputType", media->SetOutputType(0, &type, 0));
            return media->AllocateStreamingResources();
        }

        template<typename Params>
        HRESULT configure(int32_t value, const Params &params) {
            // discard old delay lines on bypass or preset changes, not between buffers.
            if (current == value) {
                return S_OK;
            }
            SAFE_CALL("VEFX", "Flush", media->Flush());
            if (value) {
                SAFE_CALL("VEFX", "SetAllParameters", control->SetAllParameters(&params));
            }
            current = value;
            return S_OK;
        }

        HRESULT process(float *data, DWORD bytes) {
            return processor->Process(bytes, reinterpret_cast<BYTE *>(data), 0, DMO_INPLACE_NORMAL);
        }
    };

    struct RenderClient final : IAudioRenderClient {
        RenderClient(IAudioRenderClient *render, const WAVEFORMATEXTENSIBLE &format)
            : pReal(render), output(format) {
        }

        IAudioRenderClient *const pReal;
        BYTE *audio_buffer = nullptr;
        const WAVEFORMATEXTENSIBLE output;
        std::atomic<ULONG> refs = 1;
        std::array<Effect<IDirectSoundFXParamEq>, std::size(gains)> eq;
        Effect<IDirectSoundFXEcho> echo;
        Effect<IDirectSoundFXWavesReverb> reverb;
        bool failed = false;

        HRESULT WINAPI QueryInterface(REFIID iid, void **out) override {
            if (!out) {
                return E_POINTER;
            }
            if (iid == IID_IUnknown || iid == IID_IAudioRenderClient) {
                AddRef();
                *out = this;
                return S_OK;
            }
            return pReal->QueryInterface(iid, out);
        }

        // the render service and audio client can share an underlying reference count.
        // release the effects when DirectSound releases this wrapper, not the last service.
        ULONG WINAPI AddRef() override {
            return ++refs;
        }

        ULONG WINAPI Release() override {
            const auto remaining = --refs;
            if (!remaining) {
                pReal->Release();
                delete this;
            }
            return remaining;
        }

        HRESULT WINAPI GetBuffer(UINT32 frames, BYTE **data) override {
            const auto hr = pReal->GetBuffer(frames, data);
            if (SUCCEEDED(hr) && frames) {
                audio_buffer = *data;
            }
            return hr;
        }

        HRESULT init() {
            // use the front pair on surround endpoints. Windows effects need mono or stereo.
            auto format = output.Format;
            const auto tag = format.wFormatTag == WAVE_FORMAT_EXTENSIBLE
                ? output.SubFormat.Data1 : format.wFormatTag;
            const auto bits = format.wBitsPerSample;
            const bool pcm = tag == WAVE_FORMAT_PCM && (bits == 16 || bits == 24 || bits == 32);
            const bool floating = tag == WAVE_FORMAT_IEEE_FLOAT && bits == 32;
            if ((!pcm && !floating) || !format.nChannels
                    || format.nBlockAlign != format.nChannels * bits / 8) {
                return E_INVALIDARG;
            }

            format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
            format.wBitsPerSample = 32;
            format.nChannels = std::min<WORD>(2, format.nChannels);
            format.nBlockAlign = format.nChannels * sizeof(float);
            format.nAvgBytesPerSec = format.nBlockAlign * format.nSamplesPerSec;
            format.cbSize = 0;
            DMO_MEDIA_TYPE type {};
            type.majortype = MEDIATYPE_Audio;
            type.subtype = MEDIASUBTYPE_IEEE_FLOAT;
            type.bFixedSizeSamples = TRUE;
            type.lSampleSize = format.nBlockAlign;
            type.formattype = FORMAT_WaveFormatEx;
            type.cbFormat = sizeof(format);
            type.pbFormat = reinterpret_cast<BYTE *>(&format);

            for (auto &band : eq) {
                SAFE_CALL("VEFX", "ParamEq", band.init(GUID_DSFX_STANDARD_PARAMEQ,
                        IID_IDirectSoundFXParamEq, type));
            }

            SAFE_CALL("VEFX", "Echo", echo.init(GUID_DSFX_STANDARD_ECHO,
                    IID_IDirectSoundFXEcho, type));
            return reverb.init(GUID_DSFX_WAVES_REVERB, IID_IDirectSoundFXWavesReverb, type);
        }

        HRESULT configure(const Environment &room, bool enabled) {
            // ParamEq accepts center frequencies from 80 to 16000 Hz.
            static constexpr float centers[] = {
                80.f, 125.f, 250.f, 500.f, 1000.f, 2000.f, 4000.f, 8000.f, 12000.f, 16000.f
            };
            static_assert(std::size(centers) == std::size(gains));
            for (size_t i = 0; i < eq.size(); i++) {
                const auto db = enabled ? gains[i].load() : 0;
                const DSFXParamEq params {centers[i], 12.f, static_cast<float>(db)};
                SAFE_CALL("VEFX", "ParamEq", eq[i].configure(db, params));
            }

            // request wet-only output so neither effect turns down the dry signal.
            const DSFXEcho delay {100.f, 0.f, room.delay_ms, room.delay_ms, FALSE};
            const DSFXWavesReverb decay {0.f, 0.f, room.decay_ms, room.hf_ratio};
            SAFE_CALL("VEFX", "Echo", echo.configure(room.id, delay));
            return reverb.configure(room.id, decay);
        }

        static constexpr UINT32 block_frames = 256;

        HRESULT process(float *data, DWORD samples, const Environment &room) {
            const DWORD bytes = samples * sizeof(float);
            for (auto &band : eq) {
                if (band.current) {
                    SAFE_CALL("VEFX", "ParamEq", band.process(data, bytes));
                }
            }
            if (!room.id) {
                return S_OK;
            }

            // run early reflections in parallel with the reverb, not through it.
            float delayed[block_frames * 2], diffuse[block_frames * 2];
            memcpy(delayed, data, bytes);
            memcpy(diffuse, data, bytes);
            SAFE_CALL("VEFX", "Echo", echo.process(delayed, bytes));
            SAFE_CALL("VEFX", "Reverb", reverb.process(diffuse, bytes));
            for (DWORD i = 0; i < samples; i++) {
                data[i] += room.reflection * delayed[i] + room.tail * diffuse[i];
            }
            return S_OK;
        }

        HRESULT mix(UINT32 frames, DWORD &flags) {
            // apply changes once per buffer, including flushing effects on bypass.
            const auto &room = *environment.load();
            SAFE_CALL("VEFX", "configure", configure(room, eq_enabled.load()));
            if (!room.id && std::none_of(eq.begin(), eq.end(), [](const auto &band) {
                return band.current != 0;
            })) {
                return S_OK;
            }

            // allow echo and reverb tails to decay through silent buffers.
            const auto &format = output.Format;
            if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
                memset(audio_buffer, 0, frames * format.nBlockAlign);
                flags &= ~AUDCLNT_BUFFERFLAGS_SILENT;
            }
            const bool floating = is_ieee_float(&format);

            // process float stereo in place and convert other formats one block at a time.
            const auto channels = std::min<WORD>(2, format.nChannels);
            const auto bytes = format.wBitsPerSample / 8;
            float scratch[block_frames * 2];
            for (UINT32 offset = 0; offset < frames;) {
                const auto count = std::min(block_frames, frames - offset);
                auto data = audio_buffer + offset * format.nBlockAlign;
                offset += count;
                if (floating && format.nChannels <= 2) {
                    SAFE_CALL("VEFX", "process", process(reinterpret_cast<float *>(data),
                            count * channels, room));
                    continue;
                }

                for (UINT32 i = 0; i < count; i++) {
                    for (WORD ch = 0; ch < channels; ch++) {
                        auto sample = data + i * format.nBlockAlign + ch * bytes;
                        scratch[i * channels + ch] = read_sample(sample, bytes, floating);
                    }
                }
                SAFE_CALL("VEFX", "process", process(scratch, count * channels, room));
                for (UINT32 i = 0; i < count; i++) {
                    for (WORD ch = 0; ch < channels; ch++) {
                        auto sample = data + i * format.nBlockAlign + ch * bytes;
                        write_sample(sample, bytes, floating, scratch[i * channels + ch]);
                    }
                }
            }
            return S_OK;
        }

        HRESULT WINAPI ReleaseBuffer(UINT32 frames, DWORD flags) override {
            if (!failed && audio_buffer && frames) {
                auto hr = mix(frames, flags);
                if (FAILED(hr)) {
                    failed = true;
                    log_warning("iidx", "effect processing failed, hr={:#x}",
                            static_cast<uint32_t>(hr));
                }
            }
            audio_buffer = nullptr;
            return pReal->ReleaseBuffer(frames, flags);
        }
    };

    // DirectSound mixes keysounds and music from separate secondary buffers. Intercept
    // the final stream instead of adding a separate effect chain to every keysound.
    struct AudioClient final : WrappedIAudioClient {
        explicit AudioClient(IAudioClient *client) : WrappedIAudioClient(client, nullptr) {
        }

        // the shared audio hook can retain the inner client after DirectSound is done.
        std::atomic<ULONG> refs = 1;

        ULONG WINAPI AddRef() override {
            return ++refs;
        }

        ULONG WINAPI Release() override {
            const auto remaining = --refs;
            if (!remaining) {
                pReal->Release();
                delete this;
            }
            return remaining;
        }

        // only wrap the original IAudioClient interface requested by DirectSound.
        HRESULT WINAPI QueryInterface(REFIID iid, void **out) override {
            if (iid == IID_IAudioClient || iid == IID_IUnknown) {
                return WrappedIAudioClient::QueryInterface(IID_IAudioClient, out);
            }
            return pReal->QueryInterface(iid, out);
        }

        HRESULT WINAPI IsFormatSupported(AUDCLNT_SHAREMODE share, const WAVEFORMATEX *format,
                WAVEFORMATEX **closest) override {
            return pReal->IsFormatSupported(share, format, closest);
        }

        HRESULT WINAPI Initialize(AUDCLNT_SHAREMODE share, DWORD flags, REFERENCE_TIME duration,
                REFERENCE_TIME period, const WAVEFORMATEX *format, LPCGUID session) override {
            auto hr = pReal->Initialize(share, flags, duration, period, format, session);
            if (SUCCEEDED(hr)) {
                copy_wave_format(&device_format, format);
            }
            return hr;
        }

        HRESULT WINAPI GetService(REFIID iid, void **out) override {
            auto hr = pReal->GetService(iid, out);
            if (SUCCEEDED(hr) && iid == IID_IAudioRenderClient) {
                auto render = new RenderClient(
                        static_cast<IAudioRenderClient *>(*out), device_format);
                const auto result = render->init();
                if (FAILED(result)) {
                    log_warning("iidx", "unable to set up Windows effects, hr={:#x}",
                            static_cast<uint32_t>(result));
                    delete render;
                } else {
                    *out = render;
                    log_info("iidx", "Windows effects ready on DirectSound output");
                }
            }
            return hr;
        }
    };

    struct Device;

    // Wine's DirectSound compares IMMDevice pointers to skip the default device, so the
    // same underlying device must always get the same wrapper.
    // both are never freed, since a device can still be released during static destruction.
    static auto &wrappers_lock = *new std::mutex();
    static auto &wrappers = *new std::unordered_map<IMMDevice *, Device *>();

    struct Device final : WrappedIMMDevice {
        using WrappedIMMDevice::WrappedIMMDevice;

        // return the live wrapper for this device, or create one. Takes over the caller's reference.
        static IMMDevice *wrap(IMMDevice *device) {
            if (!device) {
                return nullptr;
            }
            if (!sysutils::is_wine()) {
                return new Device(device);
            }

            std::unique_lock guard(wrappers_lock);
            auto &entry = wrappers[device];
            if (!entry) {
                entry = new Device(device);
                return entry;
            }

            // the wrapper already owns a reference to the device, so drop the caller's.
            const auto wrapper = entry;
            wrapper->AddRef();
            guard.unlock();
            device->Release();
            return wrapper;
        }

        // other wrappers can share the underlying endpoint and its reference count.
        std::atomic<ULONG> refs = 1;

        ULONG WINAPI AddRef() override {
            return ++refs;
        }

        ULONG WINAPI Release() override {
            // wrap() must not find a wrapper that has already dropped to zero.
            std::unique_lock guard(wrappers_lock, std::defer_lock);
            if (sysutils::is_wine()) {
                guard.lock();
            }

            const auto remaining = --refs;
            if (!remaining) {
                if (guard.owns_lock()) {
                    const auto entry = wrappers.find(pReal);
                    if (entry != wrappers.end() && entry->second == this) {
                        wrappers.erase(entry);
                    }
                    // the shared audio hook takes its own lock when releasing the device.
                    guard.unlock();
                }
                pReal->Release();
                delete this;
            }
            return remaining;
        }

        HRESULT WINAPI Activate(REFIID iid, DWORD context, PROPVARIANT *params,
                void **out) override {
            auto hr = pReal->Activate(iid, context, params, out);
            if (SUCCEEDED(hr) && iid == IID_IAudioClient) {
                *out = new AudioClient(static_cast<IAudioClient *>(*out));
            }
            return hr;
        }
    };

    // Wine's DirectSound picks its output from the endpoint list, not by ID.
    struct Collection final : WrappedIMMDeviceCollection {
        explicit Collection(IMMDeviceCollection *original)
            : WrappedIMMDeviceCollection(original, eRender), original(original) {
        }

        IMMDeviceCollection *const original;

        HRESULT WINAPI GetCount(UINT *count) override {
            return original->GetCount(count);
        }

        HRESULT WINAPI Item(UINT index, IMMDevice **device) override {
            auto hr = original->Item(index, device);
            if (SUCCEEDED(hr) && device && *device) {
                *device = Device::wrap(*device);
            }
            return hr;
        }
    };

    struct Enumerator final : WrappedIMMDeviceEnumerator {
        explicit Enumerator(IMMDeviceEnumerator *original)
            : WrappedIMMDeviceEnumerator(original), original(original) {
        }

        IMMDeviceEnumerator *const original;

        // Wine's enumerator is a static object whose reference count never reaches zero.
        std::atomic<ULONG> refs = 1;

        ULONG WINAPI AddRef() override {
            return ++refs;
        }

        ULONG WINAPI Release() override {
            const auto remaining = --refs;
            if (!remaining) {
                original->Release();
                delete this;
            }
            return remaining;
        }

        // leave endpoint enumeration to the shared audio hook, except under Wine.
        HRESULT WINAPI EnumAudioEndpoints(EDataFlow flow, DWORD mask,
                IMMDeviceCollection **devices) override {
            auto hr = original->EnumAudioEndpoints(flow, mask, devices);
            if (sysutils::is_wine() && SUCCEEDED(hr) && flow == eRender && devices && *devices) {
                *devices = new Collection(*devices);
            }
            return hr;
        }

        // Hypersonik opens the default console output instead of looking it up by ID.
        // keep the shared WASAPI wrapper underneath VEFX so redirects still work.
        // wrap every role under Wine, which compares the default device to the endpoint list.
        HRESULT WINAPI GetDefaultAudioEndpoint(EDataFlow flow, ERole role,
                IMMDevice **device) override {
            auto hr = original->GetDefaultAudioEndpoint(flow, role, device);
            if (SUCCEEDED(hr) && flow == eRender && (role == eConsole || sysutils::is_wine())
                    && device && *device) {
                *device = Device::wrap(*device);
            }
            return hr;
        }

        // DirectSound opens the actual mix endpoint by ID.
        HRESULT WINAPI GetDevice(LPCWSTR id, IMMDevice **device) override {
            auto hr = original->GetDevice(id, device);
            if (SUCCEEDED(hr) && device && *device) {
                *device = Device::wrap(*device);
            }
            return hr;
        }
    };

    static HRESULT WINAPI dsound_create_hook(REFCLSID clsid, IUnknown *outer, DWORD context,
            REFIID iid, void **object) {
        auto hr = dsound_create(clsid, outer, context, iid, object);
        if (SUCCEEDED(hr) && clsid == CLSID_MMDeviceEnumerator && iid == IID_IMMDeviceEnumerator) {
            *object = new Enumerator(static_cast<IMMDeviceEnumerator *>(*object));
        }
        return hr;
    }
}
#endif
