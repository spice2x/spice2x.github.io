#pragma once

#include <algorithm>
#include <memory>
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

    struct ButtonDebounce {
        double delay_down;
        double delay_up;
        ButtonState stable;

        ButtonDebounce(double down, double up, const ButtonState &raw)
            : delay_down(down), delay_up(up) {
            // the first read can occur while a release is still being debounced
            if (!raw.down && raw.last_down > 0.0 && raw.last_down + down <= raw.last_up) {
                stable.set(true, raw.last_down + down);
            }
        }

        bool matches(double down, double up) const {
            return delay_down == down && delay_up == up;
        }

        ButtonState sample(const ButtonState &raw, double now) const {
            auto state = stable;
            const double edge = raw.down ? raw.last_down + delay_down : raw.last_up + delay_up;
            if (edge <= now) {
                state.set(raw.down, edge);
            }
            return state;
        }
    };

    // accessed under the device lock. bindings on the same key can have different delays.
    class ButtonTiming {
        ButtonState raw;
        std::vector<std::weak_ptr<ButtonDebounce>> filters;

    public:
        void update(bool down, double now) {
            if (raw.down == down) {
                return;
            }

            // qualify the previous hold before the next edge overwrites it
            for (auto it = filters.begin(); it != filters.end();) {
                if (auto filter = it->lock()) {
                    filter->stable = filter->sample(raw, now);
                    ++it;
                } else {
                    it = filters.erase(it);
                }
            }
            raw.set(down, now);
        }

        ButtonState read(double down, double up, double now,
                std::shared_ptr<ButtonDebounce> &binding) {
            if (down <= 0.0 && up <= 0.0) {
                binding.reset();
                return raw;
            }

            // only reuse filters belonging to this physical key
            for (const auto &entry : filters) {
                auto filter = entry.lock();
                if (filter && filter->matches(down, up)) {
                    binding = filter;
                    return filter->sample(raw, now);
                }
            }

            binding = std::make_shared<ButtonDebounce>(down, up, raw);
            std::erase_if(filters, [](const auto &entry) { return entry.expired(); });
            filters.emplace_back(binding);
            return binding->sample(raw, now);
        }
    };
}
