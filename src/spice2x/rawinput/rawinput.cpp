#include "rawinput.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdarg>
#include <cstring>
#include <iterator>
#include <map>
#include <optional>
#include <span>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include <objbase.h>
#include <setupapi.h>

#include "util/logging.h"
#include "external/robin_hood.h"
#include "util/sysutils.h"
#include "util/time.h"
#include "util/utils.h"

#include "piuio.h"
#include "touch.h"
#include "wine_buttons.h"
#include "acio/mdxf/mdxf_poll.h"

extern "C" {
#include "external/usbhidusage/usb-hid-usage.h"
}

namespace rawinput {

    // settings
    bool NOLEGACY = false;
    uint8_t HID_LIGHT_BRIGHTNESS = 100; // 100%
    bool ENABLE_SMX_STAGE = false;
    bool ENABLE_SMX_DEDICAB = false;
    int TOUCHSCREEN_RANGE_X = 0;
    int TOUCHSCREEN_RANGE_Y = 0;
    bool DUMP_HID_DEVICES_TO_LOG = false;
    bool NAIVE_REQUIRE_FOCUS = true;
    bool RAWINPUT_REQUIRE_FOCUS = false;

    // set this to something slightly longer than 16.67ms (60Hz) so that I/O can pick it up
    // this may need to be adjusted for each game in the future if there is a game that polls less
    // often than 60Hz
    uint32_t MIDI_NOTE_SUSTAIN = 20;

    // the price we pay for making spice overlay consume from raw input
    // making focus detection a nightmare
    bool OS_WINDOW_ACTIVE = false;

    // Wine merges the input of all keyboards into one raw input device, and does the same for
    // mice. both have a fixed handle, but Wine reports the path of whichever HID device it lists
    // first, which can be a game controller that also has a keyboard interface
    struct WineSharedDevice {
        uintptr_t handle;
        const char *guid_suffix;
        const char *name;
        const char *desc;
    };

    static constexpr std::array<WineSharedDevice, 2> WINE_SHARED_DEVICES {{
        {
            1,
            "#{378DE44C-56EF-11D1-BC8C-00A0C91405DD}",
            R"(\\?\WINE_MOUSE)",
            "WINE Mouse",
        },
        {
            2,
            "#{884B96C3-56EF-11D1-BC8C-00A0C91405DD}",
            R"(\\?\WINE_KEYBOARD)",
            "WINE Keyboard",
        },
    }};

    // finds the shared device that a keyboard or mouse path belongs to; always null on Windows
    static const WineSharedDevice *wine_shared_device(const std::string &device_name) {
        if (!sysutils::is_wine()) {
            return nullptr;
        }
        for (const auto &shared : WINE_SHARED_DEVICES) {
            if (_stricmp(device_name.c_str(), shared.name) == 0) {
                return &shared;
            }
            const auto guid_length = strlen(shared.guid_suffix);
            if (device_name.length() > guid_length &&
                _stricmp(device_name.c_str() + device_name.length() - guid_length, shared.guid_suffix) == 0) {
                return &shared;
            }
        }
        return nullptr;
    }

    // Wine changes the case of parts of the path in the raw input device list, but not in hotplug
    // notifications
    static bool hotplug_name_matches(const std::string &hotplug_name, const std::string &device_name) {
        return hotplug_name == device_name ||
            (sysutils::is_wine() && _stricmp(hotplug_name.c_str(), device_name.c_str()) == 0);
    }

    static USAGE hid_value_usage(const HIDP_VALUE_CAPS &caps) {
        return caps.IsRange ? caps.Range.UsageMin : caps.NotRange.Usage;
    }

    static std::vector<std::string> hid_axis_labels(const std::vector<std::string> &names) {
        // keep usage names intact for touch parsing; number duplicates only for display.
        auto labels = names;
        for (size_t i = 0; i < names.size(); i++) {
            if (std::count(names.begin(), names.end(), names[i]) > 1) {
                labels[i] = fmt::format("{} ({})", names[i], i + 1);
            }
        }
        return labels;
    }

    // read one packet for the given handle, and return it
    // the next read on this thread overwrites it
    static RAWINPUT *read_raw_input(HRAWINPUT handle) {
        constexpr UINT read_error = static_cast<UINT>(-1);

        // start with one RAWINPUT and keep the buffer between calls
        thread_local std::vector<RAWINPUT> buffer(1);
        const auto capacity_bytes = buffer.size() * sizeof(RAWINPUT);

        // read directly into the buffer without querying the packet size first
        UINT buffer_bytes = static_cast<UINT>(capacity_bytes);
        auto bytes = GetRawInputData(
                handle,
                RID_INPUT,
                buffer.data(),
                &buffer_bytes,
                sizeof(RAWINPUTHEADER));

        // on failure, query the packet size to see if we need to expand the buffer
        if (bytes == read_error) {
            const auto original_error = GetLastError();

            // query again with a null buffer to get the required size
            UINT required_bytes = 0;
            const auto result = GetRawInputData(
                    handle,
                    RID_INPUT,
                    nullptr,
                    &required_bytes,
                    sizeof(RAWINPUTHEADER));

            if (result != 0) {
                log_warning("rawinput", "failed to query raw input size: {}", GetLastError());
                return nullptr;
            }

            // report the original error if the buffer was already large enough
            if (required_bytes <= capacity_bytes) {
                log_warning("rawinput", "failed to read raw input: {}", original_error);
                return nullptr;
            }

            // convert bytes to RAWINPUT elements, rounding up for partial elements
            const auto element_count = 1 + (required_bytes - 1) / sizeof(RAWINPUT);
            buffer.resize(element_count);

            // retry the same packet once, now with larger buffer
            bytes = GetRawInputData(
                        handle,
                        RID_INPUT,
                        buffer.data(),
                        &required_bytes,
                        sizeof(RAWINPUTHEADER));

            if (bytes == read_error) {
                log_warning("rawinput", "failed to read raw input after resize: {}", GetLastError());
                return nullptr;
            }
        }

        // reject incomplete headers and packets whose size disagrees with the header
        if (bytes < sizeof(RAWINPUTHEADER) || bytes != buffer.front().header.dwSize) {
            log_warning("rawinput", "unexpected raw input packet size: {}", bytes);
            return nullptr;
        }

        return buffer.data();
    }

    static void update_hid_buttons(Device &device, PCHAR report, ULONG length, double input_time) {
        auto &hid = *device.hidInfo;
        const auto report_id = static_cast<UCHAR>(report[0]);
        auto &usages = hid.button_input_usages;
        for (const auto &group : hid.button_input_groups) {
            // skip other reports so their held buttons stay pressed
            if (group.report_id != report_id) {
                continue;
            }

            // read the group's active usages; leave button states unchanged on failure
            ULONG usage_count = static_cast<ULONG>(usages.size());
            const auto status = HidP_GetUsages(HidP_Input, group.usage_page, group.link_collection,
                    usages.data(), &usage_count, hid.preparsed_data.get(), report, length);
            if (status != HIDP_STATUS_SUCCESS) {
                continue;
            }

            const auto active_usages = std::span(usages).first(usage_count);
            for (const auto index : group.cap_indices) {
                const auto &range = hid.button_caps_list[index].Range;
                auto &report_states = hid.button_report_states[index];
                auto &button_states = hid.button_states[index];
                auto &timing = hid.button_timing[index];

                // map active usages to this capability's button range
                std::fill(report_states.begin(), report_states.end(), 0);
                for (const auto usage : active_usages) {
                    if (range.UsageMin <= usage && usage <= range.UsageMax) {
                        report_states[usage - range.UsageMin] = 1;
                    }
                }

                // record only transitions, including releases on an empty usage list
                for (size_t i = 0; i < report_states.size(); i++) {
                    const bool pressed = report_states[i] != 0;
                    if (pressed != button_states[i]) {
                        device.updated = true;
                        button_states[i] = pressed;
                        timing[i].update(pressed, input_time);
                    }
                }
            }
        }
    }

    static bool has_indexed_hid_value(const HIDP_VALUE_CAPS &caps) {
        // GetData does not return usage value arrays.
        return caps.IsRange || caps.ReportCount == 1;
    }

    // a successful but empty report must not trigger the parser-error fallback.
    using IndexedHIDValues = std::optional<std::span<const HIDP_DATA>>;

    static IndexedHIDValues read_hid_indexed_values(
            Device &device, PCHAR report, ULONG report_length) {
        auto &hid = *device.hidInfo;
        auto &values = hid.value_report_data;
        if (values.empty()) {
            return std::nullopt;
        }

        // read all indexed fields into the device's reusable buffer.
        ULONG count = static_cast<ULONG>(values.size());
        const auto status = HidP_GetData(HidP_Input, values.data(), &count,
            hid.preparsed_data.get(), report, report_length);
        if (status == HIDP_STATUS_SUCCESS) {
            return std::span<const HIDP_DATA>(values.data(), count);
        }

        // warn once per device, not once per input report.
        if (!hid.value_report_error_logged) {
            log_warning("rawinput", "device {}: indexed HID read failed ({:#x}); "
                "using usage lookup for unambiguous axes",
                device.name, static_cast<ULONG>(status));
            hid.value_report_error_logged = true;
        }
        return std::nullopt;
    }

    static bool hid_usage_lookup_is_unique(const DeviceHIDInfo &hid, const HIDP_VALUE_CAPS &caps) {
        const USAGE usage = hid_value_usage(caps);
        for (const auto &other : hid.value_caps_list) {
            // only another field on the same report and usage page can conflict.
            if (&other == &caps || other.ReportID != caps.ReportID ||
                    other.UsagePage != caps.UsagePage) {
                continue;
            }

            // collection zero searches all collections; a nonzero collection restricts the lookup.
            if (caps.LinkCollection != 0 && other.LinkCollection != caps.LinkCollection) {
                continue;
            }

            // a single usage or any member of a usage range can match the requested axis.
            if (other.IsRange) {
                if (other.Range.UsageMin <= usage && usage <= other.Range.UsageMax) {
                    return false;
                }
            } else if (other.NotRange.Usage == usage) {
                return false;
            }
        }
        return true;
    }

    static std::optional<ULONG> read_hid_value(const DeviceHIDInfo &hid,
            const HIDP_VALUE_CAPS &caps, IndexedHIDValues indexed_values,
            PCHAR report, ULONG report_length) {
        // leave axes from other reports untouched.
        if (report_length == 0 || caps.ReportID != static_cast<UCHAR>(report[0])) {
            return std::nullopt;
        }

        // the data index distinguishes axes even when their usages are identical.
        const bool indexed = has_indexed_hid_value(caps);
        if (indexed && indexed_values) {
            const USHORT index = caps.IsRange ? caps.Range.DataIndexMin : caps.NotRange.DataIndex;
            const auto entry = std::find_if(indexed_values->begin(), indexed_values->end(),
                [index](const HIDP_DATA &item) { return item.DataIndex == index; });
            if (entry != indexed_values->end()) {
                return entry->RawValue;
            }

            // wine may omit a range from GetData while reporting its public ReportCount as one.
            if (!caps.IsRange) {
                return std::nullopt;
            }
        }

        // never substitute another axis when falling back from an indexed read.
        if (indexed && !hid_usage_lookup_is_unique(hid, caps)) {
            return std::nullopt;
        }

        // preserve the legacy usage read for arrays and unambiguous fallback values.
        ULONG value = 0;
        if (HidP_GetUsageValue(HidP_Input, caps.UsagePage, caps.LinkCollection, hid_value_usage(caps),
                &value, hid.preparsed_data.get(), report, report_length) != HIDP_STATUS_SUCCESS) {
            return std::nullopt;
        }
        return value;
    }
}

