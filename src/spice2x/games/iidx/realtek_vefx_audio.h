#pragma once

#ifndef SPICE64
#include <array>
#include <atomic>
#include <cstdint>

namespace games::iidx::realtek_vefx {
    // the game writes these settings while the audio thread reads them.
    extern std::atomic<bool> eq_enabled;
    extern std::array<std::atomic<int32_t>, 10> gains;
    bool set_environment(int32_t id);

    bool init_audio();
}
#endif
