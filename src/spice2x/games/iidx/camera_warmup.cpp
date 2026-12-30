#include "emulated_camera.h"
#include "mf_wrappers.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mferror.h>
#include <mutex>
#include <wrl/client.h>

#include "avs/game.h"
#include "util/detour.h"
#include "util/logging.h"

// iidx starts a one-second timeout when ReadSample returns. some webcams send a
// stream tick immediately, then take longer than a second to produce a frame.
// hold the first read open while the callback consumes startup ticks. once the
// first frame arrives, forward it and all subsequent reads directly to the game.
namespace games::iidx {
    using Microsoft::WRL::ComPtr;
    using namespace std::chrono_literals;

    static decltype(&MFCreateSourceReaderFromMediaSource) create_reader_orig = nullptr;

    // shared COM lifetime and interface handling
    template<typename Interface>
    class CameraProxy : public Interface {
    public:
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **object) override {
            if (!object) {
                return E_POINTER;
            }
            if (iid != IID_IUnknown && iid != __uuidof(Interface)) {
                *object = nullptr;
                return E_NOINTERFACE;
            }
            *object = static_cast<Interface *>(this);
            AddRef();
            return S_OK;
        }

        ULONG STDMETHODCALLTYPE AddRef() override {
            return ++refs;
        }

        ULONG STDMETHODCALLTYPE Release() override {
            const auto remaining = --refs;
            if (!remaining) {
                delete this;
            }
            return remaining;
        }

    protected:
        virtual ~CameraProxy() = default;

