#pragma once

#include <algorithm>
#include <memory>
#include <string>
#include <vector>
#include <windows.h>
#include "option.h"

#include "button.h"
#include "analog.h"
#include "light.h"
#include "util/time.h"

namespace launcher {
    struct Options;
}
namespace rawinput {
    class RawInputManager;
    struct Device;
}

class Game;
class Option;

namespace GameAPI {
    // sample button histories, axes and hats at the same point in time
    struct PollGroup {
        double cutoff = 0.0;
        double previous = 0.0;
        double value_time = 0.0;

        void begin(double time) {
            previous = cutoff;
            cutoff = time;
            value_time = time;
        }

        // caller holds the device mutex
        float hid_value(const rawinput::Device *device, unsigned short index);
    };

    namespace Buttons {
        /**
         * Parses the config and returns the buttons set by the user.
         *
         * @param a std::string containing the game name OR a pointer to a Game
         * @return a vector pointer containing pointers of Button's set by the user
         */
        std::vector<Button> getButtons(const std::string &game_name);
        std::vector<Button> getButtons(Game *);

        /**
         * Sorts Buttons by their name
         *
         * @param a pointer to a vector pointer of Button pointers that will be sorted by the order of a vector pointer of strings
         *        OR a parameter pack of std::string... can be used.
         * @return void
         */
        std::vector<Button> sortButtons(
                const std::vector<Button> &buttons,
                const std::vector<std::string> &button_names,
                const std::vector<unsigned short> *vkey_defaults = nullptr);

        template<typename T>
        void sortButtons(std::vector<Button> *buttons, T t) {
            const std::vector<std::string> names { t };

            if (buttons) {
                *buttons = GameAPI::Buttons::sortButtons(*buttons, names);
            }
        }

        template<typename T, typename... Rest>
        void sortButtons(std::vector<Button> *buttons, T t, Rest... rest) {
            const std::vector<std::string> names { t, rest... };

            if (buttons) {
                *buttons = GameAPI::Buttons::sortButtons(*buttons, names);
            }
        }

        // create once per gameplay report. Overrides and untimed bindings stay live.
        struct PollContext {
            const double cutoff = get_performance_seconds();
            PollGroup *group = nullptr;
        };

        // omit the context for live reads (e.g. service buttons and API queries)
        State getState(rawinput::RawInputManager *manager, Button &button,
                const PollContext *context = nullptr);
        State getState(std::unique_ptr<rawinput::RawInputManager> &manager, Button &button,
                const PollContext *context = nullptr);
        State getState(rawinput::RawInputManager *manager, Button &button, bool check_alts);
        State getState(std::unique_ptr<rawinput::RawInputManager> &manager, Button &button, bool check_alts);

        using Transition = rawinput::ButtonTiming::Edge;

        // keep one cursor per logical button per consumer; reset it when rebinding
        struct PollCursor {
            struct Binding {
                double sampled_at = 0.0;
                bool pressed = false;
            };
            std::vector<Binding> bindings;
            std::vector<Transition> transitions;
            // live-only bindings need sampling on input events to preserve short taps
            bool needs_live_updates = false;
        };

        // return the current state and list changes since the last poll in time order.
        // the first poll leaves cursor.transitions empty. Alternatives count as one button.
        // mouse, keyboard and HID buttons retain up to 32 debounced transitions per binding.
        // timestamps use performance-clock seconds; other inputs use the poll time.
        State poll(rawinput::RawInputManager *manager, Button &button, PollCursor &cursor,
                const PollContext *context = nullptr);

        /**
         * Returns the current velocity of a button.
         * When not pressed, the returned velocity is 0.
         * When pressed, the velocity can be anywhere in the range [0, 1]
         * @return velocity in the range [0, 1]
         */
        float getVelocity(rawinput::RawInputManager *manager, Button &button,
                const PollContext *context = nullptr);
        float getVelocity(std::unique_ptr<rawinput::RawInputManager> &manager, Button &button,
                const PollContext *context = nullptr);
    }

    namespace Analogs {
        std::vector<Analog> getAnalogs(const std::string &game_name);

        std::vector<Analog> sortAnalogs(
                const std::vector<Analog> &analogs,
                const std::vector<std::string> &analog_names);

        struct AnalogWithType {
            const std::string name;
            const AnalogType type;

            AnalogWithType(std::string name, AnalogType type) :
                name(std::move(name)), type(type) {}
        };

        void sortAnalogsWithType(std::vector<Analog> *analogs, const std::initializer_list<AnalogWithType> list);

        template<typename T, typename... Rest>
        void sortAnalogs(std::vector<Analog> *analogs, T t, Rest... rest) {
            const std::vector<std::string> analog_names { t, rest... };

            if (analogs) {
                *analogs = GameAPI::Analogs::sortAnalogs(*analogs, analog_names);
            }
        }

        float getState(rawinput::RawInputManager *manager, rawinput::Device *device, Analog &analog,
                PollGroup *group = nullptr);
        float getState(rawinput::RawInputManager *manager, Analog &analog, PollGroup *group = nullptr);
        float getState(std::unique_ptr<rawinput::RawInputManager> &manager, Analog &analog, PollGroup *group = nullptr);

        template<unsigned int Positions>
        unsigned int getCircularPosition(
                std::unique_ptr<rawinput::RawInputManager> &manager, Analog &analog) {
            static_assert(Positions > 0);
            // use equal-width bins, keeping an exact 1.0 in the last bin
            const float value = getState(manager, analog);
            return static_cast<unsigned int>(std::clamp(value * Positions, 0.f, Positions - 1.f));
        }
    }

    namespace Lights {

        std::vector<Light> getLights(const std::string &game_name);

        std::vector<Light> sortLights(
                const std::vector<Light> &lights,
                const std::vector<std::string> &light_names);

        template<typename T, typename... Rest>
        void sortLights(std::vector<Light> *lights, T t, Rest... rest) {
            const std::vector<std::string> light_names { t, rest... };

            if (lights) {
                *lights = GameAPI::Lights::sortLights(*lights, light_names);
            }
        }

        struct LightAndCategory {
            const std::string category_name;
            const std::string light_name;

            LightAndCategory(std::string category_name, std::string light_name) :
                category_name(std::move(category_name)), light_name(std::move(light_name))  {}
        };

        void sortLightsWithCategory(std::vector<Light> *lights, const std::initializer_list<LightAndCategory> list);

        void writeLight(rawinput::RawInputManager *manager, rawinput::Device *device, int index, float value);
        void writeLight(rawinput::RawInputManager *manager, Light &light, float value);
        void writeLight(std::unique_ptr<rawinput::RawInputManager> &manager, Light &light, float value);

        float readLight(rawinput::Device *device, int index);
        float readLight(rawinput::RawInputManager *manager, Light &light);
        float readLight(std::unique_ptr<rawinput::RawInputManager> &manager, Light &light);
    }

    namespace Options {
        std::unique_ptr<launcher::Options> getOptions(const std::string &game_name);
    }
}
