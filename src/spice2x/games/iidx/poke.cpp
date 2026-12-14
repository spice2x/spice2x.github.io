#include "poke.h"

#include <atomic>
#include <chrono>
#include <iterator>
#include <thread>
#include <windows.h>

#include "games/iidx/iidx.h"
#include "hooks/graphics/graphics.h"
#include "misc/eamuse.h"
#include "touch/native/inject.h"
#include "util/logging.h"

namespace games::iidx::poke {

    using namespace std::chrono_literals;

    static std::thread *THREAD = nullptr;
    static std::atomic<bool> THREAD_RUNNING { false };

    constexpr SIZE IIDX_KEYPAD_CANVAS { 1920, 1080 };
    constexpr auto POLL_INTERVAL = 50ms;
    constexpr auto HELD_SAMPLE_DELAY = 16ms;

    struct KeypadButton {
        eam_io_keypad_scan_code key;
        int column;
        int row;
    };

    // row zero is the top of the keypad; keep scan priority when several keys go down
    constexpr KeypadButton BUTTONS[] = {
        { EAM_IO_KEYPAD_0,  0, 3 },
        { EAM_IO_KEYPAD_1,  0, 2 },
        { EAM_IO_KEYPAD_2,  1, 2 },
        { EAM_IO_KEYPAD_3,  2, 2 },
        { EAM_IO_KEYPAD_4,  0, 1 },
        { EAM_IO_KEYPAD_5,  1, 1 },
        { EAM_IO_KEYPAD_6,  2, 1 },
        { EAM_IO_KEYPAD_7,  0, 0 },
        { EAM_IO_KEYPAD_8,  1, 0 },
        { EAM_IO_KEYPAD_9,  2, 0 },
        { EAM_IO_KEYPAD_00, 1, 3 },
    };

    static bool press_keypad(POINT position) {
        if (GRAPHICS_WINDOWED) {
            return nativetouch::inject::inject_synthetic_touch_from_canvas(
                position, IIDX_KEYPAD_CANVAS, true);
        }

        // fullscreen TDJ reads primary-display pixels, not touch-window client pixels
        DEVMODEW mode {};
        mode.dmSize = sizeof(mode);
        if (!EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode)) {
            log_warning("poke", "could not read primary display resolution");
            return false;
        }
        position.x = MulDiv(position.x, mode.dmPelsWidth, IIDX_KEYPAD_CANVAS.cx);
        position.y = MulDiv(position.y, mode.dmPelsHeight, IIDX_KEYPAD_CANVAS.cy);
        return nativetouch::inject::inject_synthetic_touch(position, true);
    }

    static bool press_first_key(size_t unit, uint16_t pressed) {
        // top-left button centers in the 1080p layout; buttons are 90px with a 15px gap
        const POINT origin { unit == 0 ? 135 : 1575, 615 };
        constexpr int spacing = 105;
        for (const auto &button : BUTTONS) {
            if (pressed & (1 << button.key)) {
                return press_keypad({
                    origin.x + button.column * spacing,
                    origin.y + button.row * spacing,
                });
            }
        }

        // decimal toggles the keypad rather than pressing a grid button
        if (pressed & (1 << EAM_IO_KEYPAD_DECIMAL)) {
            return press_keypad({ unit == 0 ? 60 : IIDX_KEYPAD_CANVAS.cx - 60, 50 });
        }
        return false;
    }

    static void poll_keypads() {
        log_info("poke", "enabled");
        uint16_t previous[2] {};
        while (THREAD_RUNNING) {
            // sample both players, but inject only one newly pressed key per poll
            bool down = false;
            for (size_t unit = 0; unit < std::size(previous); ++unit) {
                const auto state = eamuse_get_keypad_state(unit);
                const uint16_t pressed = state & ~previous[unit];
                previous[unit] = state;
                if (!down && pressed) {
                    down = press_first_key(unit, pressed);
                }
            }

            const auto release_at = std::chrono::steady_clock::now() + POLL_INTERVAL;
            if (down && GRAPHICS_WINDOWED) {
                // let IIDX sample the held contact before it processes the release
                std::this_thread::sleep_for(HELD_SAMPLE_DELAY);
                if (!nativetouch::inject::refresh_synthetic_touch()) {
                    log_warning("poke", "could not post keypad touch update");
                }
            }
            std::this_thread::sleep_until(release_at);
            if (down) {
                nativetouch::inject::inject_synthetic_touch({}, false);
            }
        }
    }

    void enable() {
        if (THREAD) {
            return;
        }
        if (!games::iidx::NATIVE_TOUCH) {
            log_warning("poke", "keypad touch emulation requires native touch; disabled");
            return;
        }

        THREAD_RUNNING = true;
        THREAD = new std::thread(poll_keypads);
    }

    void disable() {
        if (!THREAD) {
            return;
        }

        THREAD_RUNNING = false;
        THREAD->join();
        delete THREAD;
        THREAD = nullptr;
        log_info("poke", "disabled");
    }
}
