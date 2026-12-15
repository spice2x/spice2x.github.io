#include "api.h"

#include <algorithm>
#include <cassert>
#include <mutex>
#include <optional>

#include "games/io.h"
#include "launcher/options.h"
#include "launcher/superexit.h"
#include "misc/eamuse.h"
#include "rawinput/rawinput.h"
#include "rawinput/piuio.h"
#include "util/time.h"
#include "util/utils.h"

#include "config.h"

using namespace GameAPI;

std::vector<Button> GameAPI::Buttons::getButtons(const std::string &game_name) {
    return Config::getInstance().getButtons(game_name);
}

std::vector<Button> GameAPI::Buttons::getButtons(Game *game) {
    return Config::getInstance().getButtons(game);
}

static Buttons::State getMidiV2ButtonState(float last_on_time, float last_off_time);

std::vector<Button> GameAPI::Buttons::sortButtons(
        const std::vector<Button> &buttons,
        const std::vector<std::string> &button_names,
        const std::vector<unsigned short> *vkey_defaults)
{
    std::vector<Button> sorted;

    bool button_found;
    int index = 0;
    for (auto &name : button_names) {
        button_found = false;

        for (auto &bt : buttons) {
            if (name == bt.getName()) {
                button_found = true;
                Button button_new = bt;
                if (vkey_defaults) {
                    button_new.setVKeyDefault(vkey_defaults->at(index));
                }
                sorted.push_back(button_new);
                break;
            }
        }

        if (!button_found) {
            auto &button = sorted.emplace_back(name);

            if (vkey_defaults) {
                button.setVKey(vkey_defaults->at(index));
                button.setVKeyDefault(vkey_defaults->at(index));
            }
        }

        ++index;
    }

    return sorted;
}

static std::mutex override_mutex;

void GameAPI::Buttons::setOverride(Button &button, std::optional<State> state, float velocity) {
    std::lock_guard lock(override_mutex);
    const std::optional<bool> before = button.override_enabled ?
            std::optional<bool>(button.override_state) : std::nullopt;
    const auto after = state ? std::optional(*state == BUTTON_PRESSED) : std::nullopt;
    button.override_history.update(before, after, get_performance_seconds());
    if (state) {
        button.override_state = *state;
        button.override_velocity = velocity;
    }
    button.override_enabled = state.has_value();
}

void GameAPI::Analogs::setOverride(Analog &analog, std::optional<float> value) {
    std::lock_guard lock(override_mutex);
    const auto before = analog.override_enabled ? std::optional(analog.override_state) : std::nullopt;
    analog.override_history.update(before, value, get_performance_seconds());
    if (value) {
        analog.override_state = *value;
    }
    analog.override_enabled = value.has_value();
}

// an override masks physical changes until reset, then reveals the physical state at that instant
template<class Control, class T, class Event>
static T apply_overrides(Control &control, const Buttons::PollContext &context, T physical, T current,
        std::vector<Event> &events, T Event::*value) {
    std::lock_guard lock(override_mutex);
    const auto live = control.override_enabled ? std::optional<T>(control.override_state) : std::nullopt;
    std::vector<Event> merged;
    size_t next = 0;
    bool changed = false;
    const auto copy_until = [&](double time, std::optional<T> active) {
        while (next < events.size() && events[next].time <= time) {
            physical = events[next].*value;
            if (!active) {
                merged.push_back(events[next]);
            }
            ++next;
        }
    };
    const auto active = control.override_history.read(live, *context.previous_cutoff, context.cutoff,
            [&](const auto &change) {
                changed = true;
                copy_until(change.time, change.before);
                const auto before = change.before.value_or(physical);
                const auto after = change.after.value_or(physical);
                if (before != after) {
                    merged.push_back({change.time, after});
                }
            });
    if (changed) {
        copy_until(context.cutoff, active);
        events.swap(merged);
    } else if (active) {
        events.clear();
    }
    return active.value_or(current);
}

namespace GameAPI::Buttons {
    struct PollSample {
        PollCursor::Binding &binding;
        std::vector<Transition> &transitions;
        double sampled_at = 0.0;

        void record(double time, bool pressed) {
            if (binding.sampled_at != 0.0 && pressed != binding.pressed) {
                transitions.push_back({time, pressed});
            }
            binding.pressed = pressed;
        }

        void read(const rawinput::ButtonTiming &history, uint64_t end, double time, bool invert) {
            // the first poll establishes a baseline without replaying older taps
            sampled_at = time;
            if (binding.sampled_at == 0.0) {
                return;
            }

            // find the first retained edge strictly after the previous poll
            auto first = end;
            while (first > history.oldest() && history.edge(first - 1).time > binding.sampled_at) {
                --first;
            }

            // replay in time order so a press and release between polls both survive
            for (auto i = first; i < end; ++i) {
                const auto &edge = history.edge(i);
                record(edge.time, edge.pressed != invert);
            }
        }
    };

    static State get_button_state(
        rawinput::RawInputManager *manager,
        Button &button,
        bool check_alts,
        bool check_modifiers,
        PollSample *sample = nullptr,
        const PollContext *context = nullptr);

    static bool modifiers_pressed(rawinput::RawInputManager *manager, Button &button);

    // return the state at the report boundary, optionally collecting transitions up to it
    static State read_button(
            Button &button,
            const rawinput::ButtonTiming &timing,
            PollSample *sample,
            const PollContext *context) {
        // keep shared debounce and the last known state current for live readers
        const bool timed = sample || button.getDebounceDown() > 0.0 || button.getDebounceUp() > 0.0;
        const double now = timed ? get_performance_seconds() : 0.0;
        const auto &history = button.readDebounced(timing, now);
        button.setLastState(history.pressed ? BUTTON_PRESSED : BUTTON_NOT_PRESSED);

        // skip newer edges only for this report. Each edge flips the button once.
        auto end = history.count;
        bool pressed = history.pressed;
        if (context) {
            while (end > history.oldest() && history.edge(end - 1).time > context->cutoff) {
                --end;
                pressed = !pressed;
            }
        }

        if (sample) {
            sample->read(history, end, context ? context->cutoff : now, button.getInvert());
        }
        return pressed ? BUTTON_PRESSED : BUTTON_NOT_PRESSED;
    }
}

