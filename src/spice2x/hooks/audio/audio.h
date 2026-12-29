#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include <windows.h>
#include <mmreg.h>
#ifndef _MSC_VER
#include <ks.h>
#include <ksmedia.h>
#endif

namespace hooks::audio {
    // surround-to-stereo downmix algorithm
    enum class DownmixAlgorithm {
        FrontOnly, // keep only the front channels
        RearOnly,  // keep only the rear/back channels
        SideOnly,  // keep only the side channels
        AC4,       // AC-4 stereo downmix coefficients (ETSI TS 103 190-1)
        Normalize, // all channels equally loud, LFE dropped
    };

    extern bool ENABLED;
    extern bool VOLUME_HOOK_ENABLED;
    extern std::optional<DownmixAlgorithm> DOWNMIX_ALGORITHM;
    extern float VOLUME_BOOST;

    // target sample rate the hooked output is resampled to, if set
    extern std::optional<uint32_t> RESAMPLE_RATE;

    // WASAPI exclusive and native ASIO buffer overrides default to milliseconds
    extern bool BUFFER_SIZE_IN_FRAMES;
    extern std::optional<uint32_t> EXCLUSIVE_BUFFER_SIZE;

    // when true, WASAPI compatibility mode is active: exclusive-mode streams are redirected to
    // shared mode. the Windows audio engine performs any required sample-rate / channel / bit-depth
    // conversion, so the game's format is passed through unchanged and other applications can play
    // audio simultaneously.
    extern bool WASAPI_COMPATIBILITY_MODE;

    struct SharedStreamOptions {
        bool convert_format = false;
        bool pace_writes = false;
    };

    // set before audio initialization; only applies to native WASAPI shared PCM/float streams
    using SharedStreamPolicy = SharedStreamOptions (*)(const WAVEFORMATEX &format);
    extern SharedStreamPolicy SHARED_STREAM_POLICY;

    extern bool USE_ASIO_BACKEND;
    extern WAVEFORMATEXTENSIBLE FORMAT;

    // when true, a synthetic "Realtek" render endpoint is injected into device enumeration that
    // discards all audio. used by gitadora arena, whose device search crashes when no render
    // endpoint reports a "Realtek" friendly name.
    extern bool INJECT_FAKE_REALTEK_AUDIO;
    extern std::optional<size_t> ASIO_DRIVER_ID;
    extern std::string ASIO_DRIVER_NAME;
    extern bool ASIO_FORCE_UNLOAD_ON_STOP;
    extern bool LOW_LATENCY_SHARED_WASAPI;

    void init();
    // requires init() to have captured CoCreateInstance during the initial import scan
    bool hook_module(HMODULE module);
    void stop();
    void log_iidx_buffer_size(uint32_t frames);
}
