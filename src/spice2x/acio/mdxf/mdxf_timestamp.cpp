#include "mdxf_timestamp.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <mutex>
#include <vector>

#include "games/ddr/ddr.h"
#include "games/ddr/io.h"
#include "launcher/launcher.h"
#include "rawinput/rawinput.h"

namespace acio::mdxf::timestamp {

    // DDR reads the seven newest reports from the 16-entry MDXF ring
    constexpr uint64_t SAMPLE_INTERVAL_MS = 4;
    constexpr size_t GAME_HISTORY = 7;
    constexpr uint64_t HISTORY_SPAN_MS = (GAME_HISTORY - 1) * SAMPLE_INTERVAL_MS;
    constexpr size_t TICK_OFFSET = 0x18;

    // match the Buttons tab order: Up, Down, Left, Right
    constexpr uint16_t PANEL_MASKS[] = {0xF000, 0x0F00, 0x00F0, 0x000F};

    // one panel transition, with its performance-clock time in seconds
    struct PanelChange {
        double time;
        uint16_t mask;
        bool pressed;
    };

    struct Report {
        uint64_t time;
        uint16_t state;
    };

    struct Pad {
        bool initialized = false;
        GameAPI::Buttons::PollCursor panels[std::size(PANEL_MASKS)];
        std::vector<PanelChange> changes;
        uint16_t axis_fix = 0;

        // input notifications queue changes without touching the published ring
        Report published {};
        std::vector<Report> pending;

        Report latest() const {
            return pending.empty() ? published : pending.back();
        }

        void queue_change(uint16_t state, uint64_t time) {
            const auto previous = latest();
            if (state == previous.state) {
                return;
            }

            // keep distinct changes even when they fall in the same millisecond
            if (pending.size() == GAME_HISTORY) {
                pending.erase(pending.begin());
            }
            pending.push_back({std::max(time, previous.time), state});
        }
    };
    static Pad pads[2];

    // MDXF stores the four sensor masks high byte first
    static uint16_t read_state(const uint8_t *entry) {
        return (entry[4] << 8) | entry[5];
    }

    static void write_state(uint8_t *entry, uint16_t state) {
        entry[4] = state >> 8;
        entry[5] = state & 0xFF;
    }

    // write one MDXF report to the next slot in the player's ring
    static void write_sample(int player, Report report) {
        const auto &ring = rings[player];
        ring.head = (ring.head + 1) % std::size(ring.entries);
        auto &entry = ring.entries[ring.head];
        std::memset(entry, 0, sizeof(entry));

        write_state(entry, report.state);
        std::memcpy(entry + TICK_OFFSET, &report.time, sizeof(report.time));
    }

    // DDR dates a press from the oldest matching report. On a long frame,
    // don't let an earlier hold of that arrow backdate a new step.
    static void discard_stale_holds(const Ring &ring, uint64_t ticks) {
        const auto entry_at = [&ring](size_t offset) {
            const auto size = std::size(ring.entries);
            return ring.entries[(ring.head + size - offset) % size];
        };

        // scan oldest first, including padding and reports from previous polls
        uint16_t stale = 0;
        for (size_t i = GAME_HISTORY; i > 0; --i) {
            const auto *entry = entry_at(i - 1);
            uint64_t time;
            std::memcpy(&time, entry + TICK_OFFSET, sizeof(time));
            if (ticks - time <= HISTORY_SPAN_MS) {
                break;
            }
            stale |= read_state(entry);
        }
        if (!stale) {
            return;
        }

        // walk backwards past the newest press and its preceding release
        uint16_t seen_pressed = 0;
        uint16_t clear_mask = 0;
        for (size_t i = 0; i < GAME_HISTORY; ++i) {
            auto *entry = entry_at(i);
            const auto state = read_state(entry);
            seen_pressed |= state & stale;
            clear_mask |= seen_pressed & ~state;
            if (state & clear_mask) {
                write_state(entry, state & ~clear_mask);
            }
        }
    }

    // reserve real changes first, then use spare reports to age out previous steps
    static void publish_history(int player, uint64_t ticks) {
        auto &pad = pads[player];
        const auto latest = pad.latest();
        if (pad.pending.size() < GAME_HISTORY && ticks > latest.time) {
            pad.pending.push_back({ticks, latest.state});
        }

        // before the first change, padding can only displace previous frames
        size_t padding_left = std::size(rings[player].entries) - 1;
        for (size_t i = 0; i < pad.pending.size(); ++i) {
            const auto &report = pad.pending[i];

            // repeat the previous state, leaving at least 2 ms before the next report
            const auto max_gap = (padding_left + 1) * SAMPLE_INTERVAL_MS;
            auto gap = std::min(report.time - pad.published.time, max_gap);
            while (gap > SAMPLE_INTERVAL_MS + 2) {
                gap -= SAMPLE_INTERVAL_MS;
                write_sample(player, {report.time - gap, pad.published.state});
                --padding_left;
            }
            write_sample(player, report);
            pad.published = report;

            // keep every change from this frame in DDR's seven visible slots
            if (i == 0) {
                padding_left = GAME_HISTORY - pad.pending.size();
            }
        }
        pad.pending.clear();
        discard_stale_holds(rings[player], std::max(ticks, latest.time));
    }