// serialize replacement with input and output users, matching teardown lock order
void rawinput::RawInputManager::replace_device_slot(Device &existing, Device &replacement) {
    if (existing.mutex == nullptr || existing.mutex_out == nullptr) {
        log_fatal("rawinput", "existing device slot has no mutexes");
    }
    if (replacement.mutex != nullptr || replacement.mutex_out != nullptr) {
        log_fatal("rawinput", "replacement device already has mutexes");
    }
    std::lock_guard<std::mutex> lock_out(*existing.mutex_out);
    std::lock_guard<std::mutex> lock(*existing.mutex);

    // copy every field except the stable mutex pointers: snapshot users may be blocked
    // on those exact locks without devices_mutex, so rewriting the pointers could send a
    // waiter to a different mutex. when adding a field, add it here too (see device.h)
    existing.id = replacement.id;
    existing.name = std::move(replacement.name);
    existing.desc = std::move(replacement.desc);
    existing.handle = replacement.handle;
    existing.type = replacement.type;
    existing.info = replacement.info;
    existing.updated = replacement.updated;
    existing.output_pending = replacement.output_pending;
    existing.output_enabled = replacement.output_enabled;
    existing.mouseInfo = replacement.mouseInfo;
    existing.keyboardInfo = replacement.keyboardInfo;
    existing.hidInfo = replacement.hidInfo;
    existing.midiInfo = replacement.midiInfo;
    existing.sextetInfo = replacement.sextetInfo;
    existing.piuioDev = replacement.piuioDev;
    existing.smxstageInfo = replacement.smxstageInfo;
    existing.smxdedicabInfo = replacement.smxdedicabInfo;
    existing.input_time = replacement.input_time;
    existing.input_hz = replacement.input_hz;
    existing.input_hz_max = replacement.input_hz_max;
}

rawinput::RawInputManager::RawInputManager() {

    XINPUT_MGR = std::make_unique<xinput::XInputManager>();

    // create input window and load in devices
    this->input_hwnd_create();
    this->devices_reload();

    // start flushing thread
    this->output_start();
    this->flush_start();

    // now create the hotplug manager on that window
    this->hotplug = new HotplugManager(this, this->input_hwnd);
}

rawinput::RawInputManager::~RawInputManager() {
    this->stop();

    log_info("rawinput", "destructor done");
}

void rawinput::RawInputManager::stop() {
    if (this->hotplug) {

        // remove hotplug
        delete this->hotplug;
        this->hotplug = nullptr;
    }

    // wait for any in-flight async MIDI scan before tearing down devices
    this->midi_scan_join();

    // unregister device messages
    this->devices_unregister();

    // stop threads
    this->flush_stop();
    this->output_stop();

    // destruct all devices and input window
    this->devices_destruct();
    this->input_hwnd_destroy();

    XINPUT_MGR.reset();
}

