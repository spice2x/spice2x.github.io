#pragma once

#include <string>
#include <thread>
#include <mutex>
#include <optional>
#include <vector>

#include <windows.h>

extern "C" {
#include <hidusage.h>
#include <hidsdi.h>
}

#include "util/unique_plain_ptr.h"

#include "button.h"
#include "value.h"
#include "smxdedicab.h"
#include "smxstage.h"
#include "sextet.h"

namespace rawinput {

    enum DeviceType {
        DESTROYED,
        UNKNOWN,
        MOUSE,
        KEYBOARD,
        HID,
        MIDI,
        SEXTET_OUTPUT,
        PIUIO_DEVICE,
        SMX_STAGE,
        SMX_DEDICAB,
        XINPUT_GAMEPAD,
    };

    enum MouseKeys {
        MOUSEBTN_LEFT = 0,
        MOUSEBTN_RIGHT = 1,
        MOUSEBTN_MIDDLE = 2,
        MOUSEBTN_1 = 3,
        MOUSEBTN_2 = 4,
        MOUSEBTN_3 = 5,
        MOUSEBTN_4 = 6,
        MOUSEBTN_5 = 7,
    };

    enum MousePos {
        MOUSEPOS_X = 0,
        MOUSEPOS_Y = 1,
        MOUSEPOS_WHEEL = 2,
    };

    struct DeviceInfo {
        std::string devclass;
        std::string subclass;
        std::string protocol;
        std::string guid_str;
        GUID guid;
    };

    struct DeviceMouseInfo {
        bool key_states[16];
        bool key_states_bind[16];
        ButtonTiming key_timing[16];
        long pos_x, pos_y;
        long pos_wheel;
        int32_t wheel_remainder = 0;
    };

    struct DeviceKeyboardInfo {
        bool key_states[1024];
        ButtonTiming key_timing[1024];
    };

    enum class HIDDriver {
        Default,
        PacDrive,
    };

    struct HIDTouchPoint {
        DWORD id;
        bool down;
        float x, y;
        size_t ttl;
        uint64_t last_report; // unix time in ms
    };

    struct HIDTouchScreenData {
        bool valid = false;
        bool parsed_elements = false;
        size_t remaining_contact_count = 0;
        std::vector<int> elements_contact_count;
        std::vector<int> elements_contact_identifier;
        std::vector<int> elements_x;
        std::vector<int> elements_y;
        std::vector<int> elements_width;
        std::vector<int> elements_height;
        std::vector<int> elements_pressed;
        std::vector<int> elements_pressure;
        std::vector<HIDTouchPoint> touch_points;
    };

    struct HIDButtonInputGroup {
        USAGE usage_page;
        USHORT link_collection;
        std::vector<size_t> cap_indices;
        std::vector<USAGE> usages;
    };

    struct DeviceHIDInfo {
        HANDLE handle;
        _HIDP_CAPS caps;
        HIDD_ATTRIBUTES attributes;
        HIDDriver driver = HIDDriver::Default;
        HIDTouchScreenData touch {};

        std::string usage_name;
        util::unique_plain_ptr<_HIDP_PREPARSED_DATA> preparsed_data;
        UINT preparsed_size;

        std::vector<HIDP_BUTTON_CAPS> button_caps_list;
        std::vector<std::string> button_caps_names;
        std::vector<HIDP_BUTTON_CAPS> button_output_caps_list;
        std::vector<std::string> button_output_caps_names;
        std::vector<HIDP_VALUE_CAPS> value_caps_list;
        std::vector<std::string> value_caps_names;
        std::vector<std::string> value_caps_labels;
        std::vector<HIDP_VALUE_CAPS> value_output_caps_list;
        std::vector<std::string> value_output_caps_names;

        std::vector<std::vector<bool>> button_states;
        std::vector<std::vector<ButtonTiming>> button_timing;
        std::vector<std::vector<uint8_t>> button_report_states;
        std::vector<std::vector<bool>> button_output_states;
        std::vector<HIDButtonInputGroup> button_input_groups;
        std::vector<CHAR> output_report;
        std::vector<USAGE> button_output_usages;
        std::vector<USAGE> button_output_usages_off;