    // return the current Buttons mask and collect arrow changes since the last poll
    static uint16_t poll_buttons(int player, const GameAPI::Buttons::PollContext &context) {
        using namespace games::ddr;
        auto &pad = pads[player];
        const auto first = player == 0 ? Buttons::P1_PANEL_UP : Buttons::P2_PANEL_UP;
        auto &buttons = get_buttons();

        pad.changes.clear();
        uint16_t button_state = 0;
        for (size_t i = 0; i < std::size(PANEL_MASKS); ++i) {
            auto &cursor = pad.panels[i];
            if (GameAPI::Buttons::poll(RI_MGR.get(), buttons.at(first + i), cursor, &context)) {
                button_state |= PANEL_MASKS[i];
            }

            for (const auto &edge : cursor.transitions) {
                // live inputs (including hats) are applied together at the end of this poll
                if (edge.time < context.cutoff) {
                    pad.changes.push_back({edge.time, PANEL_MASKS[i], edge.pressed});
                }
            }
        }

        return button_state;
    }

    // Axis Fix has no transition history of its own
    static uint16_t read_axis_fix(int player) {
        bool pressed[std::size(PANEL_MASKS)] {};
        games::ddr::get_analog_y_axis(player + 1, pressed[0], pressed[1]);
        games::ddr::get_analog_x_axis(player + 1, pressed[2], pressed[3]);
        uint16_t state = 0;
        for (size_t i = 0; i < std::size(PANEL_MASKS); ++i) {
            if (pressed[i]) {
                state |= PANEL_MASKS[i];
            }
        }
        return state;
    }

    // merge all four arrows into chronological reports using DDR's clock
    static void replay_changes(Pad &pad, uint16_t axis_fix, double now, uint64_t ticks) {
        // keep held axes and button-to-axis handoffs down without backdating new axes
        uint16_t state = pad.latest().state;
        const uint16_t held = pad.axis_fix | (state & axis_fix);
        std::sort(pad.changes.begin(), pad.changes.end(), [](const auto &a, const auto &b) {
            return a.time < b.time;
        });

        // apply simultaneous changes together so a jump produces one report
        for (size_t i = 0; i < pad.changes.size();) {
            const auto time = pad.changes[i].time;
            do {
                const auto &change = pad.changes[i++];
                if (change.pressed) {
                    state |= change.mask;
                } else {
                    state &= ~change.mask;
                }
            } while (i < pad.changes.size() && pad.changes[i].time == time);

            const auto age = std::llround((now - time) * 1000.0);
            pad.queue_change(state | held, ticks - std::min<uint64_t>(ticks, age));
        }
    }

    static void sample_pad(int player, bool game_poll) {
        auto &pad = pads[player];
        std::lock_guard<std::mutex> lock(rings[player].mutex);

        // resume from the live state rather than replaying taps made while frozen
        if (STATUS_BUFFER_FREEZE) {
            pad.initialized = false;
            pad.pending.clear();
            for (auto &cursor : pad.panels) {
                cursor.bindings.clear();
            }
            return;
        }

        // let DDR establish the baseline for each pad before capturing taps
        if (!RI_MGR || (!game_poll && !pad.initialized)) {
            return;
        }

        // use one cutoff so a HID report arriving between arrows can't split a jump
        GameAPI::Buttons::PollContext context;
        const auto ticks = arkGetTickTime64();
        const auto button_state = poll_buttons(player, context);
        const auto axis_fix = read_axis_fix(player);
        const uint16_t state = button_state | axis_fix;

        // seed all seven visible slots from a fresh game poll on startup or thaw
        if (!pad.initialized) {
            for (size_t i = 1; i < GAME_HISTORY; ++i) {
                write_sample(player, {ticks, 0});
            }
            pad.axis_fix = axis_fix;
            pad.published = {ticks, state};
            write_sample(player, pad.published);
            pad.initialized = true;
            return;
        }

        if (!pad.changes.empty()) {
            replay_changes(pad, axis_fix, context.cutoff, ticks);
        }

        // finish with the live state, including Axis Fix and any binding changes
        pad.axis_fix = axis_fix;
        pad.queue_change(state, ticks);

        // input notifications must not change the ring DDR is currently reading
        if (game_poll) {
            publish_history(player, ticks);
        }
    }

    void on_input_changed() {
        sample_pad(0, false);
        sample_pad(1, false);
    }

    void on_game_poll(int player) {
        sample_pad(player, true);
    }
}