void rawinput::RawInputManager::input_hwnd_create() {

    // register window class
    this->input_hwnd_class.cbSize = sizeof(WNDCLASSEX);
    this->input_hwnd_class.hInstance = GetModuleHandle(nullptr);
    this->input_hwnd_class.lpfnWndProc = rawinput::RawInputManager::input_wnd_proc;
    this->input_hwnd_class.lpszClassName = "SpiceTools Input";
    if (!RegisterClassEx(&this->input_hwnd_class)) {
        log_warning("rawinput", "could not register input class");
        return;
    }

    // create input thread
    this->input_thread = new std::thread([this]() {

        // increase priority
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);

        // create window
        this->input_hwnd = CreateWindowExA(
                0,
                this->input_hwnd_class.lpszClassName,
                "SpiceTools Input",
                0, 0, 0, 0, 0,
                nullptr,
                nullptr,
                this->input_hwnd_class.hInstance,
                this
        );

        // window loop
        MSG msg;
        while (GetMessage(&msg, this->input_hwnd, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }

        DestroyWindow(this->input_hwnd);
        this->input_hwnd = nullptr;
    });

    // wait for window creation being done
    while (!this->input_hwnd) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

void rawinput::RawInputManager::input_hwnd_destroy() {
    if (this->input_hwnd) {

        // post close and join
        PostMessage(this->input_hwnd, WM_CLOSE, 0, 0);
    }

    if (this->input_thread) {
        this->input_thread->join();

        // delete thread
        delete this->input_thread;
        this->input_thread = nullptr;
    }

    // unregister the window class
    UnregisterClass(this->input_hwnd_class.lpszClassName, this->input_hwnd_class.hInstance);
}

void rawinput::RawInputManager::devices_reload() {
    std::lock_guard<std::recursive_mutex> lock(this->devices_mutex);
    this->devices_destruct();
    log_info("rawinput", "reloading devices...");

    // scan for devices
    this->devices_scan_rawinput();

    // MIDI enumeration can block for ~10s while the Windows MIDI subsystem starts
    // up, so run it off the init path instead of gating startup on it. it locks
    // devices_mutex only for the list mutation, so it is safe to run concurrently
    this->midi_scan_start();

    this->devices_scan_piuio();

    if (ENABLE_SMX_STAGE) {
        this->devices_scan_smxstage();
    }

    if (ENABLE_SMX_DEDICAB) {
        this->devices_scan_smxdedicab();
    }

    this->devices_scan_xinput();

    // check for LIT Board
    sextet_register("COM54", "LIT Board", false);

    // register devices
    this->devices_register();
}

void rawinput::RawInputManager::devices_scan_rawinput(const std::string &device_name) {
    std::lock_guard<std::recursive_mutex> lock(this->devices_mutex);
    log_misc("rawinput", "scan rawinput devices...");

    // get number of devices
    UINT device_no = 0;
    if (GetRawInputDeviceList(nullptr, &device_no, sizeof(RAWINPUTDEVICELIST)) == (UINT)-1) {
        log_warning("rawinput", "failed to count raw input devices: {}", GetLastError());
        return;
    }
    if (!device_no) {
        return;
    }

    // a hotplug between calls can change the required capacity or the number returned
    std::vector<RAWINPUTDEVICELIST> device_list;
    for (;;) {
        device_list.resize(device_no);
        const auto count = GetRawInputDeviceList(
                device_list.data(), &device_no, sizeof(RAWINPUTDEVICELIST));
        if (count != (UINT)-1) {
            device_list.resize(count);
            break;
        }
        const auto error = GetLastError();
        if (error != ERROR_INSUFFICIENT_BUFFER) {
            log_warning("rawinput", "failed to enumerate raw input devices: {}", error);
            return;
        }
    }

    // hotplug gives us an interface path rather than a RawInput handle, so find its
    // matching entry; an empty path means this is a full device scan
    for (auto &device : device_list) {
        if (device_name.length() == 0) {
            devices_scan_rawinput(&device, false);
        } else if (hotplug_name_matches(device_name, rawinput_get_device_name(device.hDevice))) {
            log_info("rawinput", "scanning device: {}", device_name);
            devices_scan_rawinput(&device, true);
        }
    }
}

void rawinput::RawInputManager::devices_scan_rawinput(RAWINPUTDEVICELIST *device, bool log) {
    std::lock_guard<std::recursive_mutex> lock(this->devices_mutex);

    // get device name
    std::string device_name = rawinput_get_device_name(device->hDevice);
    if (device_name.empty()) {
        return;
    }

    log_misc("rawinput", "found rawinput device: {}", device_name);

    // extract information out of name
    auto device_info = rawinput::RawInputManager::get_device_info(device_name);

    // get device information
    RID_DEVICE_INFO rawinput_device_info {};
    rawinput_device_info.cbSize = sizeof(RID_DEVICE_INFO);
    UINT device_info_size = rawinput_device_info.cbSize;
    if (GetRawInputDeviceInfo(device->hDevice, RIDI_DEVICEINFO, &rawinput_device_info, &device_info_size) == (UINT) -1) {
        return;
    }

    // check for duplicate handle
    size_t unique_id = devices.size() + 1;
    size_t i = 0;
    for (const auto &existing : this->devices) {
        if (existing.name == device_name) {
            unique_id = i;
            break;
        }
        i++;
    }

    // build device
    Device new_device {};
    new_device.id = unique_id;
    new_device.handle = device->hDevice;
    new_device.name = device_name;
    new_device.info = device_info;
    new_device.input_time = get_performance_seconds();
    switch (device->dwType) {
        case RIM_TYPEMOUSE:
            new_device.desc = rawinput_get_device_description(device_info, device_name);
            new_device.type = MOUSE;
            new_device.mouseInfo = new DeviceMouseInfo();
            break;
        case RIM_TYPEKEYBOARD:
            new_device.desc = rawinput_get_device_description(device_info, device_name);
            new_device.type = KEYBOARD;
            new_device.keyboardInfo = new DeviceKeyboardInfo();
            break;
        case RIM_TYPEHID: {
            new_device.type = HID;
            HIDDriver hid_driver = HIDDriver::Default;
            HIDD_ATTRIBUTES hid_attributes {};

            // get preparsed information
            UINT preparsed_size = 0;
            if (GetRawInputDeviceInfo(
                    device->hDevice,
                    RIDI_PREPARSEDDATA,
                    nullptr,
                    &preparsed_size) == (UINT) -1)
            {
                return;
            }
            if (!preparsed_size) {
                return;
            }

            // allocate buffer
            auto preparsed_data = util::make_unique_plain<_HIDP_PREPARSED_DATA>(preparsed_size);

            if (GetRawInputDeviceInfo(
                    device->hDevice,
                    RIDI_PREPARSEDDATA,
                    preparsed_data.get(),
                    &preparsed_size) == (UINT) -1)
            {
                return;
            }

            // get caps
            _HIDP_CAPS caps {};
            if (HidP_GetCaps(preparsed_data.get(), &caps) != HIDP_STATUS_SUCCESS) {
                return;
            }

            // skip vendor-specific devices
            //
            // In the case of the Corsair Vengeance K70 RGB, the get device manufacturer and product
            // string functions take 5 seconds each, which really delays the boot when it has three
            // vendor-specific devices. Luckily, those three vendor-specific devices have the usage page
            // appropriately set. This took Felix an hour to narrow down.
            auto hid_vid = rawinput_device_info.hid.dwVendorId;
            auto hid_pid = rawinput_device_info.hid.dwProductId;
            if ((caps.UsagePage >> 8) == 0xFF
            && !(hid_vid == 0xBEEF && hid_pid == 0x5730)) // allow Minimaid
            {
                if (DUMP_HID_DEVICES_TO_LOG) {
                    log_misc("rawinput", "skipping vendor-specific device, vid/pid 0x{:04x}:0x{:04x}", hid_vid, hid_pid);
                }
                return;
            }

            // get usage description
            std::string usage_name;
            {
                auto *usage_name_str = usb_hid_get_usage_text(caps.UsagePage, caps.Usage);
                if (usage_name_str) {
                    usage_name = usage_name_str;
                    free(usage_name_str);
                } else {
                    usage_name = fmt::format("Unknown (0x{:04x}:0x{:04x})", caps.UsagePage, caps.Usage);
                }
            }

            // get better device description
            HANDLE hid_handle = CreateFile(
                    device_name.c_str(), GENERIC_READ | GENERIC_WRITE,
                    FILE_SHARE_READ | FILE_SHARE_WRITE,
                    nullptr,
                    OPEN_EXISTING,
                    0, nullptr);
            if (hid_handle != INVALID_HANDLE_VALUE) {

                // check manufacturer string
                std::string man_ws;
                wchar_t man_str_buffer[256] {};
                if (HidD_GetManufacturerString(hid_handle, man_str_buffer, sizeof(man_str_buffer))) {
                    man_ws = wchar_to_u8(man_str_buffer);
                }

                // get product string
                std::string prod_ws;
                wchar_t prod_str_buffer[256] {};
                if (HidD_GetProductString(hid_handle, prod_str_buffer, sizeof(prod_str_buffer))) {
                    prod_ws = wchar_to_u8(prod_str_buffer);
                }

                // build desc string
                std::string desc_ws;
                if (string_begins_with(prod_ws, man_ws)) {
                    desc_ws = prod_ws;
                } else {
                    desc_ws = man_ws;
                    if (!man_ws.empty() && !prod_ws.empty()) {
                        desc_ws += " ";
                    }
                    desc_ws += prod_ws;
                }
                new_device.desc = desc_ws;

                // get attributes
                if (!HidD_GetAttributes(hid_handle, &hid_attributes)) {
                    log_warning("rawinput", "failed to get HID device attributes for {}", device_name);
                }
            }
            // For Bluetooth LE HID devices (e.g., newer Xbox controllers) HidD_GetProductString
            // and HidD_GetManufacturerString will return blank strings.
            // https://docs.microsoft.com/en-us/answers/questions/401236/hidd-getproductstring-with-ble-hid-device.html
            if (new_device.desc.empty()) {
                new_device.desc = rawinput_get_device_description(device_info, device_name);
            }

            // get button caps
            USHORT button_cap_length = caps.NumberInputButtonCaps;
            std::vector<HIDP_BUTTON_CAPS> button_cap_data(static_cast<size_t>(button_cap_length));
            if (button_cap_length > 0) {
                if (HidP_GetButtonCaps(HidP_Input, button_cap_data.data(), &button_cap_length,
                        preparsed_data.get()) != HIDP_STATUS_SUCCESS)
                {
                    return;
                }
            }
            std::vector<HIDP_BUTTON_CAPS> button_caps_list;
            std::vector<std::string> button_caps_names;
            std::vector<std::vector<bool>> button_states;
            std::vector<std::vector<ButtonTiming>> button_timing;
            std::vector<std::vector<uint8_t>> button_report_states;
            std::vector<HIDButtonInputGroup> button_input_groups;
            size_t input_button_count = 0;
            std::map<std::tuple<UCHAR, USAGE, USHORT>, size_t> button_input_group_indices;
            for (int button_cap_num = 0; button_cap_num < button_cap_length; button_cap_num++) {
                auto &button_caps = button_cap_data[button_cap_num];

                // fill out range fields so we don't have to care later on
                if (!button_caps.IsRange) {
                    button_caps.Range.UsageMin = button_caps.NotRange.Usage;
                    button_caps.Range.UsageMax = button_caps.NotRange.Usage;
                    button_caps.Range.DataIndexMin = button_caps.NotRange.DataIndex;
                    button_caps.Range.DataIndexMax = button_caps.NotRange.DataIndex;
                    button_caps.Range.DesignatorMin = button_caps.NotRange.DesignatorIndex;
                    button_caps.Range.DesignatorMax = button_caps.NotRange.DesignatorIndex;
                    button_caps.Range.StringMin = button_caps.NotRange.StringIndex;
                    button_caps.Range.StringMax = button_caps.NotRange.StringIndex;
                }

                int button_count = button_caps.Range.UsageMax - button_caps.Range.UsageMin + 1;

                // ignore bad ranges reported by bad devices
                if (button_count <= 0 || button_count >= 0xffff) {
                    log_warning("rawinput", "skipping bad button cap range for device {}, range [{}, {}]",
                        device_name,
                        button_caps.Range.UsageMin,
                        button_caps.Range.UsageMax);
                    continue;
                }

                // fill vectors
                const size_t cap_index = button_caps_list.size();
                button_caps_list.emplace_back(button_caps);
                button_states.emplace_back(std::vector<bool>(static_cast<unsigned int>(button_count), false));
                button_timing.emplace_back(static_cast<size_t>(button_count));
                button_report_states.emplace_back(static_cast<size_t>(button_count), 0);

                const auto group_key = std::make_tuple(
                        button_caps.ReportID,
                        button_caps.UsagePage,
                        button_caps.LinkCollection);

                auto [group_it, inserted] = button_input_group_indices.try_emplace(
                        group_key,
                        button_input_groups.size());
                if (inserted) {
                    button_input_groups.emplace_back(HIDButtonInputGroup {
                        .report_id = button_caps.ReportID,
                        .usage_page = button_caps.UsagePage,
                        .link_collection = button_caps.LinkCollection,
                        .cap_indices = {},
                    });
                }
                auto &input_group = button_input_groups[group_it->second];
                input_group.cap_indices.push_back(cap_index);
                input_button_count += button_count;

                // names
                for (USAGE usg = button_caps.Range.UsageMin; usg <= button_caps.Range.UsageMax; usg++) {
                    const char *name = usb_hid_get_usage_text(button_caps.UsagePage, usg);
                    button_caps_names.emplace_back(name ? name : "Button Control");
                    free((void *) name);
                }
            }

            // get button output caps
            USHORT button_output_cap_length = caps.NumberOutputButtonCaps;
            std::vector<HIDP_BUTTON_CAPS> button_output_cap_data(static_cast<size_t>(button_output_cap_length));
            if (button_output_cap_length > 0) {
                if (HidP_GetButtonCaps(HidP_Output, button_output_cap_data.data(), &button_output_cap_length,
                         preparsed_data.get()) != HIDP_STATUS_SUCCESS)
                {
                    return;
                }
            }
            std::vector<HIDP_BUTTON_CAPS> button_output_caps_list;
            std::vector<std::string> button_output_caps_names;
            std::vector<std::vector<bool>> button_output_states;
            for (int button_cap_num = 0; button_cap_num < button_output_cap_length; button_cap_num++) {
                auto &button_caps = button_output_cap_data[button_cap_num];

                // fill out range fields so we don't have to care later on
                if (!button_caps.IsRange) {
                    button_caps.Range.UsageMin = button_caps.NotRange.Usage;
                    button_caps.Range.UsageMax = button_caps.NotRange.Usage;
                    button_caps.Range.DataIndexMin = button_caps.NotRange.DataIndex;
                    button_caps.Range.DataIndexMax = button_caps.NotRange.DataIndex;
                    button_caps.Range.DesignatorMin = button_caps.NotRange.DesignatorIndex;
                    button_caps.Range.DesignatorMax = button_caps.NotRange.DesignatorIndex;
                    button_caps.Range.StringMin = button_caps.NotRange.StringIndex;
                    button_caps.Range.StringMax = button_caps.NotRange.StringIndex;
                }

                int button_count = button_caps.Range.UsageMax - button_caps.Range.UsageMin + 1;

                // ignore bad ranges reported by bad devices
                if (button_count <= 0 || button_count >= 0xffff) {
                    log_warning("rawinput", "skipping bad button output cap range for device {}, range [{}, {}]",
                        device_name,
                        button_caps.Range.UsageMin,
                        button_caps.Range.UsageMax);
                    continue;
                }

                // fill vectors
                button_output_caps_list.emplace_back(button_caps);
                button_output_states.emplace_back(std::vector<bool>(button_count, false));

                // names
                for (USAGE usg = button_caps.Range.UsageMin; usg <= button_caps.Range.UsageMax; usg++) {

                    // check for custom name
                    wchar_t custom_name[256]{};
                    bool custom_name_set = false;
                    if (hid_handle != INVALID_HANDLE_VALUE) {

                        // get string index
                        ULONG string_index = 0;
                        if (button_caps.IsStringRange && button_caps.Range.StringMin != 0) {
                            string_index = button_caps.Range.StringMin + static_cast<ULONG>(button_output_caps_names.size());
                        }
                        else if (!button_caps.IsStringRange && button_caps.NotRange.StringIndex != 0) {
                            string_index = button_caps.NotRange.StringIndex;
                        }

                        // lookup string
                        if (string_index > 0 && HidD_GetIndexedString(
                            hid_handle,
                            string_index,
                            reinterpret_cast<void*>(custom_name),
                            sizeof(custom_name)))
                        {
                            custom_name_set = true;
                        }
                    }

                    // check if custom name is set
                    if (custom_name_set) {

                        // use custom name
                        button_output_caps_names.push_back(ws2s(std::wstring(custom_name)));

                    } else {

                        // lookup generic name
                        const char* name = usb_hid_get_usage_text(button_caps.UsagePage, usg);
                        button_output_caps_names.emplace_back(name ? name : "Button Control");
                        free((void*)name);
                    }
                }
            }

            /*
             * PacDrive LED driver board ("Ultimarc LED Controller")
             * It's HID descriptor is trash so we need to fix that
             */
            if (hid_attributes.VendorID == 0xD209 && (hid_attributes.ProductID & 0xFFF8) == 0x1500) {
                hid_driver = HIDDriver::PacDrive;

                // clear
                button_output_caps_list.clear();
                button_output_caps_names.clear();
                button_output_states.clear();

                // fake the output LEDs
                for (int i = 0; i < 16; i++) {

                    // create generic indicator caps
                    HIDP_BUTTON_CAPS fakeCaps {};
                    fakeCaps.Range.UsageMin = 0x4B;
                    fakeCaps.Range.UsageMax = 0x4B;

                    // add content to lists
                    button_output_caps_list.push_back(fakeCaps);
                    button_output_caps_names.push_back("LED " + to_string(i + 1));
                    button_output_states.emplace_back(std::vector<bool>(1, false));
                }
            }

            // get value caps
            USHORT value_cap_length = caps.NumberInputValueCaps;
            std::vector<HIDP_VALUE_CAPS> value_cap_data(value_cap_length);
            if (value_cap_length > 0) {
                if (HidP_GetValueCaps(HidP_Input, value_cap_data.data(), &value_cap_length,
                        preparsed_data.get()) != HIDP_STATUS_SUCCESS) {
                    return;
                }
            }
            std::vector<HIDP_VALUE_CAPS> value_caps_list;
            std::vector<std::string> value_caps_names;
            std::vector<float> value_states(value_cap_length, 0.5f);
            std::vector<LONG> value_states_raw(value_cap_length, 0);
            std::vector<float> bind_value_states(value_cap_length, 0.5f);
            
            // erratum for incorrect min/max reported by DJ DAO IIDX controller in HID-light mode
            // (2012 version with updateable firmware)
            bool is_dao_iidx =
                (hid_attributes.VendorID == 0x1CCF &&
                hid_attributes.ProductID == 0x8048 &&
                new_device.desc == "MY-POWER CO.,LTD. PS3Controller");

            for (int value_cap_num = 0; value_cap_num < value_cap_length; value_cap_num++) {
                auto &value_caps = value_cap_data[value_cap_num];
                const USAGE usage = hid_value_usage(value_caps);

                if (is_dao_iidx && value_caps.BitSize == 8) { 
                    log_info("rawinput", "Override analog range for device {}. Replacing [{}, {}] with [{}, {}]",
                        new_device.name,
                        value_caps.LogicalMin, value_caps.LogicalMax,
                        0, 255);
                    value_caps.LogicalMin = 0;
                    value_caps.LogicalMax = 255;
                }

                // fix up invalid max values (seen on xbox controllers where max is 0xffffffff despite being 16-bit)
                if (value_caps.LogicalMin == 0 && value_caps.BitSize > 0 && value_caps.BitSize < 32) {
                    const uint32_t field_max = (1u << value_caps.BitSize) - 1u;
                    const uint32_t logical_max = static_cast<uint32_t>(value_caps.LogicalMax);

                    if (logical_max > field_max) {
                        log_info(
                            "rawinput",
                            "device {}: value cap {} LogicalMax exceeds bit width, fixing it up: {} -> {}",
                            new_device.name,
                            value_cap_num,
                            value_caps.LogicalMax,
                            field_max
                        );

                        value_caps.LogicalMax = static_cast<LONG>(field_max);
                    }
                }

                // fix up hat switch to initially report as neutral position
                if (value_caps.UsagePage == 0x1 && usage == 0x39) {
                    value_states[value_cap_num] = -1.f;
                }

                // add to list
                value_caps_list.emplace_back(value_caps);

                // names
                const char *name = usb_hid_get_usage_text(value_caps.UsagePage, usage);
                value_caps_names.emplace_back(name ? name : "Analog Control");
                free((void *) name);
            }

            // get value output caps
            USHORT value_output_cap_length = caps.NumberOutputValueCaps;
            std::vector<HIDP_VALUE_CAPS> value_output_cap_data(static_cast<size_t>(value_output_cap_length));
            if (value_output_cap_length > 0) {
                if (HidP_GetValueCaps(HidP_Output, value_output_cap_data.data(), &value_output_cap_length,
                        preparsed_data.get()) != HIDP_STATUS_SUCCESS) {
                    return;
                }
            }
            std::vector<HIDP_VALUE_CAPS> value_output_caps_list;
            std::vector<std::string> value_output_caps_names;
            std::vector<float> value_output_states;
            for (size_t value_cap_num = 0; value_cap_num < value_output_cap_length; value_cap_num++) {
                auto &value_caps = value_output_cap_data[value_cap_num];

                // fix min and max values
                if (value_caps.BitSize > 0 && value_caps.BitSize <= sizeof(value_caps.LogicalMin) * 8) {
                    auto shift_size = sizeof(value_caps.LogicalMin) * 8 - value_caps.BitSize + 1;
                    auto mask = ((uint64_t) 1 << value_caps.BitSize) - 1;
                    value_caps.LogicalMin &= mask;
                    value_caps.LogicalMin <<= shift_size;
                    value_caps.LogicalMin >>= shift_size;
                    value_caps.LogicalMax &= mask;
                }

                // check if this is a range cap
                if (value_caps.IsRange) {

                    // add a cap for each value for range caps
                    auto usage_min = value_caps.Range.UsageMin;
                    auto usage_max = value_caps.Range.UsageMax;
                    for (auto usage = usage_min; usage <= usage_max; usage++) {

                        // add to list
                        value_caps.NotRange.Usage = usage;
                        value_output_caps_list.push_back(value_caps);
                        value_output_states.push_back(0.f);

                        // check for custom name
                        wchar_t custom_name[256] {};
                        bool custom_name_set = false;
                        if (hid_handle != INVALID_HANDLE_VALUE) {

                            // get string index
                            ULONG string_index = 0;
                            if (value_caps.IsStringRange && value_caps.Range.StringMin != 0) {
                                string_index = value_caps.Range.StringMin
                                        + static_cast<ULONG>(value_output_caps_list.size()) - 1;
                            } else if (!value_caps.IsStringRange && value_caps.NotRange.StringIndex != 0) {
                                string_index = value_caps.NotRange.StringIndex;
                            }

                            // lookup string
                            if (string_index > 0 && HidD_GetIndexedString(
                                    hid_handle,
                                    string_index,
                                    reinterpret_cast<void *>(custom_name),
                                    sizeof(custom_name))) {
                                custom_name_set = true;
                            }
                        }

                        // check if custom name is set
                        if (custom_name_set) {

                            // use custom name
                            value_output_caps_names.push_back(ws2s(std::wstring(custom_name)));

                        } else {

                            // lookup generic name
                            const char *name = usb_hid_get_usage_text(value_caps.UsagePage, usage);
                            value_output_caps_names.emplace_back(name ? name : "Value Output");
                            free((void *) name);
                        }
                    }
                } else {

                    // add to list
                    value_output_caps_list.emplace_back(value_caps);
                    value_output_states.push_back(0.f);

                    // check for custom name
                    wchar_t custom_name[256] {};
                    bool custom_name_set = false;
                    if (hid_handle != INVALID_HANDLE_VALUE) {

                        // get string index
                        ULONG string_index = 0;
                        if (!value_caps.IsStringRange && value_caps.NotRange.StringIndex != 0) {
                            string_index = value_caps.NotRange.StringIndex;
                        }

                        // lookup string
                        if (string_index > 0 && HidD_GetIndexedString(
                                hid_handle,
                                string_index,
                                reinterpret_cast<void *>(custom_name),
                                sizeof(custom_name))) {
                            custom_name_set = true;
                        }
                    }

                    // check if custom name is set
                    if (custom_name_set) {

                        // use custom name
                        value_output_caps_names.push_back(ws2s(std::wstring(custom_name)));

                    } else {

                        // lookup generic name
                        const char *name = usb_hid_get_usage_text(value_caps.UsagePage, value_caps.NotRange.Usage);
                        value_output_caps_names.emplace_back(name ? name : "Value Output");
                        free((void *) name);
                    }
                }
            }

            // generate HID info
            new_device.hidInfo = new DeviceHIDInfo();
            new_device.hidInfo->handle = hid_handle;
            new_device.hidInfo->caps = caps;
            new_device.hidInfo->attributes = hid_attributes;
            new_device.hidInfo->driver = hid_driver;
            new_device.hidInfo->usage_name = std::move(usage_name);
            new_device.hidInfo->preparsed_data = std::move(preparsed_data);
            new_device.hidInfo->preparsed_size = preparsed_size;
            new_device.hidInfo->button_caps_list = std::move(button_caps_list);
            new_device.hidInfo->button_caps_names = std::move(button_caps_names);
            new_device.hidInfo->button_output_caps_list = std::move(button_output_caps_list);
            new_device.hidInfo->button_output_caps_names = std::move(button_output_caps_names);
            new_device.hidInfo->value_caps_list = std::move(value_caps_list);
            new_device.hidInfo->value_caps_labels = hid_axis_labels(value_caps_names);
            new_device.hidInfo->value_caps_names = std::move(value_caps_names);
            new_device.hidInfo->value_output_caps_list = std::move(value_output_caps_list);
            new_device.hidInfo->value_output_caps_names = std::move(value_output_caps_names);
            new_device.hidInfo->button_states = std::move(button_states);
            new_device.hidInfo->button_timing = std::move(button_timing);
            new_device.hidInfo->button_report_states = std::move(button_report_states);
            new_device.hidInfo->button_output_states = std::move(button_output_states);
            new_device.hidInfo->button_input_groups = std::move(button_input_groups);
            new_device.hidInfo->output_report.resize(caps.OutputReportByteLength);
            size_t max_button_output_count = 0;
            for (const auto &button_output_state : new_device.hidInfo->button_output_states) {
                if (button_output_state.size() > max_button_output_count) {
                    max_button_output_count = button_output_state.size();
                }
            }
            new_device.hidInfo->button_output_usages.reserve(max_button_output_count);
            new_device.hidInfo->button_output_usages_off.reserve(max_button_output_count);
            new_device.hidInfo->value_states = std::move(value_states);
            new_device.hidInfo->value_states_raw = std::move(value_states_raw);
            new_device.hidInfo->value_output_states = std::move(value_output_states);
            new_device.hidInfo->bind_value_states = std::move(bind_value_states);

            auto &hid = *new_device.hidInfo;

            // collection zero includes nested buttons, so share a device-wide usage buffer
            if (!hid.button_input_groups.empty()) {
                const auto max_usages = HidP_MaxUsageListLength(HidP_Input, 0, hid.preparsed_data.get());
                if (max_usages == 0) {
                    log_warning("rawinput", "using button count for HID usage capacity: {}", device_name);
                }
                hid.button_input_usages.resize(std::max<size_t>(max_usages, input_button_count));
            }

            // size the scratch buffer once for devices with indexed input values.
            if (std::any_of(hid.value_caps_list.begin(), hid.value_caps_list.end(),
                    has_indexed_hid_value)) {
                hid.value_report_data.resize(HidP_MaxDataListLength(HidP_Input, hid.preparsed_data.get()));
                if (hid.value_report_data.empty()) {
                    log_warning("rawinput", "device {}: no HID report data for scalar values",
                        new_device.name);
                }
            }

            // under Wine, winexinput truncates IG gamepads to 10 buttons while
            // exposing the remaining buttons on a sibling XI HID interface
            if (caps.UsagePage == 1 && caps.Usage == 5 && hid.button_states.size() == 1 &&
                    hid.button_states.front().size() == WineButtons::standard) {
                hid.wine_buttons = WineButtons::open(device_name);
                if (hid.wine_buttons) {
                    WineButtons::extend(hid, hid.wine_buttons->count());
                }
            }

            // check for touch screen
            if (rawinput::touch::is_touchscreen(&new_device)) {
                rawinput::touch::enable(&new_device);
            }

            break;
        }
        default:
            return;
    }

    auto start_wine_buttons = [this](Device &slot) {
        if (!slot.hidInfo || !slot.hidInfo->wine_buttons) {
            return;
        }
        auto publish = [this, handle = slot.handle](const WineButtons::State &buttons) {
            // devices_destruct removes the handle before joining the reader thread.
            auto acquired = this->rawinput_handles.acquire(handle);
            auto *dev = acquired.device;
            if (dev && dev->hidInfo && dev->hidInfo->wine_buttons &&
                    WineButtons::update(*dev->hidInfo, buttons, get_performance_seconds())) {
                dev->updated = true;
            }
        };
        try {
            slot.hidInfo->wine_buttons->start(publish);
            log_info("rawinput", "{}: enabled Wine joystick buttons 11-{}",
                    slot.desc, slot.hidInfo->wine_buttons->count());
        } catch (const std::system_error &err) {
            log_warning("rawinput", "failed to start Wine joystick reader: {}", err.what());
        }
    };

    // overwrite device with the same handle
    for (auto &prev_device : this->devices) {
        if (prev_device.name == new_device.name) {
            log_info("rawinput", "overwriting existing device: {} / {}", new_device.desc, new_device.name);

            // carry over old device ID
            new_device.id = prev_device.id;

            // destruct and replace the slot in place under its locks
            this->devices_destruct(&prev_device);
            replace_device_slot(prev_device, new_device);
            this->rawinput_handles.add(&prev_device);
            start_wine_buttons(prev_device);

            // notify change
            for (auto &cb : this->callback_change) {
                cb.f(cb.data, &prev_device);
            }

            return;
        }
    }

    // add device to list
    new_device.mutex = new std::mutex();
    new_device.mutex_out = new std::mutex();
    auto &added_device = this->devices.emplace_back(new_device);
    this->rawinput_handles.add(&added_device);
    start_wine_buttons(added_device);
    if (log) {
        log_info("rawinput", "added device: {} / {}", added_device.desc, added_device.name);
    }

    // notify add
    for (auto &cb : this->callback_add) {
        cb.f(cb.data, &added_device);
    }
}

void rawinput::RawInputManager::devices_scan_piuio() {
    log_misc("rawinput", "scan PIUIO devices...");

    std::lock_guard<std::recursive_mutex> lock(this->devices_mutex);

    // add device to vector first so pointer is valid
    auto *new_piuio_device = new Device();
    new_piuio_device->id = this->devices.size() + 1;
    new_piuio_device->type = PIUIO_DEVICE;
    new_piuio_device->name = "piuio";
    new_piuio_device->desc = "PIUIO";
    new_piuio_device->piuioDev = nullptr;
    new_piuio_device->mutex = new std::mutex();
    new_piuio_device->mutex_out = new std::mutex();

    // try to initialize
    auto &device = this->devices.emplace_back(*new_piuio_device);
    auto piuioDev = new PIUIO(&device);
    if (piuioDev->Init()) {

        // successful initialization
        device.piuioDev = piuioDev;

        // notify add
        for (auto &cb : this->callback_add) {
            cb.f(cb.data, &device);
        }
    } else {

        // remove device since connection failed
        this->devices.pop_back();
    }
}

void rawinput::RawInputManager::devices_scan_smxstage() {
    log_misc("rawinput", "scan SMX Stage devices...");

    std::lock_guard<std::recursive_mutex> lock(this->devices_mutex);

    auto *new_smxstage_device = new Device();
    new_smxstage_device->id = this->devices.size() + 1;
    new_smxstage_device->type = SMX_STAGE;
    new_smxstage_device->name = "smxstage";
    new_smxstage_device->desc = "SMX Stage";
    new_smxstage_device->smxstageInfo = nullptr;
    new_smxstage_device->mutex = new std::mutex();
    new_smxstage_device->mutex_out = new std::mutex();

    auto &device = this->devices.emplace_back(*new_smxstage_device);
    auto smxstageInfo = new SmxStageDevice();
    if (smxstageInfo->Initialize()) {
        device.smxstageInfo = smxstageInfo;

        // notify add
        for (auto &cb : this->callback_add) {
            cb.f(cb.data, &device);
        }
    } else {
        // remove device since connection failed
        this->devices.pop_back();
    }
}

void rawinput::RawInputManager::devices_scan_smxdedicab() {
    log_misc("rawinput", "scan SMX Dedicated Cabinet devices...");

    std::lock_guard<std::recursive_mutex> lock(this->devices_mutex);

    auto *new_smxdedicab_device = new Device();
    new_smxdedicab_device->id = this->devices.size() + 1;
    new_smxdedicab_device->type = SMX_DEDICAB;
    new_smxdedicab_device->name = "smxdedicab";
    new_smxdedicab_device->desc = "SMX Dedicated Cabinet";
    new_smxdedicab_device->smxdedicabInfo = nullptr;
    new_smxdedicab_device->mutex = new std::mutex();
    new_smxdedicab_device->mutex_out = new std::mutex();

    auto &device = this->devices.emplace_back(*new_smxdedicab_device);
    auto smxdedicabInfo = new SmxDedicabDevice();
    if (smxdedicabInfo->Initialize()) {
        device.smxdedicabInfo = smxdedicabInfo;

        // notify add
        for (auto &cb : this->callback_add) {
            cb.f(cb.data, &device);
        }
    } else {
        // remove device since connection failed
        this->devices.pop_back();
    }
}

void rawinput::RawInputManager::devices_scan_xinput() {
    log_misc("rawinput", "scan XInput devices...");

    std::lock_guard<std::recursive_mutex> lock(this->devices_mutex);

    const auto connected_players = XINPUT_MGR->get_available_players();

    // first, destroy missing devices
    std::vector<std::string> devices_to_remove;
    for (auto &device : this->devices) {
        if (device.type != XINPUT_GAMEPAD) {
            continue;
        }
        const uint8_t player = static_cast<uint8_t>(reinterpret_cast<uintptr_t>(device.handle));
        if (std::find(connected_players.begin(), connected_players.end(), player) == connected_players.end()) {
            devices_to_remove.push_back(device.name);
        }
    }
    for (const auto &name : devices_to_remove) {
        this->devices_remove(name);
    }

    auto create_device = [](const uint8_t player) -> Device {
        Device device = {};
        device.type = XINPUT_GAMEPAD;
        device.name = xinput::get_device_desc(player);
        device.desc = fmt::format("XInput Gamepad P{}", player + 1);
        device.handle = reinterpret_cast<HANDLE>(player);
        return device;
    };

    // add new devices
    for (const auto player : connected_players) {
        bool duplicate_found = false;

        // check for duplicates first
        for (auto &prev_device : this->devices) {
            if (prev_device.name != xinput::get_device_desc(player)) {
                continue;
            }
            if (prev_device.type == DESTROYED) {
                log_info("rawinput", "overwriting previously destroyed XInput device: {}", prev_device.name);
                const auto old_id = prev_device.id;

                // replace the slot in place under its locks
                auto replacement = create_device(player);
                replacement.id = old_id;
                replace_device_slot(prev_device, replacement);

                // notify change
                for (auto &cb : this->callback_change) {
                    cb.f(cb.data, &prev_device);
                }
            }
            duplicate_found = true;
            break;
        }

        if (!duplicate_found) {
            // add new device
            log_info("rawinput", "adding new XInput device: player {}", player + 1);
            auto new_xinput_device = create_device(player);
            new_xinput_device.id = this->devices.size() + 1;
            new_xinput_device.mutex = new std::mutex();
            new_xinput_device.mutex_out = new std::mutex();
            auto &device = this->devices.emplace_back(new_xinput_device);

            // notify add
            for (auto &cb : this->callback_add) {
                cb.f(cb.data, &device);
            }
        }
    }
}

void rawinput::RawInputManager::flush_start() {

    // start flush thread
    if (this->flush_thread == nullptr) {
        this->flush_thread_running = true;
        this->flush_thread = new std::thread([this] {
            while (this->flush_thread_running) {

                /*
                 * Write output report all ~500ms so DAO IIDX boards (and probably more) don't go back
                 * to button based lighting.
                 */
                this->devices_flush_output(false);

                // wait up to ~500ms, but wake immediately if flush_stop()
                // flips the running flag. Without the CV the in-flight
                // Sleep() forced launcher::shutdown() to block for the full
                // remaining sleep window on every close.
                std::unique_lock<std::mutex> lock(this->flush_thread_m);
                this->flush_thread_cv.wait_for(
                    lock,
                    std::chrono::milliseconds(495),
                    [this] { return !this->flush_thread_running; });
            }
        });
    }
}

void rawinput::RawInputManager::flush_stop() {

    // set stop flag and wake the flush thread immediately so shutdown
    // isn't blocked by the in-progress wait inside the loop above.
    {
        std::lock_guard<std::mutex> lock(this->flush_thread_m);
        this->flush_thread_running = false;
    }
    this->flush_thread_cv.notify_all();

    // check if thread is set
    if (this->flush_thread) {

        // join and kill
        this->flush_thread->join();
        delete this->flush_thread;

        // unset thread
        this->flush_thread = nullptr;
    }
}

void rawinput::RawInputManager::output_start() {

    // start thread if required
    if (!output_thread) {
        output_thread_running = true;
        output_thread = new std::thread([this] {
            std::unique_lock<std::mutex> lock(output_thread_m);
            while (output_thread_running) {

                // wait for CV
                output_thread_cv.wait(lock, [this] {
                    return output_thread_ready;
                });

                // check for exit
                if (!output_thread_running) {
                    break;
                }

                // iterate all devices
                do {
                    output_thread_ready = false;
                    this->devices_write_output_snapshot(true);
                } while (output_thread_ready);
            }
        });
    }
}

void rawinput::RawInputManager::output_stop() {

    // stop output thread
    this->output_thread_running = false;
    if (this->output_thread) {
        this->output_thread_m.lock();
        this->output_thread_ready = true;
        this->output_thread_m.unlock();
        this->output_thread_cv.notify_all();
        this->output_thread->join();
        delete this->output_thread;
        this->output_thread = nullptr;
    }
}

std::string rawinput::RawInputManager::rawinput_get_device_name(HANDLE hDevice) {

    // get device name length
    UINT device_name_len = 0;
    if (GetRawInputDeviceInfo(hDevice, RIDI_DEVICENAME, nullptr, &device_name_len) == (UINT) -1) {
        return "";
    }

    // allocate buffer
    auto device_name = std::make_unique<char[]>(device_name_len);

    // get device name (but it is actually the path)
    if (GetRawInputDeviceInfo(hDevice, RIDI_DEVICENAME, device_name.get(), &device_name_len) == (UINT) -1) {
        return "";
    }
    if (device_name_len < 4) {
        return "";
    }

    // the infamous XP fix
    // see http://stackoverflow.com/questions/10798798
    device_name[1] = '\\'; //

    // build string
    std::string name(device_name.get());

    // don't let another device's path stand in for Wine's shared keyboard or mouse
    const auto *shared = wine_shared_device(name);
    if (shared != nullptr && reinterpret_cast<uintptr_t>(hDevice) == shared->handle) {
        if (_stricmp(name.c_str(), shared->name) != 0) {
            log_misc("rawinput", "Wine reported {} as {}, using {}", shared->desc, name, shared->name);
        }
        return shared->name;
    }

    return name;
}

std::string rawinput::RawInputManager::rawinput_get_device_description(const rawinput::DeviceInfo &info,
                                                                       const std::string &device_name) {

    // Wine can't tell which physical keyboard or mouse was used
    const auto *shared = wine_shared_device(device_name);
    if (shared != nullptr && device_name == shared->name) {
        return shared->desc;
    }

    // yes this whole motherfucker is just for the device name - gotta <3 microsoft
    std::string device_description;
    HDEVINFO devinfo = SetupDiGetClassDevs(&info.guid, nullptr, nullptr, DIGCF_DEVICEINTERFACE | DIGCF_PRESENT);
    SP_DEVINFO_DATA devinfo_data{};
    devinfo_data.cbSize = sizeof(SP_DEVINFO_DATA);
    for (DWORD i1 = 0; SetupDiEnumDeviceInfo(devinfo, i1, &devinfo_data); i1++) {
        SP_DEVICE_INTERFACE_DATA i_data{};
        i_data.cbSize = sizeof(SP_DEVICE_INTERFACE_DATA);
        for (DWORD i2 = 0; SetupDiEnumDeviceInterfaces(devinfo, &devinfo_data, &info.guid, i2, &i_data); i2++) {

            // get device path
            DWORD detail_data_size = 0;
            if (SetupDiGetDeviceInterfaceDetail(devinfo, &i_data, nullptr, 0, &detail_data_size, nullptr)) {
                continue;
            }
            if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
                continue;
            }

            // allocate buffer
            auto detail_data = util::make_unique_plain<SP_DEVICE_INTERFACE_DETAIL_DATA>(detail_data_size);
            detail_data->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA);

            if (!SetupDiGetDeviceInterfaceDetail(devinfo, &i_data, detail_data.get(), detail_data_size,
                                                 nullptr, nullptr))
            {
                continue;
            }

            std::string device_path(detail_data->DevicePath);

            // the XP fix again
            if (device_path.length() > 1) {
                device_path[1] = '\\';
            }

            // check if this is our device (must be case insensitive)
            if (_stricmp(device_path.c_str(), device_name.c_str()) == 0) {

                // get property
                DWORD desc_size = 0;
                if (SetupDiGetDeviceRegistryPropertyW(
                        devinfo, &devinfo_data, SPDRP_DEVICEDESC, nullptr, nullptr, 0, &desc_size))
                {
                    continue;
                }
                if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
                    continue;
                }

                // allocate buffer
                auto desc_data = std::make_unique<BYTE[]>(desc_size);

                if (!SetupDiGetDeviceRegistryPropertyW(
                        devinfo, &devinfo_data, SPDRP_DEVICEDESC, nullptr, desc_data.get(), desc_size, nullptr))
                {
                    continue;
                }

                // base description
                device_description = wchar_to_u8(reinterpret_cast<PWCHAR>(desc_data.get()));

                // append HID product string if available
                HANDLE hid_handle = CreateFile(
                        device_path.c_str(), 0,
                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                        nullptr,
                        OPEN_EXISTING,
                        0, nullptr);
                if (hid_handle != INVALID_HANDLE_VALUE) {
                    wchar_t product_buffer[126] {};
                    if (HidD_GetProductString(hid_handle, product_buffer, sizeof(product_buffer))) {
                        auto const product_str = wchar_to_u8(product_buffer);
                        if (!product_str.empty() && device_description != product_str) {
                            device_description += " - " + product_str;
                        }
                    }
                    CloseHandle(hid_handle);
                }
            }
        }
    }

    // kill it with fire
    SetupDiDestroyDeviceInfoList(devinfo);

    // some descriptions are empty - especially using WINE
    if (device_description.empty()) {
        device_description = device_name;
    }

    // alias
    if (device_description == R"(\\?\WINE_MOUSE)") {
        device_description = "WINE Mouse";
    } else if (device_description == R"(\\?\WINE_KEYBOARD)") {
        device_description = "WINE Keyboard";
    }

    // return result
    return device_description;
}

