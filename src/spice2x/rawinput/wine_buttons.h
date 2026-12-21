#pragma once

// Wine's winexinput driver exposes a ten-button IG gamepad to Raw Input while
// its sibling XI interface carries the full button report. Read only the extra
// buttons (11+) from the paired XI interface, keeping the IG device name, axes,
// and first ten bindings intact.
#include <bitset>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <windows.h>

namespace rawinput {
    struct DeviceHIDInfo;

    class WineButtons {
    public:
        // Spice reserves zero-based vkey 0xff for an unbound button.
        static constexpr unsigned standard = 10;
        static constexpr unsigned limit = 255;
        using State = std::bitset<limit>;
        using PublishCallback = std::function<void(const State &)>;

        WineButtons() = default;
        WineButtons(const WineButtons &) = delete;
        WineButtons &operator=(const WineButtons &) = delete;
        ~WineButtons();

        static std::shared_ptr<WineButtons> open(const std::string &gamepad);
        static void extend(DeviceHIDInfo &hid, unsigned total);
        static bool update(DeviceHIDInfo &hid, const State &state, double now);

        unsigned count() const { return total; }
        void start(PublishCallback publish);

    private:
        bool connect(const char *path);
        void read(PublishCallback publish);

        HANDLE input = INVALID_HANDLE_VALUE;
        HANDLE stop = nullptr;
        HANDLE ready = nullptr;
        void *descriptor = nullptr;
        unsigned total = 0;
        unsigned char report_id = 0;
        std::vector<char> report;
        std::vector<unsigned short> usages;
        std::thread worker;
    };
}