bool GameAPI::Buttons::modifiers_pressed(rawinput::RawInputManager *manager, Button &button) {
    const auto modifier_mask = button.getModifierMask();
    if (modifier_mask == 0) {
        return true;
    }

    auto *modifier_buttons = games::get_buttons_modifiers(eamuse_get_game());
    if (!modifier_buttons) {
        return false;
    }

    for (uint8_t index = 0; index < games::ModifierButtons::Size; index++) {
        if ((modifier_mask & (UINT8_C(1) << index)) != 0 &&
            (index >= modifier_buttons->size() ||
             get_button_state(manager, modifier_buttons->at(index), true, false) !=
                 GameAPI::Buttons::BUTTON_PRESSED)) {
            return false;
        }
    }
    return true;
}

GameAPI::Buttons::State GameAPI::Buttons::get_button_state(
        rawinput::RawInputManager *manager,
        Button &_button,
        bool check_alts,
        bool check_modifiers,
        PollSample *sample,
        const PollContext *context) {

    // check override
    if (!(sample && context && context->previous_cutoff) && _button.override_enabled) {
        return _button.override_state;
    }

    // for iterating button alternatives
    auto current_button = &_button;
    auto alternatives = check_alts ? &current_button->getAlternatives() : nullptr;
    unsigned int button_count = 0;
    std::optional<bool> window_has_focus;
    while (true) {

        // modifiers are live gates, independent of the gameplay button's report cutoff
        //
        // note that modifiers cannot process MIDI as the logic is written
        // below, since MIDI buttons are event-based (on event, off event, etc)
        // and cannot be correctly handled by a simple early return
        // there is no explicit check for MIDI here, but the UI should have
        // prevented it
        if (check_modifiers && !modifiers_pressed(manager, *current_button)) {
            button_count++;
            if (!alternatives || alternatives->empty() ||
                button_count - 1 >= alternatives->size()) {
                return BUTTON_NOT_PRESSED;
            }
            current_button = &alternatives->at(button_count - 1);
            continue;
        }

        // naive behavior
        if (current_button->isNaive()) {
            GameAPI::Buttons::State state;
            auto vkey = current_button->getVKey();

            // check for focus
            if (vkey != INVALID_VKEY && rawinput::NAIVE_REQUIRE_FOCUS) {
                if (!window_has_focus.has_value()) {
                    window_has_focus = superexit::has_focus();
                }
                if (!window_has_focus.value()) {
                    vkey = INVALID_VKEY;
                }
            }

            // read
            if (vkey == INVALID_VKEY) {
                state = BUTTON_NOT_PRESSED;
            } else {
                state = (GetAsyncKeyState(vkey) & 0x8000) ? BUTTON_PRESSED : BUTTON_NOT_PRESSED;
            }

            // invert
            if (current_button->getInvert()) {
                if (state == BUTTON_PRESSED) {
                    state = BUTTON_NOT_PRESSED;
                } else {
                    state = BUTTON_PRESSED;
                }
            }

            // return state
            if (state != BUTTON_NOT_PRESSED) {
                return state;
            }

            // get next button
            button_count++;
            if (!alternatives || alternatives->empty() || button_count - 1 >= alternatives->size()) {
                return BUTTON_NOT_PRESSED;
            } else {
                current_button = &alternatives->at(button_count - 1);
                continue;
            }
        }

        // get device
        auto &devid = current_button->getDeviceIdentifier();
        auto device = manager->devices_get(devid, false); // TODO: fix to update only

        // check for focus
        if (device && rawinput::RAWINPUT_REQUIRE_FOCUS) {
            if (!window_has_focus.has_value()) {
                window_has_focus = superexit::has_focus();
            }
            if (!window_has_focus.value()) {
                device = nullptr;
            }
        }

        // get state if device was marked as updated
        GameAPI::Buttons::State state;
        if (device) {

            // lock device
            std::lock_guard<std::mutex> lock(*device->mutex);
            state = current_button->getLastState();

            // get vkey
            auto vKey = current_button->getVKey();
            const rawinput::ButtonTiming *timing = nullptr;

            // update state based on device type
            switch (device->type) {
                case rawinput::MOUSE:
                case rawinput::KEYBOARD: {
                    timing = device->button_timing(vKey);
                    break;
                }
                case rawinput::HID: {
                    auto bat = current_button->getAnalogType();
                    const auto &values = device->hidInfo->value_states;
                    const auto read_value = [&](auto decode) {
                        if (vKey >= values.size()) {
                            return BUTTON_NOT_PRESSED;
                        }
                        auto value = values[vKey];
                        if (sample && context && context->previous_cutoff) {
                            sample->sampled_at = context->cutoff;
                            value = device->hidInfo->track_value(vKey).read(value,
                                    sample->binding.sampled_at, context->cutoff, [&](const auto &change) {
                                        sample->record(change.time, decode(change.after) != current_button->getInvert());
                                    });
                        }
                        return decode(value) ? BUTTON_PRESSED : BUTTON_NOT_PRESSED;
                    };
                    switch (bat) {
                        case BAT_NONE: {
                            timing = device->button_timing(vKey);
                            break;
                        }
                        case BAT_NEGATIVE:
                        case BAT_POSITIVE:
                        case BAT_ANY: {
                            const auto threshold = current_button->getBatThreshold();
                            state = read_value([&](float value) {
                                if (bat == BAT_POSITIVE) {
                                    return value > (threshold > 0 ? std::clamp(threshold / 100.f, 0.01f, 0.99f) : 0.6f);
                                }
                                if (bat == BAT_NEGATIVE) {
                                    return value < (threshold > 0 ? std::clamp((100 - threshold) / 100.f, 0.01f, 0.99f) : 0.4f);
                                }
                                return value > 0.01f;
                            });
                            break;
                        }
                        case BAT_HS_UP:
                        case BAT_HS_UPRIGHT:
                        case BAT_HS_RIGHT:
                        case BAT_HS_DOWNRIGHT:
                        case BAT_HS_DOWN:
                        case BAT_HS_DOWNLEFT:
                        case BAT_HS_LEFT:
                        case BAT_HS_UPLEFT:
                        case BAT_HS_NEUTRAL: {
                            state = read_value([&](float value) {
                                ButtonAnalogType buffer[3];
                                Button::getHatSwitchValues(value, buffer);
                                return std::find(std::begin(buffer), std::end(buffer), bat) != std::end(buffer);
                            });
                            break;
                        }
                        default:
                            state = BUTTON_NOT_PRESSED;
                            break;
                    }
                    break;
                }
                case rawinput::MIDI: {
                    auto bat = current_button->getAnalogType();
                    auto midi = device->midiInfo;
                    switch (bat) {
                        case BAT_NONE: {
                            if (rawinput::get_midi_algorithm() == rawinput::MidiNoteAlgorithm::LEGACY) {
                                // spicetools legacy midi logic: use event log
                                //
                                // drums send NOTE_ON and NOTE_OFF in rapid succession, before game engine has a chance
                                // to poll for it - to address this, keep a counter (states_events array) and the last
                                // state (states array), incrementing the states_events on rising edges (NOTE_ON)
                                // and popping events off the queue every time it's checked.
                                //
                                // if the same drum pad is mapped to multiple buttons, multiple issues arise:
                                //  1. we run through this logic for each button, which consumes an event every time;
                                //     therefore, the first button may see the ON event, but subsequent mappings may
                                //     completely miss it as it already has been drained
                                //  2. it is impossible to implement velocity threshold with this logic since the
                                //     velocity is a per-note value that goes away as soon as NOTE_OFF is detected
                                if (vKey < midi->states_events.size()) {
                                    // check for event
                                    auto midi_event = midi->states_events[vKey];
                                    if (midi_event) {

                                        // choose state based on event
                                        state = (midi_event % 2) ? BUTTON_PRESSED : BUTTON_NOT_PRESSED;

                                        // update event
                                        if (!midi->states[vKey] || midi_event > 1) {
                                            midi->states_events[vKey]--;
                                        }
                                    } else {
                                        state = BUTTON_NOT_PRESSED;
                                    }
                                }
                            } else {
                                // spice2x midi logic (new!)
                                //
                                // for every MIDI NOTE ON message, latch the "on" for a certain time, even if NOTE
                                // OFF message is seen immediately afterwards.
                                //
                                // each ON event is held long enough for the game's input poll to see it (e.g., gitadora
                                // polls every 16ms or so, rawinput holds it for 20ms by default)
                                //
                                // this is much simpler and does not have the issues mentioned above for the legacy
                                // logic, however the downside is that there is a risk of coalescing rapid inputs into
                                // one.
                                //
                                // that being said:
                                //  * default value of 20ms should be reasonable; humans can't realistically hit the
                                //    same note faster than this; in fact it's likely to be a misfire
                                //  * we can tweak it per-game if needed to suit the game's polling period (in the
                                //    future)
                                //  * as a last resort the user can always override it via the option (MidiNoteSustain)
                                if (vKey < midi->v2_last_on_time.size()) {

                                    // take the velocity threshold from first button binding we encounter here
                                    // this hardware key may be mapped to multiple bindings, but the UI should keep them
                                    // the same value, as only one threshold value can be set per MIDI key
                                    // (otherwise it makes the sustain logic too complicated)
                                    const auto sw_threshold = current_button->getVelocityThreshold();
                                    if (0 < sw_threshold && !midi->v2_velocity_threshold_set_on_device[vKey]) {
                                        midi->v2_velocity_threshold_set_on_device[vKey] = true;
                                        midi->v2_velocity_threshold[vKey] = sw_threshold;
                                    }

                                    state = getMidiV2ButtonState(
                                                midi->v2_last_on_time[vKey],
                                                midi->v2_last_off_time[vKey]);

                                } else {
                                    state = BUTTON_NOT_PRESSED;
                                }
                            }
                            break;
                        }
                        case BAT_MIDI_CTRL_PRECISION: {
                            if (vKey < midi->controls_precision.size()) {
                                if (rawinput::get_midi_algorithm() == rawinput::MidiNoteAlgorithm::LEGACY) {
                                    state = midi->controls_precision[vKey] > 0 ? BUTTON_PRESSED : BUTTON_NOT_PRESSED;
                                } else {
                                    // not using getVelocityHelper here to avoid locking and other checks
                                    const auto v = device->midiInfo->controls_precision[vKey];
                                    // velocity threshold ranges from [0, 127], so do some math for double precision
                                    const auto threshold = (current_button->getVelocityThreshold() << 7u) | 0x7f;
                                    state = (threshold < v) ? BUTTON_PRESSED : BUTTON_NOT_PRESSED;
                                }
                            } else {
                                state = BUTTON_NOT_PRESSED;
                            }
                            break;
                        }
                        case BAT_MIDI_CTRL_SINGLE: {
                            if (vKey < midi->controls_single.size()) {
                                if (rawinput::get_midi_algorithm() == rawinput::MidiNoteAlgorithm::LEGACY) {
                                    state = midi->controls_single[vKey] > 0 ? BUTTON_PRESSED : BUTTON_NOT_PRESSED;
                                } else {
                                    // not using getVelocityHelper here to avoid locking and other checks
                                    const auto v = device->midiInfo->controls_single[vKey];
                                    state = (current_button->getVelocityThreshold() < v) ?
                                        BUTTON_PRESSED : BUTTON_NOT_PRESSED;
                                }
                            } else {
                                state = BUTTON_NOT_PRESSED;
                            }
                            break;
                        }
                        case BAT_MIDI_CTRL_ONOFF: {
                            if (vKey < midi->controls_onoff.size()) {
                                if (rawinput::get_midi_algorithm() == rawinput::MidiNoteAlgorithm::LEGACY) {
                                    state = midi->controls_onoff[vKey] ? BUTTON_PRESSED : BUTTON_NOT_PRESSED;
                                } else {
                                    state = getMidiV2ButtonState(
                                                midi->v2_controls_onoff_last_on_time[vKey],
                                                midi->v2_controls_onoff_last_off_time[vKey]);
                                }
                            } else {
                                state = BUTTON_NOT_PRESSED;
                            }
                            break;
                        }
                        case BAT_MIDI_PITCH_DOWN:
                            if (vKey < midi->pitch_bend.size()) {
                                state = midi->pitch_bend[vKey] < 0 ? BUTTON_PRESSED : BUTTON_NOT_PRESSED;
                            } else {
                                state = BUTTON_NOT_PRESSED;
                            }
                            break;
                        case BAT_MIDI_PITCH_UP:
                            if (vKey < midi->pitch_bend.size()) {
                                state = midi->pitch_bend[vKey] > 0 ? BUTTON_PRESSED : BUTTON_NOT_PRESSED;
                            } else {
                                state = BUTTON_NOT_PRESSED;
                            }
                            break;
                        default: {
                            state = BUTTON_NOT_PRESSED;
                            break;
                        }
                    }
                    break;
                }
                case rawinput::PIUIO_DEVICE: {
                    state = device->piuioDev->IsPressed(vKey) ? BUTTON_PRESSED : BUTTON_NOT_PRESSED;
                    break;
                }
                case rawinput::XINPUT_GAMEPAD: {
                    assert(reinterpret_cast<uintptr_t>(device->handle) < XUSER_MAX_COUNT);
                    const auto player = static_cast<uint8_t>(reinterpret_cast<uintptr_t>(device->handle));
                    state = manager->XINPUT_MGR->is_button_pressed(
                        player,
                        static_cast<xinput::XInputButtonEnum>(vKey)) ?
                        BUTTON_PRESSED : BUTTON_NOT_PRESSED;
                    break;
                }
                case rawinput::DESTROYED:
                    // device was unplugged. release the button instead of leaving
                    // state at getLastState(), which would latch a held button on
                    // forever (e.g. a MIDI note held while the device is removed)
                    state = BUTTON_NOT_PRESSED;
                    break;
                default:
                    break;
            }

            if (timing) {
                state = read_button(*current_button, *timing, sample, context);
            } else {
                current_button->setLastState(state);
            }
        } else {
            state = current_button->getLastState();
        }

        // invert
        if (current_button->getInvert()) {
            if (state == BUTTON_PRESSED) {
                state = BUTTON_NOT_PRESSED;
            } else {
                state = BUTTON_PRESSED;
            }
        }

        // early quit
        if (state == BUTTON_PRESSED) {
            return state;
        }

        // get next button
        button_count++;
        if (!alternatives || alternatives->empty() || button_count - 1 >= alternatives->size()) {
            return BUTTON_NOT_PRESSED;
        } else {
            current_button = &alternatives->at(button_count - 1);
        }
    }
}

