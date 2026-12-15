#pragma once

#include <cstdint>
#include <mutex>

namespace acio::mdxf {
    // borrow the existing MDXF rings without changing the legacy reader
    struct Ring {
        uint8_t (&entries)[16][32];
        uint8_t &head;
        std::mutex &mutex;
    };
    extern const Ring rings[2];
    extern bool STATUS_BUFFER_FREEZE;
    uint64_t arkGetTickTime64();

    namespace timestamp {
        void on_game_poll(int player);
        void on_input_changed(bool override_changed);
    }
}
