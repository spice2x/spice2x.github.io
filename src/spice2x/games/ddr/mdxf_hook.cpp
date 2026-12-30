#include "mdxf_hook.h"

#include <array>
#include <cstddef>
#include <cstdint>

#include "ddr.h"
#include "io.h"
#include "rawinput/rawinput.h"
#include "util/execexe.h"
#include "util/logging.h"

namespace games::ddr {
    struct MDXF_INPUT {
        uint32_t framing_errors;
        uint8_t input[3];
        uint32_t counter;
        uint64_t send_time;
        uint64_t receive_time;
    };
    static_assert(sizeof(MDXF_INPUT) == 32);
    static_assert(offsetof(MDXF_INPUT, input) == 4);
    static_assert(offsetof(MDXF_INPUT, counter) == 8);

    static std::array<uint32_t, 2> counters {};

    static void __fastcall ac_io_mdxf_initialize(uint8_t, uint32_t, uint32_t) {
        counters.fill(0);
    }

    static int32_t __fastcall ac_io_mdxf_update() {
        return 5; // working
    }

    static uint8_t __fastcall ac_io_mdxf_get_control_status_buffer(
            int32_t player, MDXF_INPUT *status, uint8_t, uint8_t) {
        if (player < 0 || player >= std::ssize(counters)) {
            log_warning("ddr_mdxf", "unknown panel {}", player);
            return 0;
        }

        *status = {};
        status->counter = ++counters[player];

        // MDXF numbers players from zero; the DDR axis helpers start at one
        bool up = false, down = false, left = false, right = false;
        get_analog_y_axis(player + 1, up, down);
        get_analog_x_axis(player + 1, left, right);

        const bool p1 = player == 0;
        auto &buttons = get_buttons();
        GameAPI::Buttons::PollContext context;
        const auto pressed = [&](size_t button) {
            return GameAPI::Buttons::getState(RI_MGR, buttons.at(button), &context);
        };
        up |= pressed(p1 ? Buttons::P1_PANEL_UP : Buttons::P2_PANEL_UP);
        down |= pressed(p1 ? Buttons::P1_PANEL_DOWN : Buttons::P2_PANEL_DOWN);
        left |= pressed(p1 ? Buttons::P1_PANEL_LEFT : Buttons::P2_PANEL_LEFT);
        right |= pressed(p1 ? Buttons::P1_PANEL_RIGHT : Buttons::P2_PANEL_RIGHT);

        // each arrow reports four sensors
        status->input[0] = (up ? 0xf0 : 0) | (down ? 0x0f : 0);
        status->input[1] = (left ? 0xf0 : 0) | (right ? 0x0f : 0);
        return 1;
    }

    void mdxf_hook_init() {
        constexpr auto mdxf = "libio-mdxf.dll";
        execexe::load_library(mdxf);

        decltype(&ac_io_mdxf_initialize) initialize_orig = nullptr;
        decltype(&ac_io_mdxf_update) update_orig = nullptr;
        decltype(&ac_io_mdxf_get_control_status_buffer) get_status_orig = nullptr;
        execexe::trampoline(mdxf, "ac_io_mdxf_initialize", ac_io_mdxf_initialize, &initialize_orig);
        execexe::trampoline(mdxf, "ac_io_mdxf_update", ac_io_mdxf_update, &update_orig);
        execexe::trampoline(mdxf, "ac_io_mdxf_get_control_status_buffer",
                ac_io_mdxf_get_control_status_buffer, &get_status_orig);
    }
}