Buttons::State Buttons::getState(rawinput::RawInputManager *manager, Button &button, bool check_alts) {
    return get_button_state(manager, button, check_alts, true);
}

Buttons::State Buttons::getState(rawinput::RawInputManager *manager, Button &button, const PollContext *context) {
    return get_button_state(manager, button, true, true, nullptr, context);
}

Buttons::State Buttons::getState(std::unique_ptr<rawinput::RawInputManager> &manager, Button &button,
        const PollContext *context) {
    if (!manager) {
        return button.getLastState();
    }
    return getState(manager.get(), button, context);
}

// alternatives are OR'd: only crossing between zero and one or more held bindings matters
static void merge_transitions(std::vector<Buttons::Transition> &events, int held) {
    std::sort(events.begin(), events.end(), [](const auto &a, const auto &b) {
        return a.time < b.time;
    });
    size_t written = 0;
    for (size_t i = 0; i < events.size();) {
        const double time = events[i].time;
        const bool before = held > 0;
        do {
            held += events[i].pressed ? 1 : -1;
            ++i;
        } while (i < events.size() && events[i].time == time);
        if (before != (held > 0)) {
            events[written++] = {time, held > 0};
        }
    }
    events.resize(written);
}

Buttons::State Buttons::poll(rawinput::RawInputManager *manager, Button &button, PollCursor &cursor,
        const PollContext *context) {
    auto &alternatives = button.getAlternatives();
    const size_t binding_count = 1 + alternatives.size();
    cursor.transitions.clear();
    const bool replay = context && context->previous_cutoff;
    if (cursor.bindings.size() != binding_count) {
        cursor.bindings.assign(binding_count, {});
    }

    // read every binding, even when a different binding is held
    bool pressed = false;
    int held = 0;
    for (size_t i = 0; i < cursor.bindings.size(); ++i) {
        auto &binding = i == 0 ? button : alternatives[i - 1];
        auto &previous = cursor.bindings[i];
        held += previous.pressed;
        PollSample sample {previous, cursor.transitions};
        const bool down = (replay || i == 0 || !button.override_enabled) &&
                get_button_state(manager, binding, false, true, &sample, context) == BUTTON_PRESSED;
        pressed |= down;

        const double now = replay ? context->cutoff :
                (sample.sampled_at != 0.0 ? sample.sampled_at : get_performance_seconds());
        sample.record(now, down);
        previous.sampled_at = now;
    }
    if (!cursor.transitions.empty()) {
        merge_transitions(cursor.transitions, held);
    }
    if (replay) {
        pressed = apply_overrides(button, *context, held > 0, pressed, cursor.transitions, &Transition::pressed);
    }
    return pressed ? BUTTON_PRESSED : BUTTON_NOT_PRESSED;
}

