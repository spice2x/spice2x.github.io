#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace rawinput {

    struct ButtonState {
        bool down = false;
        double last_down = 0.0;
        double last_up = 0.0;

        void set(bool pressed, double time) {
            if (down != pressed) {
                down = pressed;
                (down ? last_down : last_up) = time;
            }
        }
    };

    // physical transitions are recorded under the device lock, independently of bindings
    struct ButtonTiming {
        struct Edge {
            double time;
            bool down;
        };
        static constexpr std::size_t CAPACITY = 32;
        ButtonState raw;
        uint64_t id = 0;
        uint64_t count = 0;
        std::vector<Edge> edges;

        uint64_t oldest() const {
            return count > CAPACITY ? count - CAPACITY : 0;
        }

        const Edge &edge(uint64_t index) const {
            return edges[index % CAPACITY];
        }

        void update(bool down, double now) {
            if (raw.down == down) {
                return;
            }

            if (edges.empty()) {
                static std::atomic<uint64_t> next_id {0};
                id = ++next_id;
                edges.resize(CAPACITY);
            }
            edges[count % CAPACITY] = {now, down};
            ++count;
            raw.set(down, now);
        }
    };
}
