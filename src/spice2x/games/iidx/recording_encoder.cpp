#include "recording_encoder.h"

#if SPICE64

#include <cstdint>
#include <mutex>
#include <string>
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>

#include "avs/game.h"
#include "util/deferlog.h"
#include "util/detour.h"
#include "util/logging.h"
#include "util/utils.h"

namespace games::iidx {

    static decltype(MFTEnumEx) *MFTEnumEx_orig = nullptr;

    static std::string subtype_name(const MFT_REGISTER_TYPE_INFO *type) {
        if (!type) {
            return "any";
        }
        if (type->guidSubtype == MFAudioFormat_PCM) {
            return "PCM";
        }
        if (type->guidSubtype == MFAudioFormat_AAC) {
            return "AAC";
        }
        if (type->guidSubtype == MFVideoFormat_NV12) {
            return "NV12";
        }
        if (type->guidSubtype == MFVideoFormat_H264) {
            return "H.264";
        }
        return guid2s(type->guidSubtype);
    }

    static
    HRESULT
    WINAPI
    MFTEnumEx_hook(
        GUID category,
        UINT32 flags,
        const MFT_REGISTER_TYPE_INFO *input,
        const MFT_REGISTER_TYPE_INFO *output,
        IMFActivate ***activates,
        UINT32 *count) {

        // call the original
        const auto hr = MFTEnumEx_orig(category, flags, input, output, activates, count);

        // only check for audio or video encoders
        const bool is_audio = category == MFT_CATEGORY_AUDIO_ENCODER;
        if (!is_audio && category != MFT_CATEGORY_VIDEO_ENCODER) {
            return hr;
        }

        const bool count_valid = SUCCEEDED(hr) && count;
        log_info(
            "iidx",
            "MFTEnumEx: {} encoder {} -> {}, count={}, hr=0x{:08X}",
            is_audio ? "audio" : "video",
            subtype_name(input),
            subtype_name(output),
            count_valid ? std::to_string(*count) : "unknown",
            static_cast<uint32_t>(hr));

        // warn user on failure since the game will likely crash when a song starts
        if (is_audio &&
            output &&
            output->guidSubtype == MFAudioFormat_AAC &&
            (!count_valid || !*count)) {
            const auto reason = count_valid
                ? "no compatible AAC encoder found"
                : "could not enumerate AAC encoders";
            log_warning(
                "iidx",
                "{}; Play Record may crash the game when a song starts; "
                "try IIDX Recording Force Disable (-iidxnorec) option", reason);

            static std::once_flag reported;
            std::call_once(reported, [reason]() {
                deferredlogs::defer_error_messages({
                    fmt::format("IIDX Play Record: {}", reason),
                    "    this may cause the game to crash when a song starts",
                    "    try IIDX Recording Force Disable (-iidxnorec)"
                });
            });
        }

        return hr;
    }

    void init_recording_encoder_logging() {
        MFTEnumEx_orig = detour::iat_try("MFTEnumEx", MFTEnumEx_hook, avs::game::DLL_INSTANCE);
        if (!MFTEnumEx_orig) {
            log_misc("iidx", "MFTEnumEx import not found; skipping encoder logging");
        }
    }
}

#endif
