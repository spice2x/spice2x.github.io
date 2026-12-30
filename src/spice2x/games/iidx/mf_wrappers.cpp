#include "mf_wrappers.h"
#include "util/libutils.h"
#include "util/logging.h"
#include <mferror.h>
#include <wrl/client.h>

namespace games::iidx {

    static bool INITIALIZED = false;

    static HMODULE mf_dll = nullptr;
    static HMODULE mfreadwrite_dll = nullptr;
    static HMODULE mfplat_dll = nullptr;

    typedef HRESULT (__stdcall * MFCreateAttributes_t)(
        _Out_ IMFAttributes** ppMFAttributes,
        _In_ UINT32 cInitialSize
        );

    typedef HRESULT (__stdcall * MFCreateMediaType_t)(
        _Out_ IMFMediaType** ppMFType
        );

    typedef HRESULT (__stdcall * MFEnumDeviceSources_t)(
        _In_ IMFAttributes* pAttributes,
        _Outptr_result_buffer_(*pcSourceActivate) IMFActivate*** pppSourceActivate,
        _Out_ UINT32* pcSourceActivate
        );

    typedef HRESULT (__stdcall * MFCreateSourceReaderFromMediaSource_t)(
        _In_ IMFMediaSource *pMediaSource,
        _In_opt_ IMFAttributes *pAttributes,
        _Out_ IMFSourceReader **ppSourceReader
        );

    typedef HRESULT (__stdcall * MFGetService_t)(
        IUnknown* punkObject,
        REFGUID guidService,
        REFIID riid,
        _Outptr_ LPVOID* ppvObject
        );

    static MFCreateAttributes_t MFCreateAttributes = nullptr;
    static MFCreateMediaType_t MFCreateMediaType = nullptr;
    static MFEnumDeviceSources_t MFEnumDeviceSources = nullptr;
    static MFCreateSourceReaderFromMediaSource_t MFCreateSourceReaderFromMediaSource = nullptr;
    static MFGetService_t MFGetService = nullptr;

    void init_mf_library() {

        // why was all of this needed?
        //
        // when iidx camhook was initially implemented, we linked to mf.lib, mfreadwrite.lib, and mfplat.lib
        // this made Unity-based really unhappy, causing them to skip over the logic that loads mf library
        // causing videos to not play ("Initializing Microsoft Media Foundation failed." in the cmd prompt)
        //
        // as a result, the static linking to mf libs were removed, and we are now doing the mess that is this file

        if (INITIALIZED) {
            return;
        }
        INITIALIZED = true;

        log_misc("mf_wrappers", "creating delay-loaded wrappers for MF routines - BEGIN");

        mf_dll = libutils::load_library("mf.dll", true);
        mfreadwrite_dll = libutils::load_library("mfreadwrite.dll", true);
        mfplat_dll = libutils::load_library("mfplat.dll", true);

        MFCreateAttributes = (MFCreateAttributes_t)
            libutils::get_proc(mfplat_dll, "MFCreateAttributes");
        if (!MFCreateAttributes) {
            log_fatal("mf_wrappers", "MFCreateAttributes failed to hook");
        }

        MFCreateMediaType = (MFCreateMediaType_t)
            libutils::get_proc(mfplat_dll, "MFCreateMediaType");
        if (!MFCreateMediaType) {
            log_fatal("mf_wrappers", "MFCreateMediaType failed to hook");
        }

        MFEnumDeviceSources = (MFEnumDeviceSources_t)
            libutils::get_proc(mf_dll, "MFEnumDeviceSources");
        if (!MFEnumDeviceSources) {
            log_fatal("mf_wrappers", "MFEnumDeviceSources failed to hook");
        }

        MFCreateSourceReaderFromMediaSource = (MFCreateSourceReaderFromMediaSource_t)
            libutils::get_proc(mfreadwrite_dll, "MFCreateSourceReaderFromMediaSource");
        if (!MFCreateSourceReaderFromMediaSource) {
            log_fatal("mf_wrappers", "MFCreateSourceReaderFromMediaSource failed to hook");
        }

        MFGetService = (MFGetService_t)libutils::get_proc(mf_dll, "MFGetService");
        if (!MFGetService) {
            log_fatal("mf_wrappers", "MFGetService failed to hook");
        }

        log_misc("mf_wrappers", "creating delay-loaded wrappers for MF routines - DONE");
    }