        // only allocate histories for controls requested by a replay consumer
        std::vector<std::optional<ValueHistory<float>>> value_changes;
        ValueHistory<float> &track_value(size_t index) {
            if (value_changes.empty()) {
                value_changes.resize(value_states.size());
            }
            auto &history = value_changes.at(index);
            return history ? *history : history.emplace();
        }

        std::vector<float> value_states;
        std::vector<LONG> value_states_raw;
        std::vector<float> value_output_states;
        std::vector<HIDP_DATA> value_report_data;
        bool value_report_error_logged = false;

        // for config binding function
        std::vector<float> bind_value_states;
    };

    struct DeviceMIDIInfo {
        // notes -legacy logic
        std::vector<bool> states;
        std::vector<uint8_t> states_events;
        std::vector<bool> bind_states;

        // notes - v2 logic
        std::vector<double> v2_last_off_time;
        std::vector<double> v2_last_on_time;
        std::vector<uint8_t> v2_velocity_threshold;
        std::vector<bool> v2_velocity_threshold_set_on_device;

        // buttons with velocity - 16 channels, each channel has notes [0-127]
        std::vector<uint8_t> velocity; // 16*128 x 7 bit resolution
        
        bool freeze;

        // precision controls (double width / 14 bit MSB+LSB controls)
        // 16 channels, each channel has controls [0, 1F] (total 32)
        std::vector<uint16_t> controls_precision; // 16*32 14 bit resolution
        std::vector<uint16_t> controls_precision_bind;
        std::vector<bool> controls_precision_msb;
        std::vector<bool> controls_precision_lsb;
        std::vector<bool> controls_precision_set;

        // single controls (single width / 8 bit)
        // 16 channels, each channel has:
        //    single byte controls [0x46, 0x5F] (total 26)
        //    undefined single byte controls [0x66, 0x77] (total 18)
        //    (total 44)
        std::vector<uint8_t> controls_single; // 16*44 7 bit resolution
        std::vector<uint8_t> controls_single_bind;
        std::vector<bool> controls_single_set;

        // on-off controls
        // 16 channels, each channel has controls [0x40, 0x45] (total 6)
        std::vector<bool> controls_onoff; // 16*6 1 bit resolution :)
        std::vector<bool> controls_onoff_bind;
        std::vector<bool> controls_onoff_set;
        std::vector<double> v2_controls_onoff_last_on_time;
        std::vector<double> v2_controls_onoff_last_off_time;

        // pitch bend
        std::vector<int16_t> pitch_bend; // 16*14 bit resolution
        std::vector<bool> pitch_bend_set;
    };

    class PIUIO;
    class SmxStageDevice;
    class SmxDedicabDevice;

    struct Device {
        size_t id;
        std::string name;
        std::string desc;
        HANDLE handle = INVALID_HANDLE_VALUE;
        DeviceType type = UNKNOWN;
        DeviceInfo info;
        std::mutex *mutex = nullptr;
        std::mutex *mutex_out = nullptr;
        bool updated = true;
        bool output_pending = true;
        bool output_enabled = false;
        DeviceMouseInfo *mouseInfo = nullptr;
        DeviceKeyboardInfo *keyboardInfo = nullptr;
        DeviceHIDInfo *hidInfo = nullptr;
        DeviceMIDIInfo *midiInfo = nullptr;
        SextetDevice *sextetInfo = nullptr;
        PIUIO* piuioDev = nullptr;
        SmxStageDevice *smxstageInfo = nullptr;
        SmxDedicabDevice* smxdedicabInfo = nullptr;
        double input_time = 0.0;
        double input_hz = 0.f;
        double input_hz_max = 0.f;

        // when adding or removing a field, update replace_device_slot to match

        ButtonTiming *button_timing(size_t key) {
            if (type == MOUSE && key < std::size(mouseInfo->key_timing)) {
                return &mouseInfo->key_timing[key];
            }
            if (type == KEYBOARD && key < std::size(keyboardInfo->key_timing)) {
                return &keyboardInfo->key_timing[key];
            }
            if (type == HID) {
                for (auto &group : hidInfo->button_timing) {
                    if (key < group.size()) {
                        return &group[key];
                    }
                    key -= group.size();
                }
            }
            return nullptr;
        }
    };
}
