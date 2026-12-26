#ifndef SPICE64

#include <cstddef>
#include <cstdint>
#include <windows.h>
#include <objbase.h>

#include "realtek_vefx.h"
#include "realtek_vefx_audio.h"
#include "avs/game.h"
#include "util/detour.h"
#include "util/logging.h"

namespace games::iidx::realtek_vefx {
    static constexpr GUID PROP_SET = {
        0xc6606ca5, 0x2108, 0x4caf, {0x8e, 0x52, 0x19, 0x53, 0xf2, 0xdb, 0xf7, 0x16}
    };
    static constexpr GUID PROP_INTERFACE = {
        0xcf743829, 0x4c33, 0x457d, {0x82, 0xcb, 0xa0, 0x0d, 0xe3, 0x30, 0x8c, 0xd5}
    };

    static decltype(&CoCreateInstance) game_create = nullptr;

    // subset of the 32-bit Realtek property interface used by IIDX.
    struct PropSet;
    struct PropMethods {
        HRESULT (WINAPI *QueryInterface)(PropSet *, REFIID, void **);
        ULONG (WINAPI *AddRef)(PropSet *);
        ULONG (WINAPI *Release)(PropSet *);
        void *unused1[5];
        HRESULT (WINAPI *Init)(PropSet *, BOOL *);
        void *unused2[109];
        HRESULT (WINAPI *SetEAXIndex)(PropSet *, int32_t);
        void *unused3[25];
        HRESULT (WINAPI *SetEQLevel)(PropSet *, int32_t, int32_t);
        void *unused4[4];
        HRESULT (WINAPI *SetEQEnable)(PropSet *, BOOL);
        void *unused5[3];
        HRESULT (WINAPI *SetKaraokePitch)(PropSet *, int32_t);
    };
    static_assert(offsetof(PropMethods, Init) == 0x20);
    static_assert(offsetof(PropMethods, SetEAXIndex) == 0x1d8);
    static_assert(offsetof(PropMethods, SetEQLevel) == 0x240);
    static_assert(offsetof(PropMethods, SetEQEnable) == 0x254);
    static_assert(offsetof(PropMethods, SetKaraokePitch) == 0x264);

    struct PropSet {
        const PropMethods *methods;

        static HRESULT WINAPI QueryInterface(PropSet *self, REFIID iid, void **out) {
            if (!out) {
                return E_POINTER;
            }
            if (iid != IID_IUnknown && iid != PROP_INTERFACE) {
                *out = nullptr;
                return E_NOINTERFACE;
            }
            *out = self;
            AddRef(self);
            return S_OK;
        }

        // the emulated property set has process lifetime, like the game's effects state.
        static ULONG WINAPI AddRef(PropSet *) {
            return 2;
        }
        static ULONG WINAPI Release(PropSet *) {
            return 1;
        }

        static HRESULT WINAPI Init(PropSet *, BOOL *result) {
            if (!result) {
                return E_POINTER;
            }
            *result = TRUE;
            return S_OK;
        }

        static HRESULT WINAPI SetEAXIndex(PropSet *, int32_t value) {
            return set_environment(value) ? S_OK : E_INVALIDARG;
        }

        static HRESULT WINAPI SetEQLevel(PropSet *, int32_t band, int32_t db) {
            if (band < 0 || static_cast<size_t>(band) >= gains.size() || db < -12 || db > 12) {
                return E_INVALIDARG;
            }
            gains[band] = db;
            return S_OK;
        }

        static HRESULT WINAPI SetEQEnable(PropSet *, BOOL value) {
            eq_enabled = value != FALSE;
            return S_OK;
        }

        static HRESULT WINAPI SetKaraokePitch(PropSet *, int32_t value) {
            return value == 0 ? S_OK : E_NOTIMPL;
        }
    };

    static HRESULT WINAPI game_create_hook(REFCLSID clsid, IUnknown *outer, DWORD context,
            REFIID iid, void **object) {
        if (clsid != PROP_SET || iid != PROP_INTERFACE || outer || !object) {
            return game_create(clsid, outer, context, iid, object);
        }

        static const PropMethods methods {
            PropSet::QueryInterface, PropSet::AddRef, PropSet::Release,
            {}, PropSet::Init,
            {}, PropSet::SetEAXIndex,
            {}, PropSet::SetEQLevel,
            {}, PropSet::SetEQEnable,
            {}, PropSet::SetKaraokePitch
        };
        static PropSet software {&methods};
        *object = &software;
        return S_OK;
    }

    static bool realtek_missing() {
        const auto com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (FAILED(com) && com != RPC_E_CHANGED_MODE) {
            log_warning(
                "iidx",
                "cannot initialize COM for Realtek check, hr={:#x}",
                static_cast<uint32_t>(com));
            return false;
        }

        // only substitute a missing driver or an explicit "no hardware" response.
        void *object = nullptr;
        auto hr = CoCreateInstance(PROP_SET, nullptr, CLSCTX_INPROC_SERVER, PROP_INTERFACE, &object);
        bool missing = (hr == REGDB_E_CLASSNOTREG) ||
            (hr == CLASS_E_CLASSNOTAVAILABLE) ||
            (hr == HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND));

        if (SUCCEEDED(hr)) {
            auto prop = static_cast<PropSet *>(object);
            BOOL available = FALSE;
            hr = prop->methods->Init(prop, &available);
            missing = SUCCEEDED(hr) && !available;
            prop->methods->Release(prop);
        }

        // clean up
        if (SUCCEEDED(com)) {
            CoUninitialize();
        }
        if (FAILED(hr) && !missing) {
            log_warning("iidx", "Realtek check failed, keeping native audio, hr={:#x}",
                    static_cast<uint32_t>(hr));
        }

        return missing;
    }

    void init(const std::string &setting) {
        if (setting == "native") {
            return;
        }
        if (setting != "auto" && setting != "software") {
            log_warning("iidx", "unknown Realtek VEFX mode '{}', using native", setting);
            return;
        }

        // the legacy engine imports DirectSoundCreate8 by ordinal and uses COM for VEFX.
        const auto game = avs::game::DLL_INSTANCE;
        if (game_create ||
            !game ||
            !detour::iat_find_ordinal("DSOUND.dll", 11, game) ||
            !detour::iat_find("CoCreateInstance", game)) {
            return;
        }
        if (setting == "auto" && !realtek_missing()) {
            return;
        }

        // DirectSound can start playback before the game requests Realtek effects.
        if (!init_audio()) {
            return;
        }

        game_create = detour::iat_try("CoCreateInstance", game_create_hook, game);
        if (!game_create) {
            log_warning("iidx", "cannot intercept the game's Realtek VEFX request");
            return;
        }
        log_info("iidx", "enabled software emulation of Realtek VEFX");
    }
}
#endif
