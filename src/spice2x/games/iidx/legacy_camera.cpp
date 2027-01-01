#include "camera.h"

#if SPICE64 && !SPICE_XP

#include <algorithm>
#include <string_view>
#include "util/detour.h"
#include "util/logging.h"

namespace games::iidx {
    using Camera::AfpTexture;

    struct LegacyManager {
        uint8_t reserved[40];
        AfpTexture *display[2];
    };

    struct CameraOffsets {
        std::string_view pe;
        int version;
        SIZE targets[2];
        size_t active_flags;
        uintptr_t create_texture;
        uintptr_t init;
        uintptr_t shutdown;
        uintptr_t probe;
        uintptr_t active;
        uintptr_t open = 0;
        uintptr_t open_with_decoder = 0;
        uintptr_t update;
        uintptr_t calibrate;
    };

    static constexpr CameraOffsets builds[] = {
        { 
            // iidx25 2018091900
            .pe = "5b985f71_183324",
            .version = 25,
            .targets = {{640, 480}, {640, 480}},
            .active_flags = 152,
            .create_texture = 0x1144D0,
            .init = 0x627E0,
            .shutdown = 0x624F0,
            .probe = 0x622D0,
            .active = 0x62820,
            .open = 0x62C00,
            .update = 0x62E50,
            .calibrate = 0x62180,
        },
        { 
            // iidx26 2019042300
            .pe = "5d651fc5_415844",
            .version = 26,
            .targets = {{1280, 720}, {640, 480}},
            .active_flags = 216,
            .create_texture = 0x377950,
            .init = 0x105440,
            .shutdown = 0x104F70,
            .probe = 0x104B70,
            .active = 0x105490,
            .open_with_decoder = 0x1059A0,
            .update = 0x105C20,
            .calibrate = 0x104A20,
        },
    };

    static const CameraOffsets *offsets;
    static bool (*init_orig)(LegacyManager *);
    static void (*shutdown_orig)(LegacyManager *);
    static AfpTexture *(*create_texture)(int, int, int, int, bool, int);
    static AfpTexture *textures[2] {};
    static std::array<IIDXLocalCamera *, 2> cameras {};

    static bool init_hook(LegacyManager *manager) {
        // keep the game's Media Foundation setup and missing-camera texture
        if (!init_orig(manager)) {
            return false;
        }

        // the game normally registers these textures only after opening a USB camera
        IDirect3DDevice9 *device = nullptr;
        IDirect3DTexture9 **targets[2] {};
        for (size_t i = 0; i < std::size(textures); ++i) {
            const auto &size = offsets->targets[i];
            auto &afp = textures[i];
            afp = create_texture(size.cx, size.cy,
                    D3DUSAGE_RENDERTARGET, D3DFMT_X8R8G8B8, true, D3DPOOL_DEFAULT);
            if (!afp || !afp->texture || afp->handle == UINT32_MAX ||
                    (!device && FAILED(afp->texture->GetDevice(&device)))) {
                log_warning("iidx:camhook", "cannot bind camera {} render target", i);
                continue;
            }
            targets[i] = &afp->texture;
        }
        if (device) {
            cameras = init_legacy_cameras(device, targets[0], targets[1]);
            device->Release();
        }
        return true;
    }

    // the one-shot USB check can run before the first asynchronous frame arrives
    static bool probe_hook(LegacyManager *, unsigned index) {
        auto *camera = index < cameras.size() ? cameras[index] : nullptr;
        const bool started = camera && camera->CaptureStarted();
        log_info("iidx:camhook", "boot probe {}: started={}, recent frame={}",
                index, started, started && camera->HasRecentFrame());
        return started;
    }

    static uint8_t *active_flags(LegacyManager *manager) {
        return reinterpret_cast<uint8_t *>(manager) + offsets->active_flags;
    }

    // preserve the game's open/closed state, but show its fallback during a stall
    static bool active_hook(LegacyManager *manager, unsigned index) {
        return index < cameras.size() && active_flags(manager)[index] &&
                cameras[index] && cameras[index]->HasRecentFrame();
    }

    // scene changes reset the display slots, but our capture threads stay alive
    static void open_hook(LegacyManager *manager, unsigned index) {
        if (index < cameras.size() && cameras[index]) {
            manager->display[index] = textures[index];
            active_flags(manager)[index] = 1;
        }
    }

    // Rootage also passes a decoder option, unused with webcam capture
    static void open_with_decoder_hook(LegacyManager *manager, unsigned index, uint8_t) {
        open_hook(manager, index);
    }

    static void shutdown_hook(LegacyManager *manager) {
        // stop capture before releasing the game's AFP handles
        cameras = {};
        camera_release();
        for (auto &afp : textures) {
            if (afp) {
                using Release = void (*)(AfpTexture *);
                reinterpret_cast<Release *>(afp->vftbl)[1](afp);
                afp = nullptr;
            }
        }
        shutdown_orig(manager);
    }

    bool try_init_legacy_camera_hooks(HMODULE module, const std::string &pe) {
        const auto *build = std::ranges::find(builds, pe, &CameraOffsets::pe);
        if (build == std::end(builds)) {
            return false;
        }
        offsets = build;
        log_info("iidx:camhook", "using IIDX {} camera manager", offsets->version);

        const auto base = reinterpret_cast<uintptr_t>(module);
        const auto hook = [base](uintptr_t rva, auto replacement,
                decltype(replacement) *original = nullptr) {
            auto fn = reinterpret_cast<decltype(replacement)>(base + rva);
            detour::trampoline(fn, replacement, original);
        };
        create_texture = reinterpret_cast<decltype(create_texture)>(base + offsets->create_texture);
        hook(offsets->init, init_hook, &init_orig);
        hook(offsets->shutdown, shutdown_hook, &shutdown_orig);
        hook(offsets->probe, probe_hook);
        hook(offsets->active, active_hook);
        if (offsets->open_with_decoder) {
            hook(offsets->open_with_decoder, open_with_decoder_hook);
        } else {
            hook(offsets->open, open_hook);
        }

        // skip frame decoding and calibration: both require native recorder objects
        hook(offsets->update, +[](LegacyManager *) {});
        hook(offsets->calibrate, +[](LegacyManager *, unsigned, const void *) {});
        return true;
    }
}

#endif