void rawinput::RawInputManager::sextet_register(const std::string &port_name, const std::string &alias,
        bool warn) {

    log_misc("rawinput", "checking for sextet-stream device on {}...", port_name);

    std::lock_guard<std::recursive_mutex> lock(this->devices_mutex);

    // check for any sextet-stream devices
    Device device {};
    device.type = SEXTET_OUTPUT;
    device.name = "sextet_" + port_name;
    device.desc = alias + " (" + port_name + ")";
    device.sextetInfo = new rawinput::SextetDevice(R"(\\.\)" + port_name);
    device.mutex = new std::mutex();
    device.mutex_out = new std::mutex();

    // try to connect
    if (device.sextetInfo->connect()) {

        // successful connection
        this->devices.emplace_back(device);

        // notify add
        for (auto &cb : this->callback_add) {
            cb.f(cb.data, &this->devices.back());
        }
    } else if (warn) {
        log_warning("rawinput", "unable to connect to {} on {}", alias, port_name);
    }
}

void rawinput::RawInputManager::devices_remove(const std::string &name) {
    {
        std::lock_guard<std::recursive_mutex> lock(this->devices_mutex);

        // iterate devices
        for (auto &device : this->devices) {

            // check if name matches
            if (hotplug_name_matches(name, device.name)) {

                // remove device
                this->devices_destruct(&device);
                break;
            }
        }
    }

    // close any MIDI handle detached above, now that devices_mutex is released.
    // removing a MIDI device queues its handle for deferred close; flush it here
    // since we cannot rely on a later scan happening to do it
    this->midi_close_deferred_flush();
}

