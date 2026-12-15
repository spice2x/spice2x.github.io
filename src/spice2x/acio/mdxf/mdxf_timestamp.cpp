#include "mdxf_timestamp.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <iterator>
#include <mutex>
#include <vector>

#include "avs/game.h"
#include "games/ddr/ddr.h"
#include "games/ddr/io.h"
#include "launcher/launcher.h"
#include "rawinput/rawinput.h"
#include "util/time.h"

namespace acio::mdxf::timestamp {

    // DDR reads the seven newest reports from the 16-entry MDXF ring
    constexpr uint64_t SAMPLE_INTERVAL_MS = 4;
    constexpr size_t GAME_HISTORY = 7;

    // one button transition, with its performance-clock time in seconds
    struct PanelChange {
        double time;
        uint16_t mask;
        bool pressed;
    };

    struct Pad {
        // collect changes from all four arrows between polls
        std::atomic<bool> needs_live_updates {false};
        GameAPI::Buttons::PollCursor panels[4];
        std::vector<PanelChange> changes;

        // track each input source separately from the last combined report
        uint16_t buttons = 0;
        uint16_t axis_fix = 0;
        uint16_t state = 0;
        uint64_t time = 0;

        // track the first press DDR hasn't seen yet, in game milliseconds
        uint64_t first_press = 0;
        size_t samples_since_press = 0;
    };
    static Pad pads[2];

    // use DDR's clock when available and the Windows millisecond clock otherwise
    static uint64_t arkGetTickTime64() {
        if (!avs::game::DLL_INSTANCE) {
            return timeGetTime();
        }
        using GetTickTime = uint64_t (__cdecl *)();
        static const auto get_ticks = reinterpret_cast<GetTickTime>(
                GetProcAddress(avs::game::DLL_INSTANCE, "arkGetTickTime64"));
        return get_ticks ? get_ticks() : timeGetTime();
    }

    // write one MDXF report to the next slot in the player's ring
    static void write_sample(int player, uint16_t state, uint64_t time) {
        auto &pad = pads[player];
        const auto &ring = rings[player];
        ring.head = (ring.head + 1) % std::size(ring.entries);
        auto &entry = ring.entries[ring.head];
        std::memset(entry, 0, sizeof(entry));

        // bytes 4 and 5 hold the four sensor masks, followed by the game tick at 0x18
        entry[4] = state >> 8;
        entry[5] = state & 0xFF;
        std::memcpy(entry + 0x18, &time, sizeof(time));

        // padding and real changes both count toward DDR's seven reports
        pad.state = state;
        pad.time = time;
        if (pad.first_press) {
            ++pad.samples_since_press;
        }
    }

    // pad the gap before a report so DDR doesn't mistake an old step for a new one
    static void append_sample(int player, uint16_t state, uint64_t time, bool game_poll = false) {
        // keep time monotonic but allow distinct changes in the same millisecond
        auto &pad = pads[player];
        time = std::max(time, pad.time);
        if (time == pad.time && state == pad.state) {
            return;
        }

        if (pad.time != 0) {
            uint64_t interval = SAMPLE_INTERVAL_MS;

            // within the legacy thread's 48 ms window, widen the spacing if needed
            // to keep the first press visible and leave room for the game poll
            if (pad.first_press && time - pad.first_press <= (GAME_HISTORY - 1) * 8) {
                const auto reserved = pad.samples_since_press + (game_poll ? 0 : 1);
                const auto slots = GAME_HISTORY > reserved ? GAME_HISTORY - reserved : 1;
                interval = std::max<uint64_t>(interval, (time - pad.time + slots - 1) / slots);
            }

            // repeat the previous state for at most one ring, stopping 2 ms short
            const auto max_gap = interval * std::size(rings[player].entries);
            auto previous = time - std::min(time - pad.time, max_gap);
            while (time - previous > interval + 2) {
                previous += interval;
                write_sample(player, pad.state, previous);
            }
        }

        // start counting reports at the first newly pressed arrow, not its padding
        if (!pad.first_press && (state & ~pad.state)) {
            pad.first_press = time;
            pad.samples_since_press = 0;
        }
        write_sample(player, state, time);
    }

    // match the Buttons tab order: Up, Down, Left, Right
    constexpr uint16_t PANEL_MASKS[] = {0xF000, 0x0F00, 0x00F0, 0x000F};

