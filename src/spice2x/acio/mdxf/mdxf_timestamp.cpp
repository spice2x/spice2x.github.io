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

    // match the Buttons tab order: Up, Down, Left, Right
    constexpr uint16_t PANEL_MASKS[] = {0xF000, 0x0F00, 0x00F0, 0x000F};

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
        double previous_cutoff = 0.0;
        GameAPI::Buttons::PollCursor panels[std::size(PANEL_MASKS)];
        GameAPI::Analogs::PollCursor axes[2];
        std::vector<PanelChange> changes;

        // track each input source separately from the last combined report
        uint16_t buttons = 0;
        uint16_t axis_fix = 0;

        // reserve space for real changes before padding this poll
        Report last {};
        std::vector<Report> pending;

        Report latest() const {
            return pending.empty() ? last : pending.back();
        }
    };
    static Pad pads[2];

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
        const auto previous = pad.latest();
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
        const auto latest = pad.latest();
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

    // return the current Buttons mask and collect arrow changes since the last poll
    static uint16_t poll_buttons(int player, const GameAPI::Buttons::PollContext &context) {
        using namespace games::ddr;
        auto &pad = pads[player];
        const auto first = player == 0 ? Buttons::P1_PANEL_UP : Buttons::P2_PANEL_UP;
        auto &buttons = get_buttons();

        uint16_t button_state = 0;
        for (size_t i = 0; i < std::size(PANEL_MASKS); ++i) {
            auto &cursor = pad.panels[i];
            if (GameAPI::Buttons::poll(RI_MGR.get(), buttons.at(first + i), cursor, &context)) {
                button_state |= PANEL_MASKS[i];
            }

            for (const auto &edge : cursor.transitions) {
                pad.changes.push_back({edge.time, PANEL_MASKS[i], edge.pressed});
            }
        }

        return button_state;
    }

    // map Axis Fix to the same arrow masks, allowing opposite directions together
    static uint16_t read_axis_fix(int player, const GameAPI::Buttons::PollContext &context) {
        auto &pad = pads[player];
        using namespace games::ddr;
        auto &analogs = get_analogs();
        const auto y = player == 0 ? Analogs::P1_UP_DOWN : Analogs::P2_UP_DOWN;
        const auto x = player == 0 ? Analogs::P1_LEFT_RIGHT : Analogs::P2_LEFT_RIGHT;
        uint16_t state = pad.axis_fix;
        const auto poll_axis = [&](size_t axis, Analog &analog) {
            auto &cursor = pad.axes[axis];
            const auto value = GameAPI::Analogs::poll(RI_MGR.get(), analog, cursor, context);
            const auto record = [&](float sample, double time) {
                const auto directions = decode_axis(sample);
                const bool pressed[] = {directions.negative, directions.positive};
                for (size_t i = 0; i < 2; ++i) {
                    const auto mask = PANEL_MASKS[axis * 2 + i];
                    if (pressed[i] != ((state & mask) != 0)) {
                        state ^= mask;
                        pad.changes.push_back({time, mask, pressed[i], true});
                    }
                }
            };
            for (const auto &sample : cursor.samples) {
                record(sample.value, sample.time);
            }
            record(value, context.cutoff);
        };
        poll_axis(0, analogs.at(y));
        poll_axis(1, analogs.at(x));
        return state;
    }

    // merge all four arrows into chronological reports using DDR's clock
    static void replay_changes(Pad &pad, double now, uint64_t ticks) {
        std::stable_sort(pad.changes.begin(), pad.changes.end(), [](const auto &a, const auto &b) {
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
            queue_change(pad, pad.buttons | pad.axis_fix, ticks - std::min<uint64_t>(ticks, age));
        }
    }

    // only the requested player's cursor and report ring advance
    void on_game_poll(int player) {
        auto &pad = pads[player];
        std::lock_guard<std::mutex> lock(rings[player].mutex);

        // resume from the live state rather than replaying taps made while frozen
        if (STATUS_BUFFER_FREEZE) {
            pad.previous_cutoff = 0.0;
            for (auto &cursor : pad.panels) {
                cursor.bindings.clear();
            }
            return;
        }
        if (!RI_MGR) {
            return;
        }

        // use one cutoff so a HID report arriving between arrows can't split a jump
        GameAPI::Buttons::PollContext context {.previous_cutoff = pad.previous_cutoff};
        const auto ticks = arkGetTickTime64();
        pad.changes.clear();
        const auto button_state = poll_buttons(player, context);
        const auto axis_fix = read_axis_fix(player, context);

        // the first poll and thaw establish one baseline, not separate axis and button events
        if (pad.previous_cutoff != 0.0 && !pad.changes.empty()) {
            replay_changes(pad, context.cutoff, ticks);
        }

        // finish with the live state, including Axis Fix and any binding changes
        pad.previous_cutoff = context.cutoff;
        pad.buttons = button_state;
        pad.axis_fix = axis_fix;
        queue_change(pad, button_state | axis_fix, ticks);

        publish_history(player, ticks);
    }
}