void rawinput::RawInputManager::devices_register() {
    
    // check input window
    if (!this->input_hwnd) {
        log_warning("rawinput", "trying to register devices without input window");
        return;
    }
    
    log_misc("rawinput", "registering raw input devices...");

    // register keyboard
    RAWINPUTDEVICE keyboard_device{};
    if (rawinput::NOLEGACY) {

        // this prevents win/media/special key events to get sent to the game window
        keyboard_device.dwFlags = RIDEV_NOLEGACY | RIDEV_INPUTSINK;

    } else {
        keyboard_device.dwFlags = RIDEV_INPUTSINK;
    }
    keyboard_device.usUsagePage = 1;
    keyboard_device.usUsage = 0x06;
    keyboard_device.hwndTarget = this->input_hwnd;
    if (!RegisterRawInputDevices(&keyboard_device, 1, sizeof(keyboard_device))) {
        log_warning("rawinput", "failed to register keyboard events: {}", GetLastError());
    }

    // register keypad
    RAWINPUTDEVICE keypad_device{};
    keypad_device.dwFlags = RIDEV_INPUTSINK;
    keypad_device.usUsagePage = 1;
    keypad_device.usUsage = 0x07;
    keypad_device.hwndTarget = this->input_hwnd;
    if (!RegisterRawInputDevices(&keypad_device, 1, sizeof(keypad_device))) {
        log_warning("rawinput", "failed to register keypad events: {}", GetLastError());
    }

    // register mouse
    RAWINPUTDEVICE mouse_device{};
    mouse_device.dwFlags = RIDEV_INPUTSINK;
    mouse_device.usUsagePage = 1;
    mouse_device.usUsage = 0x02;
    mouse_device.hwndTarget = this->input_hwnd;
    if (!RegisterRawInputDevices(&mouse_device, 1, sizeof(mouse_device))) {
        log_warning("rawinput", "failed to register mouse events: {}", GetLastError());
    }

    // register joystick
    RAWINPUTDEVICE joystick_device{};
    joystick_device.dwFlags = RIDEV_INPUTSINK;
    joystick_device.usUsagePage = 1;
    joystick_device.usUsage = 0x04;
    joystick_device.hwndTarget = this->input_hwnd;
    if (!RegisterRawInputDevices(&joystick_device, 1, sizeof(joystick_device))) {
        log_warning("rawinput", "failed to register joystick events: {}", GetLastError());
    }

    // register gamepad
    RAWINPUTDEVICE gamepad_device{};
    gamepad_device.dwFlags = RIDEV_INPUTSINK;
    gamepad_device.usUsagePage = 1;
    gamepad_device.usUsage = 0x05;
    gamepad_device.hwndTarget = this->input_hwnd;
    if (!RegisterRawInputDevices(&gamepad_device, 1, sizeof(gamepad_device))) {
        log_warning("rawinput", "failed to register gamepad events: {}", GetLastError());
    }

    // register digitizer
    RAWINPUTDEVICE digitizer_device{};
    digitizer_device.dwFlags = RIDEV_PAGEONLY | RIDEV_INPUTSINK;
    digitizer_device.usUsagePage = 0x0D;
    digitizer_device.usUsage = 0x00;
    digitizer_device.hwndTarget = this->input_hwnd;
    if (!RegisterRawInputDevices(&digitizer_device, 1, sizeof(digitizer_device))) {
        log_warning("rawinput", "failed to register digitizer events: {}", GetLastError());
    }
}

