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
        ButtonState previous;
        uint64_t id = 0;
        uint64_t count = 0;
        std::vector<Edge> edges;

        uint64_t oldest() const {
            return count > CAPACITY ? count - CAPACITY : 0;
        }

        const Edge &edge(uint64_t index) const {
            return edges[index % edges.size()];
        }

        void update(bool down, double now) {
            if (raw.down == down) {
                return;
            }

            if (edges.empty()) {
                static std::atomic<uint64_t> next_id {0};
                id = ++next_id;
                // keep one spare slot so cancelling the newest edge preserves the full history
                edges.resize(CAPACITY + 1);
            }

            // multiple HID reports in one raw input message can cancel each other
            if (count && edge(count - 1).time == now) {
                --count;
                raw = previous;
                return;
            }

            edges[count % edges.size()] = {now, down};
            ++count;
            previous = raw;
            raw.set(down, now);
        }
    };
}