    // return the current Buttons mask and collect arrow changes since the last poll
    static uint16_t poll_buttons(int player) {
        using namespace games::ddr;
        auto &pad = pads[player];
        const auto first = player == 0 ? Buttons::P1_PANEL_UP : Buttons::P2_PANEL_UP;
        auto &buttons = get_buttons();

        pad.changes.clear();
        uint16_t button_state = 0;
        bool needs_live_updates = false;
        for (size_t i = 0; i < std::size(PANEL_MASKS); ++i) {
            auto &cursor = pad.panels[i];
            if (GameAPI::Buttons::poll(RI_MGR.get(), buttons.at(first + i), cursor)) {
                button_state |= PANEL_MASKS[i];
            }
            needs_live_updates |= cursor.needs_live_updates;

            for (const auto &edge : cursor.transitions) {
                pad.changes.push_back({edge.time, PANEL_MASKS[i], edge.pressed});
            }
        }

        // keep raw input callbacks for bindings without history, including Axis Fix
        auto &analogs = get_analogs();
        const auto x = player == 0 ? Analogs::P1_LEFT_RIGHT : Analogs::P2_LEFT_RIGHT;
        const auto y = player == 0 ? Analogs::P1_UP_DOWN : Analogs::P2_UP_DOWN;
        pad.needs_live_updates = needs_live_updates ||
                !analogs.at(x).getDeviceIdentifier().empty() ||
                !analogs.at(y).getDeviceIdentifier().empty();
        return button_state;
    }

    // map Axis Fix to the same arrow masks, allowing opposite directions together
    static uint16_t read_axis_fix(int player) {
        bool axes[4] {};
        games::ddr::get_analog_y_axis(player + 1, axes[0], axes[1]);
        games::ddr::get_analog_x_axis(player + 1, axes[2], axes[3]);
        uint16_t axis_fix = 0;
        for (size_t i = 0; i < std::size(PANEL_MASKS); ++i) {
            if (axes[i]) {
                axis_fix |= PANEL_MASKS[i];
            }
        }
        return axis_fix;
    }

    // merge all four arrows into chronological reports using DDR's clock
    static void replay_changes(int player, uint16_t axis_fix, double now, uint64_t ticks) {
        auto &pad = pads[player];

        // preserve a Buttons-to-Axis Fix handoff without backdating new arrows
        const uint16_t held_axes = pad.axis_fix | (axis_fix & pad.state);

        std::sort(pad.changes.begin(), pad.changes.end(), [](const auto &a, const auto &b) {
            return a.time < b.time;
        });

        // apply simultaneous changes together so a jump produces one report
        for (size_t i = 0; i < pad.changes.size();) {
            const auto time = pad.changes[i].time;
            do {
                const auto &change = pad.changes[i++];
                if (change.pressed) {
                    pad.buttons |= change.mask;
                } else {
                    pad.buttons &= ~change.mask;
                }
            } while (i < pad.changes.size() && pad.changes[i].time == time);

            // subtract the change's age from the game tick without going below zero
            const uint16_t state = pad.buttons | held_axes;
            if (state != pad.state) {
                const auto age = std::llround((now - time) * 1000.0);
                append_sample(player, state, ticks - std::min<uint64_t>(ticks, age));
            }
        }
    }

    // replay one player's pending changes, then reconcile them with the live pad state
    static void update_pad_history(int player, bool game_poll) {
        auto &pad = pads[player];
        std::lock_guard<std::mutex> lock(rings[player].mutex);

        // resume from the live state rather than replaying taps made while frozen
        if (STATUS_BUFFER_FREEZE) {
            for (auto &cursor : pad.panels) {
                cursor.bindings.clear();
            }
            return;
        }
        if (!RI_MGR) {
            return;
        }

        const auto button_state = poll_buttons(player);
        const auto axis_fix = read_axis_fix(player);

        // sample both clocks together because QPC and DDR have different origins
        const auto now = get_performance_seconds();
        const auto ticks = arkGetTickTime64();
        replay_changes(player, axis_fix, now, ticks);

        // finish with the live state, including Axis Fix and any binding changes
        pad.buttons = button_state;
        pad.axis_fix = axis_fix;
        const uint16_t state = button_state | axis_fix;
        if (game_poll || state != pad.state) {
            append_sample(player, state, ticks, game_poll);
        }

        // only a game poll ends the current history window
        if (game_poll) {
            pad.first_press = 0;
        }
    }

    // finish this player's history window when DDR polls the pad
    void on_game_poll(int player) {
        update_pad_history(player, true);
    }

    // capture overrides and bindings without history between game polls
    void on_input_changed(bool override_changed) {
        for (int player = 0; player < 2; ++player) {
            if (override_changed || pads[player].needs_live_updates) {
                update_pad_history(player, false);
            }
        }
    }
}
