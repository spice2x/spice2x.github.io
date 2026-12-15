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
    constexpr uint64_t HISTORY_SPAN_MS = (GAME_HISTORY - 1) * SAMPLE_INTERVAL_MS;

    // one panel transition, with its performance-clock time in seconds
    struct PanelChange {
        double time;
        uint16_t mask;
        bool pressed;
        bool axis = false;
    };

    struct Report {
        uint64_t time;
        uint16_t state;
    };

    struct Pad {
        // collect changes from all four arrows between polls
        std::atomic<bool> needs_live_updates {false};
        GameAPI::PollGroup group;
        GameAPI::Buttons::PollCursor panels[4];
        std::vector<PanelChange> changes;

        // track each input source separately from the last combined report
        uint16_t buttons = 0;
        uint16_t axis_fix = 0;

        // keep actual changes separate from padding until DDR asks for the reports
        Report last {};
        std::vector<Report> pending;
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
    static void write_sample(int player, Report report) {
        const auto &ring = rings[player];
        ring.head = (ring.head + 1) % std::size(ring.entries);
        auto &entry = ring.entries[ring.head];
        std::memset(entry, 0, sizeof(entry));

        // bytes 4 and 5 hold the four sensor masks, followed by the game tick at 0x18
        entry[4] = report.state >> 8;
        entry[5] = report.state & 0xFF;
        std::memcpy(entry + 0x18, &report.time, sizeof(report.time));
    }

    // keep the newest changes DDR can read, including distinct changes in the same millisecond
    static void queue_change(Pad &pad, uint16_t state, uint64_t time) {
        const auto previous = pad.pending.empty() ? pad.last : pad.pending.back();
        if (state == previous.state) {
            return;
        }
        if (pad.pending.size() == GAME_HISTORY) {
            pad.pending.erase(pad.pending.begin());
        }
        pad.pending.push_back({std::max(time, previous.time), state});
    }

    // DDR dates a held arrow from the oldest matching report. On a long frame,
    // don't let an earlier hold of that arrow backdate a new step.
    static void discard_stale_holds(std::vector<Report> &reports, uint64_t ticks) {
        if (reports.empty() || ticks - reports.front().time <= HISTORY_SPAN_MS) {
            return;
        }

        // a stale hold may also appear in newer reports when another arrow changes
        uint16_t stale = 0;
        for (const auto &report : reports) {
            if (ticks - report.time <= HISTORY_SPAN_MS) {
                break;
            }
            stale |= report.state;
        }

        // keep each affected arrow back to its most recent release
        stale &= reports.back().state;
        uint16_t continuous = stale;
        for (auto it = reports.rbegin(); it != reports.rend(); ++it) {
            continuous &= it->state;
            it->state &= ~stale | continuous;
        }
    }

    // reserve real changes first, then use spare reports to age out previous steps
    static void publish_history(int player, uint64_t ticks) {
        auto &pad = pads[player];
        const auto latest = pad.pending.empty() ? pad.last : pad.pending.back();
        if (pad.pending.size() < GAME_HISTORY && ticks > latest.time) {
            pad.pending.push_back({ticks, latest.state});
        }
        discard_stale_holds(pad.pending, std::max(ticks, latest.time));

        // padding before the first change can only displace older frames
        size_t padding = GAME_HISTORY - pad.pending.size();
        for (size_t i = 0; i < pad.pending.size(); ++i) {
            const auto &report = pad.pending[i];
            if (pad.last.time != 0) {
                // repeat the previous state, leaving at least 2 ms before the next report
                const auto limit = i == 0 ? std::size(rings[player].entries) - 1 : padding;
                auto gap = std::min(report.time - pad.last.time, (limit + 1) * SAMPLE_INTERVAL_MS);
                while (gap > SAMPLE_INTERVAL_MS + 2) {
                    gap -= SAMPLE_INTERVAL_MS;
                    write_sample(player, {report.time - gap, pad.last.state});
                    if (i != 0) {
                        --padding;
                    }
                }
            }
            write_sample(player, report);
            pad.last = report;
        }
        pad.pending.clear();
    }

    // match the Buttons tab order: Up, Down, Left, Right
    constexpr uint16_t PANEL_MASKS[] = {0xF000, 0x0F00, 0x00F0, 0x000F};

    // return the current Buttons mask and collect arrow changes since the last poll
    static uint16_t poll_buttons(int player, const GameAPI::Buttons::PollContext &context) {
        using namespace games::ddr;
        auto &pad = pads[player];
        const auto first = player == 0 ? Buttons::P1_PANEL_UP : Buttons::P2_PANEL_UP;
        auto &buttons = get_buttons();

        pad.changes.clear();
        uint16_t button_state = 0;
        bool needs_live_updates = false;
        for (size_t i = 0; i < std::size(PANEL_MASKS); ++i) {
            auto &cursor = pad.panels[i];
            if (GameAPI::Buttons::poll(RI_MGR.get(), buttons.at(first + i), cursor, &context)) {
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
        auto &pad = pads[player];
        auto &group = pad.group;
        games::ddr::get_analog_y_axis(player + 1, axes[0], axes[1], &group);
        const auto y_time = group.value_time;
        games::ddr::get_analog_x_axis(player + 1, axes[2], axes[3], &group);
        uint16_t axis_fix = 0;
        for (size_t i = 0; i < std::size(PANEL_MASKS); ++i) {
            if (axes[i]) {
                axis_fix |= PANEL_MASKS[i];
            }
            if ((axis_fix ^ pad.axis_fix) & PANEL_MASKS[i]) {
                const auto time = i < 2 ? y_time : group.value_time;
                pad.changes.push_back({time, PANEL_MASKS[i], axes[i], true});
            }
        }
        return axis_fix;
    }

    // merge all four arrows into chronological reports using DDR's clock
    static void replay_changes(int player, uint16_t axis_fix, double now, uint64_t ticks) {
        auto &pad = pads[player];

        // preserve a Buttons-to-Axis Fix handoff without backdating new arrows
        const uint16_t handoff = axis_fix & pad.buttons;

        std::sort(pad.changes.begin(), pad.changes.end(), [](const auto &a, const auto &b) {
            return a.time < b.time;
        });

        // apply simultaneous changes together so a jump produces one report
        for (size_t i = 0; i < pad.changes.size();) {
            const auto time = pad.changes[i].time;
            do {
                const auto &change = pad.changes[i++];
                auto &state = change.axis ? pad.axis_fix : pad.buttons;
                if (change.pressed) {
                    state |= change.mask;
                } else {
                    state &= ~change.mask;
                }
            } while (i < pad.changes.size() && pad.changes[i].time == time);

            const auto age = std::llround(std::max(0.0, now - time) * 1000.0);
            queue_change(pad, pad.buttons | pad.axis_fix | handoff, ticks - std::min<uint64_t>(ticks, age));
        }
    }

    // replay one player's pending changes, then reconcile them with the live pad state
    static void update_pad_history(int player, bool game_poll) {
        auto &pad = pads[player];
        std::lock_guard<std::mutex> lock(rings[player].mutex);

        // resume from the live state rather than replaying taps made while frozen
        if (STATUS_BUFFER_FREEZE) {
            pad.pending.clear();
            for (auto &cursor : pad.panels) {
                cursor.bindings.clear();
            }
            return;
        }
        if (!RI_MGR) {
            return;
        }

        // use one cutoff so a HID report arriving between arrows can't split a jump
        GameAPI::Buttons::PollContext context;
        pad.group.begin(context.cutoff);
        context.group = &pad.group;
        const auto ticks = arkGetTickTime64();
        const auto button_state = poll_buttons(player, context);
        const auto axis_fix = read_axis_fix(player);
        replay_changes(player, axis_fix, context.cutoff, ticks);

        // finish with the live state, including Axis Fix and any binding changes
        pad.buttons = button_state;
        pad.axis_fix = axis_fix;
        queue_change(pad, button_state | axis_fix, ticks);

        // callbacks collect changes without modifying the game's current snapshot
        if (game_poll) {
            publish_history(player, ticks);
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
