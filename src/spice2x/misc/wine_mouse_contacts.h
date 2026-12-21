#pragma once

#include <deque>
#include <optional>
#include <vector>

#include "touch/touch.h"

namespace wintouchemu {
    // Under Wine, a windowed IIDX TDJ subscreen may only receive mouse input.
    // Pace synthetic mouse contacts one phase per Present so short taps between
    // frames are preserved, while leaving real/API touch contacts untouched in
    // their original batch and order.
    class WineMouseContacts {
        std::deque<TouchEvent> pending;
        std::optional<TouchEvent> held;
        // Keep synthetic IDs above normal hardware contact IDs on mixed input.
        DWORD id = 0x10000;
        bool needs_move = false;

        void push(const TouchEvent &event) {
            if (event.type == TOUCH_MOVE && !pending.empty() && pending.back().type == TOUCH_MOVE) {
                pending.back() = event;
            } else {
                pending.push_back(event);
            }
        }

        std::optional<TouchEvent> next() {
            if (needs_move && (pending.empty() || pending.front().type != TOUCH_MOVE)) {
                needs_move = false;
                return held;
            }
            if (pending.empty()) {
                return held;
            }
            auto event = pending.front();
            pending.pop_front();
            if (event.type == TOUCH_DOWN) {
                if (++id == 0) {
                    id = 0x10000;
                }
            } else if (!held) {
                return std::nullopt;
            }
            event.id = id;
            needs_move = (event.type == TOUCH_DOWN);
            if (event.type == TOUCH_UP) {
                held.reset();
            } else {
                held = event;
                held->type = TOUCH_MOVE;
            }
            return event;
        }

    public:
        void prepare_frame(std::vector<TouchEvent> &events) {
            std::size_t count = 0;
            for (const auto &event : events) {
                if (event.mouse) {
                    push(event);
                } else {
                    events[count++] = event;
                }
            }
            events.resize(count);
            if (auto mouse = next()) {
                events.push_back(*mouse);
            }
        }
    };
}
