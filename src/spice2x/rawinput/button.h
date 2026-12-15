#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace rawinput {

    // bounded history of physical or debounced transitions
    struct ButtonTiming {
        struct Edge {
            double time;
            bool pressed; // true for a press, false for a release
        };
        static constexpr std::size_t CAPACITY = 32;
        bool pressed = false;
        uint64_t id = 0;
        uint64_t count = 0;
        std::vector<Edge> edges;

        uint64_t oldest() const {
            return count > CAPACITY ? count - CAPACITY : 0;
        }

        const Edge &edge(uint64_t index) const {
            return edges[index % CAPACITY];
        }

        void update(bool new_pressed, double now) {
            if (pressed == new_pressed) {
                return;
            }

            if (edges.empty()) {
                static std::atomic<uint64_t> next_id {0};
                id = ++next_id;
                edges.resize(CAPACITY);
            }
            pressed = new_pressed;
            edges[count % CAPACITY] = {now, pressed};
            ++count;
        }
    };
}