Buttons::State Buttons::getState(std::unique_ptr<rawinput::RawInputManager> &manager, Button &button, bool check_alts) {
    if (manager) {
        return getState(manager.get(), button, check_alts);
    } else {
        return button.getLastState();
    }
}

static float getVelocityHelper(rawinput::RawInputManager *manager, Button &button,
        const Buttons::PollContext *context) {

    // check override
    if (button.override_enabled) {
        return button.override_velocity;
    }

    // get button state
    const auto button_state = Buttons::get_button_state(manager, button, false, true, nullptr, context);

    // naive bindings report their digital state as full or zero velocity
    if (button.isNaive()) {
        return button_state == Buttons::BUTTON_PRESSED ? 1.f : 0.f;
    }

    // check if button isn't being pressed
    if (button_state != Buttons::BUTTON_PRESSED) {
        return 0.f;
    }

    // get device
    auto &devid = button.getDeviceIdentifier();
    auto device = manager->devices_get(devid, false);

    // return last velocity if device wasn't found
    if (!device) {
        return button.getLastVelocity();
    }

    // prepare
    float velocity = 1.f;
    auto vKey = button.getVKey();

    // lock device
    device->mutex->lock();

    // determine velocity based on device type
    if (device->type == rawinput::MIDI) {
        switch (button.getAnalogType()) {
            case ButtonAnalogType::BAT_MIDI_CTRL_PRECISION:
                if (vKey < device->midiInfo->controls_precision.size()) {
                    velocity = device->midiInfo->controls_precision[vKey] / 16383.f;
                } else {
                    velocity = 0.f;
                }
                break;

            case ButtonAnalogType::BAT_MIDI_CTRL_SINGLE:
                if (vKey < device->midiInfo->controls_single.size()) {
                    velocity = device->midiInfo->controls_single[vKey] / 127.f;
                } else {
                    velocity = 0.f;
                }
                break;

            case ButtonAnalogType::BAT_MIDI_CTRL_ONOFF:
                if (vKey < device->midiInfo->controls_onoff.size()) {
                    velocity = device->midiInfo->controls_onoff[vKey] ? 1.f : 0.f;
                } else {
                    velocity = 0.f;
                }
                break;

            case ButtonAnalogType::BAT_MIDI_PITCH_DOWN:
                if (vKey < device->midiInfo->pitch_bend.size()) {
                    velocity = device->midiInfo->pitch_bend[vKey] < 0 ? 1.f : 0.f;
                } else {
                    velocity = 0.f;
                }
                break;

            case ButtonAnalogType::BAT_MIDI_PITCH_UP:
                if (vKey < device->midiInfo->pitch_bend.size()) {
                    // pitch range is [-8192, 8191]
                    velocity = (device->midiInfo->pitch_bend[vKey]) > 0 ? 1.f : 0.f;
                } else {
                    velocity = 0.f;
                }
                break;

            case ButtonAnalogType::BAT_NONE:
            default:
                // velocity sensitive
                if (vKey < device->midiInfo->velocity.size()) {
                    velocity = (float) device->midiInfo->velocity[vKey] / 127.f;
                } else {
                    velocity = 0.f;
                }
                break;
        }

        // invert
        if (button.getInvert()) {
            velocity = 1.f - velocity;
        }
    }

    // unlock device
    device->mutex->unlock();

    // set last velocity
    button.setLastVelocity(velocity);

    // return determined velocity
    return velocity;
}

