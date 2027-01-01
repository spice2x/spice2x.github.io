#include "camera.h"

#if SPICE64 && !SPICE_XP

#include "util/detour.h"
#include "util/logging.h"

namespace games::iidx {
    using Camera::AfpTexture;

    struct LegacyManager {
        uint8_t reserved[40];
        AfpTexture *display[2];
    };

    static bool rootage;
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
            const bool hd = rootage && i == 0;
            auto &afp = textures[i];
            afp = create_texture(hd ? 1280 : 640, hd ? 720 : 480,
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
        return reinterpret_cast<uint8_t *>(manager) + (rootage ? 216 : 152);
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
    static void rootage_open_hook(LegacyManager *manager, unsigned index, uint8_t) {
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
        // CANNON BALLERS 2018091900 and Rootage 2019042300 only
        rootage = pe == "5d651fc5_415844";
        if (!rootage && pe != "5b985f71_183324") {
            return false;
        }
        log_info("iidx:camhook", "using IIDX {} camera manager", rootage ? 26 : 25);

        const auto base = reinterpret_cast<uintptr_t>(module);
        const auto hook = [base](uintptr_t rva, auto replacement,
                decltype(replacement) *original = nullptr) {
            auto fn = reinterpret_cast<decltype(replacement)>(base + rva);
            detour::trampoline(fn, replacement, original);
        };
        create_texture = reinterpret_cast<decltype(create_texture)>(
                base + (rootage ? 0x377950 : 0x1144D0));
        hook(rootage ? 0x105440 : 0x627E0, init_hook, &init_orig);
        hook(rootage ? 0x104F70 : 0x624F0, shutdown_hook, &shutdown_orig);
        hook(rootage ? 0x104B70 : 0x622D0, probe_hook);
        hook(rootage ? 0x105490 : 0x62820, active_hook);
        if (rootage) {
            hook(0x1059A0, rootage_open_hook);
        } else {
            hook(0x62C00, open_hook);
        }

        // skip frame decoding and calibration: both require native recorder objects
        hook(rootage ? 0x105C20 : 0x62E50, +[](LegacyManager *) {});
        hook(rootage ? 0x104A20 : 0x62180, +[](LegacyManager *, unsigned, const void *) {});
        return true;
    }
}

#endif