void rawinput::RawInputManager::devices_unregister() {

    const RAWINPUTDEVICE devices[] = {
        {1, 0x06, RIDEV_REMOVE, nullptr}, // keyboard
        {1, 0x07, RIDEV_REMOVE, nullptr}, // keypad
        {1, 0x02, RIDEV_REMOVE, nullptr}, // mouse
        {1, 0x04, RIDEV_REMOVE, nullptr}, // joystick
        {1, 0x05, RIDEV_REMOVE, nullptr}, // gamepad
        {0x0D, 0x00, RIDEV_PAGEONLY | RIDEV_REMOVE, nullptr}, // digitizer
    };
    for (const auto &device : devices) {
        if (!RegisterRawInputDevices(&device, 1, sizeof(device))) {
            log_warning("rawinput", "failed to unregister usage {:#x}:{:#x}: {}",
                    device.usUsagePage, device.usUsage, GetLastError());
        }
    }
}

void rawinput::RawInputManager::devices_destruct() {
    {
        std::lock_guard<std::recursive_mutex> lock(this->devices_mutex);

        // dispose devices (if there is anything to dispose)
        if (!this->devices.empty()) {
            log_info("rawinput", "disposing devices");
            for (auto &device : this->devices) {
                this->devices_destruct(&device, false);
                delete device.mutex;
                delete device.mutex_out;
            }

            // empty array
            this->devices.clear();
        }
    }

    // close any MIDI handles detached above, now that devices_mutex is released
    this->midi_close_deferred_flush();
}

void rawinput::RawInputManager::devices_destruct(Device *device, bool log) {

    this->rawinput_handles.remove(device);

    // check if destroyed
    if (device->type == DESTROYED) {
        return;
    }

    // optionally log
    if (log) {
        log_info("rawinput", "destroying device: {} / {}", device->desc, device->name);
    }

    // hold the output mutex for the whole teardown, taken before we flip the type
    // or free anything. device_write_output() locks mutex_out while dereferencing
    // type-specific state (hidInfo/sextetInfo/...) on a snapshot taken outside
    // devices_mutex, so mutex_out is what actually serializes it against us
    std::lock_guard<std::mutex> lock_out(*device->mutex_out);

    // mark the device destroyed while synchronized with in-flight input
    DeviceType device_type;
    {
        std::lock_guard<std::mutex> lock(*device->mutex);
        device_type = device->type;
        if (device_type == XINPUT_GAMEPAD) {
            const auto player = static_cast<uint8_t>(reinterpret_cast<uintptr_t>(device->handle));
            XINPUT_MGR->clear_output_state(player);
        }
        device->type = DESTROYED;
    }

    // callbacks may lock the device mutex
    for (auto &cb : this->callback_change) {
        cb.f(cb.data, device);
    }

    // wait for input users before releasing device resources
    std::lock_guard<std::mutex> lock(*device->mutex);

    // close device handles
    switch (device_type) {
        case HID:
            if (device->hidInfo->handle != INVALID_HANDLE_VALUE) {
                CloseHandle(device->hidInfo->handle);
                device->hidInfo->handle = INVALID_HANDLE_VALUE;
            }
            break;
        case MIDI:
            // never call midiInReset/midiInClose here: this runs under devices_mutex
            // and those WinMM calls block until in-flight input_midi_proc callbacks
            // return, callbacks that also take devices_mutex. detach the handle and
            // let midi_close_deferred_flush() close it once the lock is released
            if (device->handle != (HANDLE) INVALID_HANDLE_VALUE) {
                log_misc("rawinput", "deferring MIDI handle close for: {}", device->desc);
                this->midi_close_deferred.push_back((HMIDIIN) device->handle);
                device->handle = (HANDLE) INVALID_HANDLE_VALUE;
            }
            break;
        case SEXTET_OUTPUT:
            device->sextetInfo->disconnect();
            break;
        default:
            break;
    }

    // clean up generic stuff
    delete device->mouseInfo;
    device->mouseInfo = nullptr;
    delete device->keyboardInfo;
    device->keyboardInfo = nullptr;
    delete device->hidInfo;
    device->hidInfo = nullptr;
    delete device->midiInfo;
    device->midiInfo = nullptr;
    delete device->sextetInfo;
    device->sextetInfo = nullptr;
    delete device->smxstageInfo;
    device->smxstageInfo = nullptr;
    delete device->smxdedicabInfo;
    device->smxdedicabInfo = nullptr;

    // note: mutex and mutex_out are intentionally left alive here. other threads
    // may still hold a snapshot pointer to this device and block on them, so they
    // are only freed during full teardown; on reuse the slot keeps the same pair
}

LRESULT CALLBACK rawinput::RawInputManager::input_wnd_proc(
        HWND hWnd, UINT msg, WPARAM wparam, LPARAM lParam) {

    // message switch
    switch (msg) {
        case WM_CREATE: {

            // save reference
            auto create_params = reinterpret_cast<LPCREATESTRUCT>(lParam);
            SetWindowLongPtrW(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create_params->lpCreateParams));

            break;
        }
        case WM_INPUT: {

            // get reference
            auto ref = reinterpret_cast<RawInputManager *>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));

            auto *data = read_raw_input(reinterpret_cast<HRAWINPUT>(lParam));
            if (data == nullptr) {
                break;
            }

            // find device
            HANDLE device_handle = data->header.hDevice;
            auto acquired_device = ref->rawinput_handles.acquire(device_handle);
            if (acquired_device.device != nullptr) {
                auto &device = *acquired_device.device;

                // get input time
                const auto input_time = get_performance_seconds();

                // update hz
                double diff_time = input_time - device.input_time;
                if (diff_time > 0.0001) {
                    device.input_hz = 1.f / diff_time;
                    device.input_hz_max = MAX(device.input_hz_max, device.input_hz);
                    device.input_time = input_time;
                }

                // check type
                switch (device.type) {
                    case DESTROYED:
                        log_warning("rawinput", "received input msg for destroyed device");
                        break;
                    case MOUSE: {

                        // get mouse data
                        auto data_mouse = data->data.mouse;

                        // save position
                        if (data_mouse.usFlags & MOUSE_MOVE_ABSOLUTE) {
                            if (device.mouseInfo->pos_x != data_mouse.lLastX) {
                                device.updated = true;
                            }
                            device.mouseInfo->pos_x = data_mouse.lLastX;
                            if (device.mouseInfo->pos_y != data_mouse.lLastY) {
                                device.updated = true;
                            }
                            device.mouseInfo->pos_y = data_mouse.lLastY;
                        } else {
                            if (data_mouse.lLastX != 0 || data_mouse.lLastY != 0) {
                                device.updated = true;
                            }
                            device.mouseInfo->pos_x += data_mouse.lLastX;
                            device.mouseInfo->pos_y += data_mouse.lLastY;
                        }

                        // check buttons
                        if (data_mouse.usButtonFlags) {
                            auto &key_states = device.mouseInfo->key_states;
                            auto &timing = device.mouseInfo->key_timing;
                            if (data_mouse.usButtonFlags & RI_MOUSE_LEFT_BUTTON_DOWN) {
                                device.updated = true;
                                key_states[MOUSEBTN_LEFT] = true;
                                timing[MOUSEBTN_LEFT].update(true, input_time);
                            }
                            if (data_mouse.usButtonFlags & RI_MOUSE_LEFT_BUTTON_UP) {
                                device.updated = true;
                                key_states[MOUSEBTN_LEFT] = false;
                                timing[MOUSEBTN_LEFT].update(false, input_time);
                            }
                            if (data_mouse.usButtonFlags & RI_MOUSE_RIGHT_BUTTON_DOWN) {
                                device.updated = true;
                                key_states[MOUSEBTN_RIGHT] = true;
                                timing[MOUSEBTN_RIGHT].update(true, input_time);
                            }
                            if (data_mouse.usButtonFlags & RI_MOUSE_RIGHT_BUTTON_UP) {
                                device.updated = true;
                                key_states[MOUSEBTN_RIGHT] = false;
                                timing[MOUSEBTN_RIGHT].update(false, input_time);
                            }
                            if (data_mouse.usButtonFlags & RI_MOUSE_MIDDLE_BUTTON_DOWN) {
                                device.updated = true;
                                key_states[MOUSEBTN_MIDDLE] = true;
                                timing[MOUSEBTN_MIDDLE].update(true, input_time);
                            }
                            if (data_mouse.usButtonFlags & RI_MOUSE_MIDDLE_BUTTON_UP) {
                                device.updated = true;
                                key_states[MOUSEBTN_MIDDLE] = false;
                                timing[MOUSEBTN_MIDDLE].update(false, input_time);
                            }
                            if (data_mouse.usButtonFlags & RI_MOUSE_BUTTON_1_DOWN) {
                                device.updated = true;
                                key_states[MOUSEBTN_1] = true;
                                timing[MOUSEBTN_1].update(true, input_time);
                            }
                            if (data_mouse.usButtonFlags & RI_MOUSE_BUTTON_1_UP) {
                                device.updated = true;
                                key_states[MOUSEBTN_1] = false;
                                timing[MOUSEBTN_1].update(false, input_time);
                            }
                            if (data_mouse.usButtonFlags & RI_MOUSE_BUTTON_2_DOWN) {
                                device.updated = true;
                                key_states[MOUSEBTN_2] = true;
                                timing[MOUSEBTN_2].update(true, input_time);
                            }
                            if (data_mouse.usButtonFlags & RI_MOUSE_BUTTON_2_UP) {
                                device.updated = true;
                                key_states[MOUSEBTN_2] = false;
                                timing[MOUSEBTN_2].update(false, input_time);
                            }
                            if (data_mouse.usButtonFlags & RI_MOUSE_BUTTON_3_DOWN) {
                                device.updated = true;
                                key_states[MOUSEBTN_3] = true;
                                timing[MOUSEBTN_3].update(true, input_time);
                            }
                            if (data_mouse.usButtonFlags & RI_MOUSE_BUTTON_3_UP) {
                                device.updated = true;
                                key_states[MOUSEBTN_3] = false;
                                timing[MOUSEBTN_3].update(false, input_time);
                            }
                            if (data_mouse.usButtonFlags & RI_MOUSE_BUTTON_4_DOWN) {
                                device.updated = true;
                                key_states[MOUSEBTN_4] = true;
                                timing[MOUSEBTN_4].update(true, input_time);
                            }
                            if (data_mouse.usButtonFlags & RI_MOUSE_BUTTON_4_UP) {
                                device.updated = true;
                                key_states[MOUSEBTN_4] = false;
                                timing[MOUSEBTN_4].update(false, input_time);
                            }
                            if (data_mouse.usButtonFlags & RI_MOUSE_BUTTON_5_DOWN) {
                                device.updated = true;
                                key_states[MOUSEBTN_5] = true;
                                timing[MOUSEBTN_5].update(true, input_time);
                            }
                            if (data_mouse.usButtonFlags & RI_MOUSE_BUTTON_5_UP) {
                                device.updated = true;
                                key_states[MOUSEBTN_5] = false;
                                timing[MOUSEBTN_5].update(false, input_time);
                            }
                        }

                        // check wheel
                        if (data_mouse.usButtonFlags & RI_MOUSE_WHEEL) {
                            const auto delta = static_cast<int16_t>(data_mouse.usButtonData);
                            if (delta != 0) {
                                device.updated = true;
                                const auto total = device.mouseInfo->wheel_remainder + delta;
                                device.mouseInfo->pos_wheel += total / WHEEL_DELTA;
                                device.mouseInfo->wheel_remainder = total % WHEEL_DELTA;
                            }
                        }

                        break;
                    }
                    case KEYBOARD: {

                        // get keyboard data
                        auto &data_keyboard = data->data.keyboard;

                        // set index based on flags
                        int index = 0;
                        if (data_keyboard.Flags & RI_KEY_E0) {
                            index += 256;
                        }
                        if (data_keyboard.Flags & RI_KEY_E1) {
                            index += 512;
                        }

                        // check the funny exceptions
                        USHORT vkey = data_keyboard.VKey;
                        switch (index + vkey) {
                            case 17:
                                vkey = VK_LCONTROL;
                                break;
                            case 273:
                                vkey = VK_RCONTROL;
                                break;
                        }
                        switch (data_keyboard.MakeCode) {
                            case 42:
                                vkey = VK_LSHIFT;
                                break;
                            case 54:
                                vkey = VK_RSHIFT;
                                break;
                        }

                        // update key state
                        if (vkey < 255) {
                            bool state = (data_keyboard.Flags & RI_KEY_BREAK) == 0;
                            auto &cur_state = device.keyboardInfo->key_states[index + vkey];
                            if (cur_state != state) {
                                cur_state = state;
                                device.updated = true;
                                device.keyboardInfo->key_timing[index + vkey].update(state, input_time);
                            }
                        }

                        break;
                    }
                    case HID: {

                        // validate the entire batch before reading any report IDs
                        constexpr size_t report_offset = offsetof(RAWINPUT, data.hid.bRawData);
                        auto &data_hid = data->data.hid;
                        auto &hid = *device.hidInfo;
                        if (data->header.dwSize < report_offset || data_hid.dwSizeHid == 0) {
                            log_warning("rawinput", "invalid HID header from {}", device.name);
                            break;
                        }

                        const auto payload_bytes = data->header.dwSize - report_offset;
                        const DWORD report_count = data_hid.dwCount > 0 ? data_hid.dwCount : 1;
                        if (report_count > payload_bytes / data_hid.dwSizeHid) {
                            log_warning("rawinput", "truncated HID batch from {}", device.name);
                            break;
                        }

                        // one WM_INPUT can contain several reports with different IDs
                        for (size_t i = 0; i < report_count; i++) {
                            auto *report_data = reinterpret_cast<PCHAR>(data_hid.bRawData)
                                    + i * data_hid.dwSizeHid;

                            update_hid_buttons(device, report_data, data_hid.dwSizeHid, input_time);

                            // read the indexed analog values once for this report.
                            const auto indexed_values =
                                read_hid_indexed_values(device, report_data, data_hid.dwSizeHid);

                            // update the existing analog slots in binding order.
                            for (size_t cap_num = 0; cap_num < hid.value_caps_list.size(); cap_num++) {
                                auto &value_caps = hid.value_caps_list[cap_num];
                                const auto raw = read_hid_value(hid, value_caps, indexed_values,
                                    report_data, data_hid.dwSizeHid);
                                if (!raw) {
                                    continue;
                                }
                                LONG value_raw = static_cast<LONG>(*raw);

                                // get min and max
                                LONG value_min = value_caps.LogicalMin;
                                LONG value_max = value_caps.LogicalMax;

                                float value;
                                // 0x1 == generic desktop, 0x39 == hat switch
                                if (value_caps.UsagePage == 0x1 && hid_value_usage(value_caps) == 0x39) {
                                    if (value_min <= value_raw && value_raw <= value_max) {
                                        // scale to float; minimum valid value is UP, and increases in clockwise order
                                        value = (float) (value_raw - value_min) / (float) (value_max - value_min);
                                    } else {
                                        // hat switches report an out-of-bounds value to indicate a neutral position, so it
                                        // needs special handling; here, we will use a negative value to indicate neutral
                                        value = -1.f;
                                    }
                                } else {

                                    // fix sign bits for signed values
                                    if (value_caps.LogicalMin < 0 &&
                                        0 < value_caps.BitSize && value_caps.BitSize < 32) {

                                        const ULONG bits = *raw & ((1u << value_caps.BitSize) - 1u);
                                        const ULONG sign_bit = 1u << (value_caps.BitSize - 1);
                                        value_raw = static_cast<LONG>((bits ^ sign_bit) - sign_bit);
                                    }

                                    // automatic calibration
                                    if (value_raw < value_min) {
                                        value_caps.LogicalMin = value_raw;
                                        value_min = value_raw;
                                    }
                                    if (value_raw > value_max) {
                                        value_caps.LogicalMax = value_raw;
                                        value_max = value_raw;
                                    }

                                    // scale to float
                                    value = (float) (value_raw - value_min) / (float) (value_max - value_min);
                                }

                                // store value
                                auto &cur_state = device.hidInfo->value_states[cap_num];
                                if (cur_state != value) {
                                    device.updated = true;
                                    cur_state = value;
                                }

                                // store raw value
                                auto &cur_raw_state = device.hidInfo->value_states_raw[cap_num];
                                if (cur_raw_state != value_raw) {
                                    device.updated = true;
                                    cur_raw_state = value_raw;
                                }
                            }

                            // touch screen
                            rawinput::touch::update_input(&device);
                        }

                        break;
                    }
                    default:
                        break;
                }

                acquired_device.lock.unlock();
            }
            
            // update controller state ring buffers (DDR/MDXF)
            mdxf_poll(true);

            // call the default window handler for cleanup
            DefWindowProc(hWnd, msg, wparam, lParam);

            // return zero to indicate the event was processed
            return 0;
        }
        case WM_DEVICECHANGE: {

            // call hotplug manager
            auto ref = reinterpret_cast<RawInputManager *>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
            if (ref != nullptr && ref->hotplug != nullptr) {
                return ref->hotplug->WndProc(hWnd, msg, wparam, lParam);
            }

            break;
        }
        default:
            break;
    }

    // default
    return DefWindowProc(hWnd, msg, wparam, lParam);
}