float GameAPI::Buttons::getVelocity(rawinput::RawInputManager *manager, Button &button,
        const PollContext *context) {

    // get button velocity
    auto velocity = getVelocityHelper(manager, button, context);

    // check alternatives
    for (auto &alternative : button.getAlternatives()) {
        auto alt_velocity = getVelocityHelper(manager, alternative, context);
        if (alt_velocity > velocity) {
            velocity = alt_velocity;
        }
    }

    // return highest velocity detected
    return velocity;
}

float Buttons::getVelocity(std::unique_ptr<rawinput::RawInputManager> &manager, Button &button,
        const PollContext *context) {
    if (manager) {
        return getVelocity(manager.get(), button, context);
    } else {
        return button.getLastVelocity();
    }
}

static float apply_hid_circular_multiplier(
        const rawinput::DeviceHIDInfo &hid, Analog &analog, float value) {
    const auto index = analog.getIndex();
    const auto multiplier = analog.getMultiplier();
    if (multiplier <= 1 || index >= hid.value_caps_list.size() ||
            index >= hid.value_states_raw.size()) {
        return analog.applyMultiplier(value);
    }

    const auto &caps = hid.value_caps_list[index];
    const int64_t raw = hid.value_states_raw[index];
    if (caps.LogicalMax <= caps.LogicalMin || raw < caps.LogicalMin || raw > caps.LogicalMax) {
        return analog.applyMultiplier(value);
    }

    // HID normalizes by max - min, but both endpoints are distinct encoder positions.
    // multiply before normalizing: at 2x on a 0..255 axis, position 128 should
    // wrap to 0 (256 % 256), not 1 (256 % 255).
    const auto positions = static_cast<int64_t>(caps.LogicalMax) - caps.LogicalMin + 1;
    const auto position = analog.getInvert() ? caps.LogicalMax - raw : raw - caps.LogicalMin;
    const auto scaled = (position * multiplier) % positions;

    // zero stays at zero, with one full step between the last position and the wrap
    return static_cast<float>(static_cast<double>(scaled) / positions);
}