    // probe a separate source so the game's IMFActivate stays untouched
    HRESULT get_native_mjpeg_rates(LPCWSTR symbolic_link, UINT32 width, UINT32 height,
                                   std::vector<double> &rates) {
        using Microsoft::WRL::ComPtr;
        static const auto create_source = reinterpret_cast<decltype(&MFCreateDeviceSource)>(
                libutils::get_proc(mf_dll, "MFCreateDeviceSource"));
        if (!create_source) {
            return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
        }

        ComPtr<IMFAttributes> attributes;
        HRESULT hr = MFCreateAttributes(&attributes, 2);
        if (SUCCEEDED(hr)) {
            hr = attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                    MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
        }
        if (SUCCEEDED(hr)) {
            hr = attributes->SetString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK,
                    symbolic_link);
        }
        if (FAILED(hr)) {
            return hr;
        }

        ComPtr<IMFMediaSource> source;
        hr = create_source(attributes.Get(), &source);
        if (FAILED(hr)) {
            return hr;
        }

        // the reader shuts down its source on release
        ComPtr<IMFSourceReader> reader;
        hr = MFCreateSourceReaderFromMediaSource(source.Get(), nullptr, &reader);
        if (FAILED(hr)) {
            source->Shutdown();
            return hr;
        }

        // inspect the game's first video stream without starting capture or converting frames
        for (DWORD index = 0; ; ++index) {
            ComPtr<IMFMediaType> type;
            hr = reader->GetNativeMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, index, &type);
            if (FAILED(hr)) {
                return hr == MF_E_NO_MORE_TYPES ? S_OK : hr;
            }

            GUID subtype;
            UINT32 w, h, numerator, denominator;
            if (SUCCEEDED(type->GetGUID(MF_MT_SUBTYPE, &subtype)) &&
                    subtype == MFVideoFormat_MJPG &&
                    SUCCEEDED(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &w, &h)) &&
                    w == width && h == height &&
                    SUCCEEDED(MFGetAttributeRatio(type.Get(), MF_MT_FRAME_RATE,
                            &numerator, &denominator)) && denominator != 0) {
                rates.push_back(static_cast<double>(numerator) / denominator);
            }
        }
    }

    HRESULT WrappedMFCreateAttributes (
        _Out_ IMFAttributes** ppMFAttributes,
        _In_ UINT32 cInitialSize) {
        return MFCreateAttributes(ppMFAttributes, cInitialSize);
    }

    HRESULT WrappedMFCreateMediaType (
        _Out_ IMFMediaType** ppMFType) {
        return MFCreateMediaType(ppMFType);
    }

    HRESULT WrappedMFEnumDeviceSources (
        _In_ IMFAttributes* pAttributes,
        _Outptr_result_buffer_(*pcSourceActivate) IMFActivate*** pppSourceActivate,
        _Out_ UINT32* pcSourceActivate) {
        return MFEnumDeviceSources(pAttributes, pppSourceActivate, pcSourceActivate);
    }

    HRESULT WrappedMFCreateSourceReaderFromMediaSource (
        _In_ IMFMediaSource *pMediaSource,
        _In_opt_ IMFAttributes *pAttributes,
        _Out_ IMFSourceReader **ppSourceReader) {
        return MFCreateSourceReaderFromMediaSource(pMediaSource, pAttributes, ppSourceReader);
    }

    HRESULT WrappedMFGetService (
        IUnknown* punkObject,
        REFGUID guidService,
        REFIID riid,
        _Outptr_ LPVOID* ppvObject) {
        return MFGetService(punkObject, guidService, riid, ppvObject);
    }
}