void rawinput::RawInputManager::device_write_output(Device *device, bool only_updated) {

    // lock device
    std::lock_guard<std::mutex> lock(*device->mutex_out);

    // check if output is enabled
    if (!device->output_enabled) {
        return;
    }

    // check if output is pending
    if (only_updated && !device->output_pending) {
        return;
    }

    // mark device as updated
    device->output_pending = false;

    // check device type
    switch (device->type) {
        case HID: {

            // get HID info
            auto hid = device->hidInfo;

            // check handle
            if (hid->handle == INVALID_HANDLE_VALUE) {
                break;
            }

            // check driver
            switch (hid->driver) {
                case HIDDriver::Default: {

                    auto &report_data = hid->output_report;
                    auto &usage_list = hid->button_output_usages;
                    auto &usage_off_list = hid->button_output_usages_off;
                    std::fill(report_data.begin(), report_data.end(), 0);

                    // set buttons
                    for (size_t cap_no = 0; cap_no < hid->button_output_caps_list.size(); cap_no++) {
                        auto &button_cap = hid->button_output_caps_list[cap_no];
                        auto &button_state_list = hid->button_output_states[cap_no];

                        // determine which buttons to turn on
                        usage_list.clear();
                        usage_off_list.clear();
                        for (size_t state_no = 0; state_no < button_state_list.size(); state_no++) {
                            if (button_state_list[state_no]) {
                                usage_list.push_back(button_cap.Range.UsageMin + (USAGE) state_no);
                            } else {
                                usage_off_list.push_back(button_cap.Range.UsageMin + (USAGE) state_no);
                            }
                        }

                        // set the buttons
                        auto usage_list_length = (ULONG) usage_list.size();
                        while (HidP_SetButtons(
                                       HidP_Output,
                                       button_cap.UsagePage,
                                       button_cap.LinkCollection,
                                       usage_list.data(),
                                       &usage_list_length,
                                       reinterpret_cast<PHIDP_PREPARSED_DATA>(hid->preparsed_data.get()),
                                       report_data.data(),
                                       hid->caps.OutputReportByteLength) == HIDP_STATUS_INCOMPATIBLE_REPORT_ID) {

                            // flush report
                            HidD_SetOutputReport(
                                    hid->handle,
                                    report_data.data(),
                                    hid->caps.OutputReportByteLength);
                            std::fill(report_data.begin(), report_data.end(), 0);
                        }

                        // clear the buttons
                        auto usage_off_list_length = (ULONG) usage_off_list.size();
                        while (HidP_UnsetButtons(
                                       HidP_Output,
                                       button_cap.UsagePage,
                                       button_cap.LinkCollection,
                                       usage_off_list.data(),
                                       &usage_off_list_length,
                                       reinterpret_cast<PHIDP_PREPARSED_DATA>(hid->preparsed_data.get()),
                                       report_data.data(),
                                       hid->caps.OutputReportByteLength) == HIDP_STATUS_INCOMPATIBLE_REPORT_ID) {

                            // flush report
                            DWORD written_bytes = 0;
                            WriteFile(
                                    hid->handle,
                                    report_data.data(),
                                    hid->caps.OutputReportByteLength,
                                    &written_bytes,
                                    nullptr
                            );
                            std::fill(report_data.begin(), report_data.end(), 0);
                        }
                    }

                    // set values
                    for (size_t cap_no = 0; cap_no < hid->value_output_caps_list.size(); cap_no++) {
                        auto &value_cap = hid->value_output_caps_list[cap_no];
                        auto &value_state = hid->value_output_states[cap_no];

                        // adjust output value per "brightness" setting
                        auto adjusted_value_state = value_state * HID_LIGHT_BRIGHTNESS / 100;

                        // build value
                        LONG usage_value = value_cap.LogicalMin +
                                           lroundf((value_cap.LogicalMax - value_cap.LogicalMin) * adjusted_value_state);
                        if (usage_value > value_cap.LogicalMax) {
                            usage_value = value_cap.LogicalMax;
                        } else if (usage_value < value_cap.LogicalMin) {
                            usage_value = value_cap.LogicalMin;
                        }

                        // set the state
                        while (HidP_SetUsageValue(
                                HidP_Output,
                                value_cap.UsagePage,
                                value_cap.LinkCollection,
                                value_cap.NotRange.Usage,
                                static_cast<ULONG>(usage_value),
                                reinterpret_cast<PHIDP_PREPARSED_DATA>(hid->preparsed_data.get()),
                                report_data.data(),
                                hid->caps.OutputReportByteLength) == HIDP_STATUS_INCOMPATIBLE_REPORT_ID) {

                            // flush report
                            DWORD written_bytes = 0;
                            WriteFile(
                                    hid->handle,
                                    report_data.data(),
                                    hid->caps.OutputReportByteLength,
                                    &written_bytes,
                                    nullptr
                            );
                            std::fill(report_data.begin(), report_data.end(), 0);
                        }
                    }

                    // MiniMaid Madness
                    if (hid->attributes.VendorID == 0xBEEF && hid->attributes.ProductID == 0x5730) {
                        if (hid->caps.OutputReportByteLength >= 8) {
                            /*
                             * MiniMaid HID Index Positions:
                             * 0: HID Report ID
                             * 1: EXT Values
                             * 2: Cabinet
                             * 3: Player 1
                             * 4: Player 2
                             * 5: Bass
                             * 6: Onboard LED Brightness
                             * 7: Keyboard Enable
                             * 8: Unused 'hax' variable
                             */

                            // put pads in proper mode
                            // bit 4 high is pad enable.
                            report_data[3] |= 0x10u; // P1
                            report_data[4] |= 0x10u; // P2

                            // enable keyboard flag
                            report_data[7] |= 0x01u;
                        }
                    }

                    // write final report
                    DWORD written_bytes = 0;
                    WriteFile(
                            hid->handle,
                            report_data.data(),
                            hid->caps.OutputReportByteLength,
                            &written_bytes,
                            nullptr
                    );

                    break;
                }
                case HIDDriver::PacDrive: {

                    // allocate report
                    uint8_t report_data[5] {};

                    // set leds
                    static const size_t mapping[] = {
                            8, 9, 10, 11, 12, 13, 14, 15,
                            0, 1, 2, 3, 4, 5, 6, 7
                    };
                    auto led_data = (uint16_t *) &report_data[3];
                    size_t count = 0;
                    for (auto &button_output_states : hid->button_output_states) {
                        for (auto &&button_output_state : button_output_states) {
                            if (button_output_state) {
                                *led_data |= 1u << mapping[count];
                            }
                            count++;
                        }
                    }

                    // write report
                    DWORD written_bytes = 0;
                    WriteFile(
                            hid->handle,
                            static_cast<void *>(&report_data),
                            sizeof(report_data),
                            &written_bytes,
                            nullptr
                    );

                    break;
                }
                default:
                    break;
            }
            break;
        }
        case SEXTET_OUTPUT: {
            device->sextetInfo->push_light_state();
            break;
        }
        case SMX_STAGE: {
            device->smxstageInfo->Update();
            break;
        };
        case SMX_DEDICAB: {
            device->smxdedicabInfo->Update();
            break;
        }
        case XINPUT_GAMEPAD: {
            // nothing - updates to these are instant
            break;
        }
        default:
            break;
    }

}