// caller holds the device lock; replayed linear HID values use the same calibration as live reads
static float read_analog(rawinput::RawInputManager *manager, rawinput::Device *device, Analog &analog,
        std::optional<float> hid_value = std::nullopt) {
    using GameAPI::Analogs::AnalogType;
    float value = 0.5f;

    auto index = analog.getIndex();
    auto inverted = analog.getInvert();
    // get value from device
    switch (device->type) {
        case rawinput::MOUSE: {

            // check for focus
            if (rawinput::NAIVE_REQUIRE_FOCUS && !superexit::has_focus()) {
                value = analog.getLastState();
                break;
            }

            // get mouse position
            auto mouse = device->mouseInfo;
            long pos;
            switch (index) {
                case rawinput::MOUSEPOS_X:
                    pos = mouse->pos_x;
                    break;
                case rawinput::MOUSEPOS_Y:
                    pos = mouse->pos_y;
                    break;
                case rawinput::MOUSEPOS_WHEEL:
                    pos = mouse->pos_wheel;
                    break;
                default:
                    pos = 0;
                    break;
            }

            // apply sensitivity
            auto val = (int) roundf(pos * analog.getSensitivity());
            if (val < 0) {
                inverted = !inverted;
            }

            // modulo & normalize to [0.0, 1.0]
            if (index != rawinput::MOUSEPOS_WHEEL) {
                val = std::abs(val) % 257;
                value = val / 256.f;
            } else {
                val = std::abs(val) % 65;
                value = val / 64.f;
            }

            // invert
            if (inverted) {
                value = 1.f - value;
            }

            break;
        }
        case rawinput::HID: {

            // get value
            const auto &values = device->hidInfo->value_states;
            if (index < values.size()) {
                value = hid_value.value_or(values[index]);
                if (inverted) {
                    value = 1.f - value;
                }
            }

            // deadzone
            // do not apply deadzone to circular analogs since it doesn't make sense (except in relative mode)
            if (analog.isDeadzoneSet() &&
                (analog.getType() != AnalogType::Circular || analog.isRelativeMode())) {
                value = analog.applyDeadzone(value);
            }

            if (analog.getType() == AnalogType::Circular) {

                if (analog.isRelativeMode()) {
                    value = analog.getRelativeModeValue(value);

                } else {
                    // integer multiplier
                    value = apply_hid_circular_multiplier(*device->hidInfo, analog, value);

                    // smoothing/sensitivity
                    if (analog.getSmoothing() || analog.isSensitivitySet()) {
                        float rads = value * (float) M_TAU;

                        // smoothing
                        if (analog.getSmoothing()) {

                            // preserve direction
                            if (rads >= M_TAU) {
                                rads -= 0.0001f;
                            }

                            // calculate angle
                            rads = analog.getSmoothedValue(rads);
                        }

                        // sensitivity
                        if (analog.isSensitivitySet()) {
                            rads = analog.applyAngularSensitivity(rads);
                        }

                        // apply to value
                        value = rads * (float) M_1_TAU;
                    }
                }
            } else {
                // sensitivity
                if (analog.isSensitivitySet()) {
                    // adjust curve
                    // values < 1.f : less sensitive around neutral
                    // values > 1.f : more sensitive around neutral
                    float curve = analog.getSensitivity();
                    if (curve <= 0.f) {
                        curve = 0.01f;
                    }
                    curve = 1.f / curve;

                    if (analog.getType() == AnalogType::LinearCentered) {
                        // convert 0.0..1.0 to -1.0..+1.0
                        float signed_raw = (value - 0.5f) * 2.0f;
                        // apply curve
                        float sign = signed_raw < 0.0f ? -1.0f : 1.0f;
                        float magnitude = fabsf(signed_raw);
                        float curved = sign * powf(magnitude, curve);
                        // convert back to 0.0..1.0
                        value = curved * 0.5f + 0.5f;
                    } else {
                        value = powf(value, curve);
                    }

                    value = std::clamp(value, 0.f, 1.f);
                }

                // multiplier / divisor
                if (analog.getMultiplier() < -1) {
                    if (analog.getType() == AnalogType::LinearCentered) {
                        value = (value - 0.5f) / (-analog.getMultiplier()) + 0.5f;
                    } else {
                        value /= -analog.getMultiplier();
                    }

                    value = std::clamp(value, 0.f, 1.f);

                } else if (analog.getMultiplier() > 1) {
                    if (analog.getType() == AnalogType::LinearCentered) {
                        value = (value - 0.5f) * analog.getMultiplier() + 0.5f;
                    } else {
                        value *= analog.getMultiplier();
                    }

                    value = std::clamp(value, 0.f, 1.f);
                }
            }

            // delay
            if (!hid_value && analog.getDelayMs() > 0) {
                value = analog.getDelayedValue(value);
            }

            break;
        }
        case rawinput::MIDI: {

            // get sizes
            auto midi = device->midiInfo;
            auto prec_count = (int) midi->controls_precision.size();
            auto single_count = (int) midi->controls_single.size();
            auto onoff_count = (int) midi->controls_onoff.size();
            auto pitch_count = (int) midi->pitch_bend.size();

            // decide on value
            if (index < prec_count)
                value = midi->controls_precision[index] / 16383.f;
            else if (index < prec_count + single_count)
                value = midi->controls_single[index - prec_count] / 127.f;
            else if (index < prec_count + single_count + onoff_count)
                value = midi->controls_onoff[index - prec_count - single_count] ? 1.f : 0.f;
            else if (index < prec_count + single_count + onoff_count + pitch_count)
                value = (midi->pitch_bend[index - prec_count - single_count - onoff_count] + 0x2000) / 16383.f;

            // invert value
            if (inverted) {
                value = 1.f - value;
            }

            // deadzone
            if (analog.isDeadzoneSet()) {
                value = analog.applyDeadzone(value);
            }
            break;
        }
        case rawinput::XINPUT_GAMEPAD: {
            assert(reinterpret_cast<uintptr_t>(device->handle) < XUSER_MAX_COUNT);
            const auto player = static_cast<uint8_t>(reinterpret_cast<uintptr_t>(device->handle));
            value = manager->XINPUT_MGR->get_analog_state(
                player,
                static_cast<xinput::XInputAnalogEnum>(index));
            // invert value
            if (inverted) {
                value = 1.f - value;
            }
            break;
        }
        default:
            break;
    }

    return value;
}

std::vector<Analog> GameAPI::Analogs::getAnalogs(const std::string &game_name) {
    return Config::getInstance().getAnalogs(game_name);
}