    private:
        std::atomic<ULONG> refs {1};
    };

    // first-frame synchronization
    class WarmupCallback final : public CameraProxy<IMFSourceReaderCallback> {
        enum class State { Forwarding, Waiting, Retry, Closed };

    public:
        WarmupCallback(IMFSourceReaderCallback *callback, DWORD video_stream)
            : callback(callback), video_stream(video_stream) {}

        void shutdown() {
            std::lock_guard lock(mutex);
            complete(State::Closed, MF_E_SHUTDOWN);
        }

        bool closed() const {
            return state == State::Closed;
        }

        HRESULT read_first(IMFSourceReader *reader, DWORD stream) {
            using namespace std::chrono;
            const auto start = steady_clock::now();
            const auto deadline = start + 3s;
            std::unique_lock lock(mutex);
            if (closed()) {
                return MF_E_SHUTDOWN;
            }

            // all retries share one deadline. never hold the mutex across MF calls.
            do {
                state = State::Waiting;
                lock.unlock();
                const auto hr = reader->ReadSample(stream, 0, nullptr, nullptr, nullptr, nullptr);
                lock.lock();
                if (FAILED(hr)) {
                    state = State::Closed;
                    return hr;
                }

                ready.wait_until(lock, deadline, [&] { return state != State::Waiting; });
            } while (state == State::Retry && steady_clock::now() < deadline);

            if (warming_up()) {
                // ignore late completions, even if the device fails to flush
                const bool pending = state == State::Waiting;
                state = State::Closed;
                lock.unlock();
                if (pending) {
                    const auto hr = reader->Flush(stream);
                    if (FAILED(hr)) {
                        log_warning("iidx::cam", "warmup flush failed: {:#x}",
                                static_cast<ULONG>(hr));
                    }
                }
                return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            }

            if (SUCCEEDED(result)) {
                const auto elapsed = duration_cast<milliseconds>(steady_clock::now() - start);
                log_info("iidx::cam", "camera warmup finished in {} ms", elapsed.count());
            }
            return result;
        }

        HRESULT STDMETHODCALLTYPE OnReadSample(HRESULT hr, DWORD stream, DWORD flags,
                LONGLONG time, IMFSample *sample) override {
            if (state != State::Forwarding && !handle_startup(hr, stream, flags, sample)) {
                return S_OK;
            }
            return callback->OnReadSample(hr, stream, flags, time, sample);
        }

        HRESULT STDMETHODCALLTYPE OnFlush(DWORD stream) override {
            {
                std::lock_guard lock(mutex);
                if (closed()) {
                    return S_OK;
                }
                // resume normal reads after a caller-requested flush
                if (warming_up() && (stream == video_stream ||
                        stream == MF_SOURCE_READER_FIRST_VIDEO_STREAM ||
                        stream == MF_SOURCE_READER_ALL_STREAMS)) {
                    complete(State::Forwarding, HRESULT_FROM_WIN32(ERROR_CANCELLED));
                }
            }
            return callback->OnFlush(stream);
        }

        HRESULT STDMETHODCALLTYPE OnEvent(DWORD stream, IMFMediaEvent *event) override {
            if (closed()) {
                return S_OK;
            }
            HRESULT status;
            if (event && SUCCEEDED(event->GetStatus(&status)) && FAILED(status)) {
                std::lock_guard lock(mutex);
                if (warming_up() && (stream == video_stream ||
                        stream == MF_SOURCE_READER_MEDIASOURCE)) {
                    complete(State::Closed, status);
                    return S_OK;
                }
            }
            return callback->OnEvent(stream, event);
        }

    private:
        bool warming_up() const {
            return state == State::Waiting || state == State::Retry;
        }

        // called under the mutex. wake the reader before entering the game's capture lock.
        void complete(State next, HRESULT hr) {
            result = hr;
            state = next;
            ready.notify_one();
        }

        bool handle_startup(HRESULT hr, DWORD stream, DWORD &flags, IMFSample *sample) {
            std::lock_guard lock(mutex);
            if (state != State::Waiting || (SUCCEEDED(hr) && stream != video_stream)) {
                return !closed();
            }

            constexpr DWORD errors = MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM;
            if (FAILED(hr) || (flags & errors)) {
                complete(State::Closed, FAILED(hr) ? hr : E_FAIL);
                return false;
            }

            // empty callbacks can carry format changes alongside a stream tick
            if (!sample) {
                pending_flags |= flags & ~MF_SOURCE_READERF_STREAMTICK;
                complete(State::Retry, S_OK);
                return false;
            }

            flags |= pending_flags;
            complete(State::Forwarding, S_OK);
            return true;
        }

        // normal frame delivery only needs an atomic state check
        std::atomic<State> state {State::Forwarding};
        HRESULT result = S_OK;
        DWORD pending_flags = 0;
        std::mutex mutex;
        std::condition_variable ready;
        ComPtr<IMFSourceReaderCallback> callback;
        const DWORD video_stream;
    };

    // reader proxy
    class WarmupReader final : public CameraProxy<IMFSourceReaderEx> {
    public:
        WarmupReader(IMFSourceReader *reader, WarmupCallback *callback)
            : reader(reader), callback(callback) {
            reader->QueryInterface(IID_PPV_ARGS(&extended));
        }

        ~WarmupReader() override {
            callback->shutdown();
        }

        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **object) override {
            if (!object) {
                return E_POINTER;
            }
            if (iid == IID_IMFSourceReader) {
                *object = static_cast<IMFSourceReader *>(this);
                AddRef();
                return S_OK;
            }
            if (iid == IID_IMFSourceReaderEx && !extended) {
                *object = nullptr;
                return E_NOINTERFACE;
            }
            return CameraProxy::QueryInterface(iid, object);
        }

        HRESULT STDMETHODCALLTYPE ReadSample(DWORD stream, DWORD flags, DWORD *actual,
                DWORD *status, LONGLONG *time, IMFSample **sample) override {
            if (callback->closed()) {
                return MF_E_SHUTDOWN;
            }
            const bool first_read = !started && !started.exchange(true);
            const bool async_video = stream == MF_SOURCE_READER_FIRST_VIDEO_STREAM &&
                    !flags && !actual && !status && !time && !sample;
            if (!first_read || !async_video || !is_mjpeg(stream)) {
                return reader->ReadSample(stream, flags, actual, status, time, sample);
            }

            // keep both objects alive if the game releases the proxy during startup
            auto source_reader = reader;
            auto sink = callback;
            const auto hr = sink->read_first(source_reader.Get(), stream);
            if (FAILED(hr)) {
                log_warning("iidx::cam", "camera warmup failed: {:#x}", static_cast<ULONG>(hr));
            }
            return hr;
        }

        HRESULT STDMETHODCALLTYPE Flush(DWORD stream) override {
            return callback->closed() ? MF_E_SHUTDOWN : reader->Flush(stream);
        }

        // IMFSourceReader passthrough
        HRESULT STDMETHODCALLTYPE GetStreamSelection(DWORD stream, BOOL *selected) override {
            return reader->GetStreamSelection(stream, selected);
        }
        HRESULT STDMETHODCALLTYPE SetStreamSelection(DWORD stream, BOOL selected) override {
            return reader->SetStreamSelection(stream, selected);
        }
        HRESULT STDMETHODCALLTYPE GetNativeMediaType(DWORD stream, DWORD index,
                IMFMediaType **type) override {
            return reader->GetNativeMediaType(stream, index, type);
        }
        HRESULT STDMETHODCALLTYPE GetCurrentMediaType(DWORD stream, IMFMediaType **type) override {
            return reader->GetCurrentMediaType(stream, type);
        }
        HRESULT STDMETHODCALLTYPE SetCurrentMediaType(DWORD stream, DWORD *reserved,
                IMFMediaType *type) override {
            return reader->SetCurrentMediaType(stream, reserved, type);
        }
        HRESULT STDMETHODCALLTYPE SetCurrentPosition(REFGUID format, REFPROPVARIANT pos) override {
            return reader->SetCurrentPosition(format, pos);
        }
        HRESULT STDMETHODCALLTYPE GetServiceForStream(DWORD stream, REFGUID service,
                REFIID iid, void **object) override {
            return reader->GetServiceForStream(stream, service, iid, object);
        }
        HRESULT STDMETHODCALLTYPE GetPresentationAttribute(DWORD stream, REFGUID key,
                PROPVARIANT *value) override {
            return reader->GetPresentationAttribute(stream, key, value);
        }

        // IMFSourceReaderEx passthrough
        HRESULT STDMETHODCALLTYPE SetNativeMediaType(DWORD stream, IMFMediaType *type,
                DWORD *flags) override {
            return extended->SetNativeMediaType(stream, type, flags);
        }
        HRESULT STDMETHODCALLTYPE AddTransformForStream(DWORD stream,
                IUnknown *transform) override {
            return extended->AddTransformForStream(stream, transform);
        }
        HRESULT STDMETHODCALLTYPE RemoveAllTransformsForStream(DWORD stream) override {
            return extended->RemoveAllTransformsForStream(stream);
        }
        HRESULT STDMETHODCALLTYPE GetTransformForStream(DWORD stream, DWORD index,
                GUID *category, IMFTransform **transform) override {
            return extended->GetTransformForStream(stream, index, category, transform);
        }

    private:
        bool is_mjpeg(DWORD stream) const {
            ComPtr<IMFMediaType> type;
            GUID subtype;
            return SUCCEEDED(reader->GetCurrentMediaType(stream, &type)) &&
                    SUCCEEDED(type->GetGUID(MF_MT_SUBTYPE, &subtype)) &&
                    subtype == MFVideoFormat_MJPG;
        }

        ComPtr<IMFSourceReader> reader;
        ComPtr<IMFSourceReaderEx> extended;
        ComPtr<WarmupCallback> callback;
        std::atomic_bool started {false};
    };

    // camera identification and hook installation
    static bool find_live_video_stream(IMFMediaSource *source, DWORD &index) {
        DWORD characteristics = 0;
        ComPtr<IMFPresentationDescriptor> presentation;
        DWORD count = 0;
        if (FAILED(source->GetCharacteristics(&characteristics)) ||
                !(characteristics & MFMEDIASOURCE_IS_LIVE) ||
                FAILED(source->CreatePresentationDescriptor(&presentation)) ||
                FAILED(presentation->GetStreamDescriptorCount(&count))) {
            return false;
        }
        for (DWORD i = 0; i < count; ++i) {
            BOOL selected;
            ComPtr<IMFStreamDescriptor> stream;
            ComPtr<IMFMediaTypeHandler> handler;
            GUID major;
            if (SUCCEEDED(presentation->GetStreamDescriptorByIndex(i, &selected, &stream)) &&
                    SUCCEEDED(stream->GetMediaTypeHandler(&handler)) &&
                    SUCCEEDED(handler->GetMajorType(&major)) && major == MFMediaType_Video) {
                index = i;
                return true;
            }
        }
        return false;
    }

    static HRESULT WINAPI create_reader_hook(IMFMediaSource *source, IMFAttributes *attributes,
            IMFSourceReader **out) {
        // leave file playback and synchronous readers alone
        ComPtr<IMFSourceReaderCallback> original;
        DWORD video_stream;
        if (!source || !attributes || !out ||
                !MFGetAttributeUINT32(attributes, MF_READWRITE_DISABLE_CONVERTERS, 0) ||
                FAILED(attributes->GetUnknown(MF_SOURCE_READER_ASYNC_CALLBACK,
                        IID_PPV_ARGS(&original))) ||
                !find_live_video_stream(source, video_stream)) {
            return create_reader_orig(source, attributes, out);
        }

        // preserve the caller's attributes in case it reuses them for another camera
        ComPtr<WarmupCallback> callback;
        callback.Attach(new WarmupCallback(original.Get(), video_stream));
        ComPtr<IMFAttributes> copy;
        HRESULT hr = WrappedMFCreateAttributes(&copy, 2);
        if (SUCCEEDED(hr)) {
            hr = attributes->CopyAllItems(copy.Get());
        }
        if (SUCCEEDED(hr)) {
            hr = copy->SetUnknown(MF_SOURCE_READER_ASYNC_CALLBACK, callback.Get());
        }
        if (FAILED(hr)) {
            log_warning("iidx::cam", "cannot set warmup callback: {:#x}", static_cast<ULONG>(hr));
            return create_reader_orig(source, attributes, out);
        }

        ComPtr<IMFSourceReader> reader;
        hr = create_reader_orig(source, copy.Get(), &reader);
        if (FAILED(hr)) {
            *out = nullptr;
            log_warning("iidx::cam", "camera reader creation failed: {:#x}",
                    static_cast<ULONG>(hr));
            return hr;
        }
        *out = new WarmupReader(reader.Get(), callback.Get());
        return hr;
    }

    void init_camera_warmup() {
        create_reader_orig = detour::iat_try("MFCreateSourceReaderFromMediaSource",
                create_reader_hook, avs::game::DLL_INSTANCE);
        if (!create_reader_orig) {
            log_warning("iidx::cam", "camera warmup unavailable: missing source reader import");
        }
    }
}