void rawinput::RawInputManager::devices_flush_output(bool optimized) {

    // optimized routine
    if (optimized) {

        // notify thread
        output_thread_ready = true;
        output_thread_cv.notify_one();
        return;
    }

    // blocking routine
    this->devices_write_output_snapshot(false);
}

void rawinput::RawInputManager::devices_write_output_snapshot(bool only_updated) {

    // snapshot device pointers under devices_mutex, then write without holding it.
    // the std::list keeps addresses stable, so the (potentially blocking) writes
    // below don't hold devices_mutex against input
    std::vector<Device *> snapshot;
    {
        std::lock_guard<std::recursive_mutex> lock(this->devices_mutex);
        snapshot.reserve(this->devices.size());
        for (auto &device : this->devices) {
            snapshot.push_back(&device);
        }
    }
    for (auto *device : snapshot) {
        device_write_output(device, only_updated);
    }
}

void rawinput::RawInputManager::devices_print() {

    if (!DUMP_HID_DEVICES_TO_LOG) {
        log_info("rawinput", "verbose dump of HID devices is disabled by default; see -sysdump option");
        return;
    }

    bool touchscreen_found = false;

    // lock the device list while iterating
    std::lock_guard<std::recursive_mutex> lock(this->devices_mutex);

    // iterate devices
    log_info("rawinput", "printing list of detected devices");
    log_info("rawinput", "detected device count: {}", devices.size());
    for (auto &device : devices) {
        bool is_touchscreen = false;

        // lock it
        device.mutex->lock();

        // general information
        log_misc("rawinput", "--------begin device @{}", device.handle);
        log_misc("rawinput", "device name: {}", device.name);
        log_misc("rawinput", "device desc: {}", device.desc);
        log_misc("rawinput", "device handle: {}", device.handle);

        // type specific
        switch (device.type) {
            case MOUSE:
                log_misc("rawinput", "device type: MOUSE");
                break;
            case KEYBOARD:
                log_misc("rawinput", "device type: KEYBOARD");
                break;
            case HID: {
                log_misc("rawinput", "device type: HID");
                log_misc("rawinput", "device preparsed size: {}", device.hidInfo->preparsed_size);
                log_misc("rawinput", "device usage: {}", device.hidInfo->usage_name);

                // check touchscreen
                if (device.hidInfo->touch.valid) {
                    log_info("rawinput", "device is marked as touchscreen");
                    if (!touchscreen_found) {
                        touchscreen_found = true;
                        is_touchscreen = true;
                    }
                }

                // button caps
                log_misc("rawinput", "device button caps count: {}",
                        device.hidInfo->button_caps_list.size());
                int button_name_index = 0;
                for (size_t i = 0; i < device.hidInfo->button_caps_list.size(); i++) {
                    auto &button_caps = device.hidInfo->button_caps_list[i];
                    USAGE usage_min = button_caps.Range.UsageMin;
                    USAGE usage_max = button_caps.Range.UsageMax;
                    int cap_len = usage_max - usage_min;
                    auto &name1 = device.hidInfo->button_caps_names[button_name_index];
                    auto &name2 = device.hidInfo->button_caps_names[button_name_index + cap_len];
                    button_name_index += cap_len + 1;
                    log_misc("rawinput", "device button caps detected: {} to {} ({}-{})",
                            name1, name2, usage_min, usage_max);
                }

                // button output caps
                log_misc("rawinput", "device button output caps count: {}",
                        device.hidInfo->button_output_caps_list.size());
                int button_output_name_index = 0;
                for (size_t i = 0; i < device.hidInfo->button_output_caps_list.size(); i++) {
                    auto &button_caps = device.hidInfo->button_output_caps_list[i];
                    USAGE usage_min = button_caps.Range.UsageMin;
                    USAGE usage_max = button_caps.Range.UsageMax;
                    int cap_len = usage_max - usage_min;
                    auto &name1 = device.hidInfo->button_output_caps_names[button_output_name_index];
                    auto &name2 = device.hidInfo->button_output_caps_names[button_output_name_index + cap_len];
                    button_output_name_index += cap_len + 1;
                    log_misc("rawinput", "device button output caps detected: {} to {} ({}-{})",
                            name1, name2, usage_min, usage_max);
                }

                // value caps
                if (!device.hidInfo->value_caps_list.empty()) {
                    log_misc("rawinput", "device value caps count: {}",
                            device.hidInfo->value_caps_list.size());
                    for (size_t i = 0; i < device.hidInfo->value_caps_list.size(); i++) {
                        auto &value_caps = device.hidInfo->value_caps_list[i];
                        if (device.hidInfo->value_caps_names.size() < i) {
                            log_fatal("rawinput", "value cap has no name!");
                        }
                        auto &name = device.hidInfo->value_caps_names[i];
                        LONG min = value_caps.LogicalMin;
                        LONG max = value_caps.LogicalMax;
                        log_misc("rawinput", "device value caps detected: {} ({} to {}, {}-bit)",
                                name, min, max, value_caps.BitSize);

                        if (name.compare("X") == 0 && is_touchscreen) {
                            TOUCHSCREEN_RANGE_X = max;
                        } else if (name.compare("Y") == 0 && is_touchscreen) {
                            TOUCHSCREEN_RANGE_Y = max;
                        }
                    }
                }

                // value output caps
                if (!device.hidInfo->value_output_caps_list.empty()) {
                    log_misc("rawinput", "device value output caps count: {}",
                            device.hidInfo->value_output_caps_list.size());
                    for (size_t i = 0; i < device.hidInfo->value_output_caps_list.size(); i++) {
                        auto &value_caps = device.hidInfo->value_output_caps_list[i];
                        if (device.hidInfo->value_output_caps_names.size() < i) {
                            log_fatal("rawinput", "value output cap has no name!");
                        }
                        auto &name = device.hidInfo->value_output_caps_names[i];
                        LONG min = value_caps.LogicalMin;
                        LONG max = value_caps.LogicalMax;
                        log_misc("rawinput", "device value output caps detected: {} ({} to {}, {}-bit)",
                                name, min, max, value_caps.BitSize);
                    }
                }

                break;
            }
            case MIDI: {
                log_misc("rawinput", "device type: MIDI");
                break;
            }
            case SEXTET_OUTPUT: {
                log_misc("rawinput", "device type: SEXTET_OUTPUT");
                break;
            }
            case PIUIO_DEVICE: {
                log_misc("rawinput", "device type: PIUIO");
                break;
            }
            case SMX_STAGE: {
                log_misc("rawinput", "device type: SMX_STAGE");
                break;
            }
            case SMX_DEDICAB: {
                log_misc("rawinput", "device type: SMX_DEDICAB");
                break;
            }
            case XINPUT_GAMEPAD: {
                log_misc("rawinput", "device type: XINPUT");
                break;
            }
            case UNKNOWN:
            default:
                log_warning("rawinput", "device type: UNKNOWN");
                break;
        }


        log_misc("rawinput", "----------end device @{}", device.handle);
        // unlock device
        device.mutex->unlock();
    }

    // mark as done
    log_misc("rawinput", "done printing devices");
}

rawinput::DeviceInfo rawinput::RawInputManager::get_device_info(const std::string &device_name) {
    DeviceInfo info {};

    // check device name
    if (device_name.size() < 16) {
        return info;
    }

    // remove header
    auto name = device_name.substr(4);

    // split
    std::vector<std::string> elements;
    strsplit(name, elements, '#');

    // check split
    if (elements.size() < 4) {
        return info;
    }

    // fill out fields
    info.devclass = elements[0];
    info.subclass = elements[1];
    info.protocol = elements[2];
    info.guid_str = elements[3];

    // generate GUID
    std::wstring guid_wstr = s2ws(info.guid_str);
    if (IIDFromString(guid_wstr.c_str(), &info.guid) != S_OK) {
        return info;
    }

    return info;
}

rawinput::Device *rawinput::RawInputManager::devices_get(const std::string &name, bool updated) {

    // if the device name is empty, we do not even have to look for it
    if (name.empty()) {
        return nullptr;
    }

    // lock the device list so a concurrent scan can't mutate it while we search.
    // the returned pointer stays valid after unlock because devices is a std::list
    std::lock_guard<std::recursive_mutex> lock(this->devices_mutex);

    auto find_device = [this](std::string_view target) -> Device * {
        for (auto &device : this->devices) {
            if (device.name == target) {
                return &device;
            }
        }
        return nullptr;
    };

    auto *device = find_device(name);
    if (device == nullptr) {

        // under Wine, a config can still name the device that stood in for the shared keyboard or
        // mouse, or a keyboard from another PC. input only ever comes from the shared device
        const auto *shared = wine_shared_device(name);
        if (shared != nullptr && name != shared->name) {
            device = find_device(shared->name);
        }
    }
    if (device == nullptr) {
        return nullptr;
    }

    // check if caller wants only updated devices
    if (updated) {
        std::lock_guard<std::mutex> device_lock(*device->mutex);
        if (device->updated) {
            device->updated = false;
            return device;
        }
        return nullptr;
    }

    return device;
}

bool rawinput::RawInputManager::keyboard_combo_pressed(uint16_t first, uint16_t second) {
    if (first >= 256 || second >= 256) {
        return false;
    }

    std::lock_guard<std::recursive_mutex> devices_lock(this->devices_mutex);
    for (auto &device : this->devices) {
        if (device.type != rawinput::KEYBOARD ||
            device.keyboardInfo == nullptr ||
            device.mutex == nullptr) {
            continue;
        }

        std::lock_guard<std::mutex> device_lock(*device.mutex);
        const auto &states = device.keyboardInfo->key_states;
        for (size_t page = 0; page < std::size(states); page += 256) {
            if (states[page + first] && states[page + second]) {
                return true;
            }
        }
    }
    return false;
}

void rawinput::RawInputManager::add_callback_add(void *data, std::function<void (void *, Device *)> callback) {
    this->callback_add.push_back(DeviceCallback {
            .data = data,
            .f = std::move(callback),
    });
}

void rawinput::RawInputManager::remove_callback_add(void *data, const std::function<void (void *, Device *)> &callback) {
    this->callback_add.erase(std::remove_if(
            this->callback_add.begin(), this->callback_add.end(),
            [data, callback](DeviceCallback const &cb) {
                return cb.data == data && cb.f.target<void>() == callback.target<void>();
            }), this->callback_add.end());
}

void rawinput::RawInputManager::add_callback_change(void *data, std::function<void (void *, Device *)> callback) {
    this->callback_change.push_back(DeviceCallback {
            .data = data,
            .f = std::move(callback),
    });
}

void rawinput::RawInputManager::remove_callback_change(void * data, const std::function<void (void *, Device *)> &callback) {
    this->callback_change.erase(std::remove_if(
            this->callback_change.begin(), this->callback_change.end(),
            [data, callback](DeviceCallback const &cb) {
                return cb.data == data && cb.f.target<void>() == callback.target<void>();
            }), this->callback_change.end());
}

void rawinput::RawInputManager::add_callback_midi(void * data, std::function<void (void *, Device *,
        uint8_t, uint8_t, uint8_t, uint8_t)> callback) {
    this->callback_midi.push_back(MidiCallback {
            .data = data,
            .f = std::move(callback),
    });
}

void rawinput::RawInputManager::remove_callback_midi(void * data, const std::function<void (void *, Device *,
        uint8_t, uint8_t, uint8_t, uint8_t)> &callback) {
    this->callback_midi.erase(std::remove_if(
            this->callback_midi.begin(), this->callback_midi.end(),
            [data, callback](MidiCallback const &cb) {
                return cb.data == data && cb.f.target<void>() == callback.target<void>();
            }), this->callback_midi.end());
}