std::vector<Analog> GameAPI::Analogs::sortAnalogs(
        const std::vector<Analog> &analogs,
        const std::vector<std::string> &analog_names)
{
    std::vector<Analog> sorted;

    bool analog_found;
    for (auto &name : analog_names) {
        analog_found = false;

        for (auto &analog : analogs) {
            if (name == analog.getName()) {
                analog_found = true;
                sorted.push_back(analog);
                break;
            }
        }

        if (!analog_found) {
            sorted.emplace_back(name);
        }
    }

    return sorted;
}

static std::vector<Analog> sortAnalogsWithTypeInternal(
    std::vector<Analog> &analogs,
    const std::initializer_list<GameAPI::Analogs::AnalogWithType> list) {

    std::vector<Analog> sorted;

    bool analog_found;
    for (auto &a : list) {
        analog_found = false;

        for (auto &analog : analogs) {
            if (a.name == analog.getName()) {
                analog_found = true;
                analog.setType(a.type);
                sorted.push_back(analog);
                break;
            }
        }

        if (!analog_found) {
            sorted.emplace_back(a.name, a.type);
        }
    }

    return sorted;
}

void GameAPI::Analogs::sortAnalogsWithType(
    std::vector<Analog> *analogs,
    const std::initializer_list<AnalogWithType> list) {

    if (analogs) {
        *analogs = sortAnalogsWithTypeInternal(*analogs, list);
    }
}

static float analog_state(rawinput::RawInputManager *manager, Analog &analog,
        Analogs::PollCursor *cursor = nullptr, const Buttons::PollContext *context = nullptr) {
    auto device = manager->devices_get(analog.getDeviceIdentifier(), false);
    if (!device) {
        return analog.getLastState();
    }
    std::lock_guard lock(*device->mutex);
    std::optional<float> raw;
    const auto index = analog.getIndex();
    if (cursor && context && device->type == rawinput::HID &&
            analog.getType() == Analogs::AnalogType::LinearCentered && index < device->hidInfo->value_states.size()) {
        // shift the replay window instead of feeding old samples into the live delay queue
        const double delay = analog.getDelayMs() / 1000.0;
        const double previous = *context->previous_cutoff;
        raw = device->hidInfo->track_value(index).read(device->hidInfo->value_states[index],
                previous == 0.0 ? 0.0 : previous - delay, context->cutoff - delay,
                [&](const auto &change) {
                    cursor->samples.push_back({change.time + delay, read_analog(manager, device, analog, change.after)});
                });
    }
    const auto value = read_analog(manager, device, analog, raw);
    analog.setLastState(value);
    return value;
}

float GameAPI::Analogs::poll(rawinput::RawInputManager *manager, Analog &analog, PollCursor &cursor,
        const Buttons::PollContext &context) {
    cursor.samples.clear();
    if (!context.previous_cutoff) {
        return getState(manager, analog);
    }
    const auto previous = cursor.physical;
    cursor.physical = manager && analog.hasBinding() ?
            analog_state(manager, analog, &cursor, &context) : 0.5f;
    return apply_overrides(analog, context, previous, cursor.physical, cursor.samples, &PollCursor::Sample::value);
}

float GameAPI::Analogs::getState(rawinput::RawInputManager *manager, Analog &analog) {
    if (!manager) {
        return analog.getLastState();
    }
    return analog.override_enabled ? analog.override_state : analog_state(manager, analog);
}

float Analogs::getState(std::unique_ptr<rawinput::RawInputManager> &manager, Analog &analog) {
    return getState(manager.get(), analog);
}

std::vector<Light> GameAPI::Lights::getLights(const std::string &game_name) {
    return Config::getInstance().getLights(game_name);
}

std::vector<Light> GameAPI::Lights::sortLights(
        const std::vector<Light> &lights,
        const std::vector<std::string> &light_names)
{
    std::vector<Light> sorted;

    bool light_found;
    for (auto &name : light_names) {
        light_found = false;

        for (auto &light : lights) {
            if (name == light.getName()) {
                light_found = true;
                sorted.push_back(light);
                break;
            }
        }

        if (!light_found) {
            sorted.emplace_back(name);
        }
    }

    return sorted;
}

static std::vector<Light> sortLightsWithCategoryInternal(
    const std::vector<Light> &lights,
    const std::initializer_list<GameAPI::Lights::LightAndCategory> list)
{
    std::vector<Light> sorted;

    bool light_found;
    for (auto &name : list) {
        light_found = false;

        for (auto &light : lights) {
            if (name.light_name == light.getName()) {
                light_found = true;
                Light light_new = light;
                light_new.setCategory(name.category_name);
                sorted.push_back(light_new);
                break;
            }
        }

        if (!light_found) {
            sorted.emplace_back(name.light_name, name.category_name);
        }
    }

    return sorted;
}

void GameAPI::Lights::sortLightsWithCategory(
    std::vector<Light> *lights,
    const std::initializer_list<LightAndCategory> list) {

    if (lights) {
        *lights = sortLightsWithCategoryInternal(*lights, list);
    }
}


void GameAPI::Lights::writeLight(rawinput::RawInputManager *manager, rawinput::Device *device, int index, float value) {

    // check device
    if (!device) {
        return;
    }

    // clamp to range [0,1]
    value = CLAMP(value, 0.f, 1.f);

    // lock device
    device->mutex->lock();

    // enable output
    device->output_enabled = true;

    // check type
    switch (device->type) {
        case rawinput::HID: {
            auto hid = device->hidInfo;

            // find in buttons
            bool button_found = false;
            for (auto &button_states : hid->button_output_states) {
                if ((size_t) index < button_states.size()) {
                    auto new_state = value > 0.5f;
                    if (button_states[index] != new_state) {
                        button_states[index] = new_state;
                        device->output_pending = true;
                    }
                    button_found = true;
                    break;
                } else
                    index -= button_states.size();
            }

            // find in values
            if (!button_found) {
                auto &value_states = hid->value_output_states;
                if ((size_t) index < value_states.size()) {
                    auto cur_state = &value_states[index];
                    if (*cur_state != value) {
                        *cur_state = value;
                        device->output_pending = true;
                    }
                }
            }

            break;
        }
        case rawinput::SEXTET_OUTPUT: {
            if (index < rawinput::SextetDevice::LIGHT_COUNT) {
                device->sextetInfo->light_state[index] = value > 0;
                device->sextetInfo->push_light_state();
                device->output_pending = true;
            } else {
                log_warning("api", "invalid sextet light index: {}", index);
            }
            break;
        }
        case rawinput::PIUIO_DEVICE: {
            if (index < rawinput::PIUIO::PIUIO_MAX_NUM_OF_LIGHTS) {
                device->piuioDev->SetLight(index, value > 0);
                device->output_pending = true;
            } else {
                log_warning("api", "invalid piuio light index: {}", index);
            }
            break;
        }
        case rawinput::SMX_STAGE: {
            if (index < rawinput::SmxStageDevice::TOTAL_LIGHT_COUNT) {
                device->smxstageInfo->SetLightByIndex(index, static_cast<uint8_t>(value*255.f));
                device->output_pending = true;
            } else {
                log_warning("api", "invalid smx stage light index: {}", index);
            }
            break;
        }
        case rawinput::SMX_DEDICAB: {
            if (index < rawinput::SmxDedicabDevice::LIGHTS_COUNT) {
                device->smxdedicabInfo->SetLightByIndex(index, static_cast<uint8_t>(value * 255.f));
                device->output_pending = true;
            } else {
                log_warning("api", "invalid SMX dedicab light index: {}", index);
            }
            break;
        }
        case rawinput::XINPUT_GAMEPAD: {
            assert(reinterpret_cast<uintptr_t>(device->handle) < XUSER_MAX_COUNT);
            const auto player = static_cast<uint8_t>(reinterpret_cast<uintptr_t>(device->handle));
            if (index < static_cast<int>(xinput::XInputOutputEnum::COUNT)) {
                manager->XINPUT_MGR->set_output_state(
                    player, static_cast<xinput::XInputOutputEnum>(index), value);
                // no need to set output_pending; xinput output handled immediately
            } else {
                log_warning("api", "invalid xinput light index: {}", index);
            }
            break;
        }
        default:
            break;
    }

    // unlock device
    device->mutex->unlock();
}

void GameAPI::Lights::writeLight(rawinput::RawInputManager *manager, Light &light, float value) {

    // clamp to range [0,1]
    value = CLAMP(value, 0.f, 1.f);

    // write to last state
    light.last_state = value;

    // get device
    auto &devid = light.getDeviceIdentifier();
    auto device = manager->devices_get(devid, false);

    // check device
    if (device) {

        // write state
        if (light.override_enabled) {
            writeLight(manager, device, light.getIndex(), light.override_state);
        } else {
            writeLight(manager, device, light.getIndex(), value);
        }
    }

    // alternatives
    for (auto &alternative : light.getAlternatives()) {
        if (light.override_enabled) {
            alternative.override_enabled = true;
            alternative.override_state = light.override_state;
            writeLight(manager, alternative, light.override_state);
        } else {
            alternative.override_enabled = false;
            writeLight(manager, alternative, value);
        }
    }
}

void Lights::writeLight(std::unique_ptr<rawinput::RawInputManager> &manager, Light &light, float value) {
    if (manager) {
        writeLight(manager.get(), light, value);
    }
}

float GameAPI::Lights::readLight(rawinput::Device *device, int index) {
    float ret = 0.f;

    // lock device
    device->mutex->lock();

    // check type
    switch (device->type) {
        case rawinput::HID: {
            auto hid = device->hidInfo;

            // find in buttons
            bool button_found = false;
            for (auto &button_states : hid->button_output_states) {
                if ((size_t) index < button_states.size()) {
                    ret = button_states[index] ? 1.f : 0.f;
                    button_found = true;
                    break;
                } else
                    index -= button_states.size();
            }

            // find in values
            if (!button_found) {
                auto value_states = &hid->value_output_states;
                if ((size_t) index < value_states->size()) {
                    ret = (*value_states)[index];
                }
            }

            break;
        }
        default:
            break;
    }

    // unlock device
    device->mutex->unlock();

    // return result
    return ret;
}

float GameAPI::Lights::readLight(rawinput::RawInputManager *manager, Light &light) {

    // check override
    if (light.override_enabled) {
        return light.override_state;
    }

    // just return last state since that reflects the last value being written
    return light.last_state;
}

float Lights::readLight(std::unique_ptr<rawinput::RawInputManager> &manager, Light &light) {
    if (manager) {
        return readLight(manager.get(), light);
    } else {

        // check override
        if (light.override_enabled) {
            return light.override_state;
        }

        // just return last state since that reflects the last value being written
        return light.last_state;
    }
}

std::unique_ptr<launcher::Options> GameAPI::Options::getOptions(const std::string &gameName) {
    return Config::getInstance().getOptions(gameName);
}

static Buttons::State getMidiV2ButtonState(float on, float off) {
    if (on == 0.0) {
        return Buttons::State::BUTTON_NOT_PRESSED;
    } else if (off < on) {
        // if OFF was not observed strictly after ON, we can confidently say that the note
        // remains ON; in case of a tie (rarely in v2, all the time in v2_drum), prefer to keep note
        // off since that's better than a note stuck on
        return Buttons::State::BUTTON_PRESSED;
    } else {
        // otherwise, this is an ON-OFF sequence
        // check for time the most recent ON message
        //
        // if recent, consider the button to be on - even if there were OFF messages following it
        // this is needed to detect things like MIDI drums which send a quick ON-OFF sequence
        // between the game's polling period
        const auto now = get_performance_milliseconds();
        if ((now - on) < (double)rawinput::MIDI_NOTE_SUSTAIN) {
            return Buttons::State::BUTTON_PRESSED;
        } else {
            return Buttons::State::BUTTON_NOT_PRESSED;
        }
    }
}