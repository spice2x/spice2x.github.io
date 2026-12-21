#include "wine_buttons.h"

#include <setupapi.h>

extern "C" {
#include <hidsdi.h>
}

#include <cstring>
#include <cwchar>
#include <type_traits>
#include <utility>

#include "rawinput/device.h"
#include "util/sysutils.h"

namespace rawinput {
    static_assert(std::is_same_v<UCHAR, unsigned char>);
    static_assert(std::is_same_v<USAGE, unsigned short>);

    namespace {
        // Local ABI definitions for SetupDiGetDevicePropertyW so WinXP targets
        // do not require Vista+ headers or a static setupapi import.
        struct DevPropKey {
            GUID fmtid;
            ULONG pid;
        };

        constexpr ULONG devprop_type_string = 18;

        using SetupDiGetDevicePropertyW_t = BOOL (WINAPI *)(
            HDEVINFO, PSP_DEVINFO_DATA, const DevPropKey *, ULONG *, PBYTE, DWORD, PDWORD, DWORD);

        // GUID_DEVINTERFACE_WINEXINPUT and DEVPKEY_Device_Parent.
        constexpr GUID xi_interface {
            0x6c53d5fd, 0x6480, 0x440f, {0xb6, 0x18, 0x47, 0x67, 0x50, 0xc5, 0xe1, 0xa6}
        };
        constexpr DevPropKey parent_key {
            {0x4340a6c5, 0x93fa, 0x4706, {0x97, 0x2c, 0x7b, 0x64, 0x80, 0x08, 0xa5, 0xa7}}, 8
        };

        SetupDiGetDevicePropertyW_t get_device_property_fn() {
            static const auto fn = []() -> SetupDiGetDevicePropertyW_t {
                HMODULE mod = GetModuleHandleW(L"setupapi.dll");
                if (!mod) {
                    return nullptr;
                }
                return reinterpret_cast<SetupDiGetDevicePropertyW_t>(
                    reinterpret_cast<void *>(GetProcAddress(mod, "SetupDiGetDevicePropertyW")));
            }();
            return fn;
        }

        // HID collection -> WINEXINPUT IG/XI -> common physical device.
        std::wstring parent_bus(HDEVINFO list, SP_DEVINFO_DATA info) {
            const auto get_prop = get_device_property_fn();
            if (!get_prop) {
                return {};
            }
            wchar_t name[256] {};
            for (int i = 0; i < 2; ++i) {
                ULONG type = 0;
                if (!get_prop(list, &info, &parent_key, &type,
                        reinterpret_cast<BYTE *>(name), sizeof(name), nullptr, 0) ||
                        type != devprop_type_string || !name[0]) {
                    return {};
                }
                if (i == 0 && (_wcsnicmp(name, L"WINEXINPUT\\", 11) != 0 ||
                        !SetupDiOpenDeviceInfoW(list, name, nullptr, 0, &info))) {
                    return {};
                }
            }
            return name;
        }

        template<class Visit>
        void enumerate_interfaces(const GUID &id, Visit visit) {
            auto list = SetupDiGetClassDevsW(&id, nullptr, nullptr, DIGCF_DEVICEINTERFACE | DIGCF_PRESENT);
            if (list == INVALID_HANDLE_VALUE) {
                return;
            }
            SP_DEVICE_INTERFACE_DATA iface {};
            iface.cbSize = sizeof(iface);
            for (DWORD i = 0; SetupDiEnumDeviceInterfaces(list, nullptr, &id, i, &iface); ++i) {
                alignas(SP_DEVICE_INTERFACE_DETAIL_DATA_A) BYTE buffer[2048];
                auto *detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_A *>(buffer);
                detail->cbSize = sizeof(*detail);
                SP_DEVINFO_DATA info {};
                info.cbSize = sizeof(info);
                if (SetupDiGetDeviceInterfaceDetailA(list, &iface, detail, sizeof(buffer), nullptr, &info)) {
                    visit(detail->DevicePath, list, info);
                }
            }
            SetupDiDestroyDeviceInfoList(list);
        }

        unsigned button_count(const HIDP_BUTTON_CAPS &buttons) {
            if (buttons.UsagePage != 9 || !buttons.IsRange || buttons.Range.UsageMin != 1 ||
                    buttons.Range.UsageMax <= WineButtons::standard) {
                return 0;
            }
            return buttons.Range.UsageMax > WineButtons::limit ? WineButtons::limit : buttons.Range.UsageMax;
        }

        WineButtons::State extra_buttons(const USAGE *usages, ULONG count, unsigned total) {
            WineButtons::State state;
            for (ULONG i = 0; i < count; ++i) {
                if (usages[i] > WineButtons::standard && usages[i] <= total && usages[i] <= WineButtons::limit) {
                    state.set(usages[i] - 1);
                }
            }
            return state;
        }
    }

    // Keep extra buttons in their own group so IG reports (e.g. turntable
    // movement) cannot clear a held XI button.
    void WineButtons::extend(DeviceHIDInfo &hid, unsigned total) {
        hid.button_states.emplace_back(total - standard, false);
        hid.button_timing.emplace_back(total - standard);
        for (unsigned n = standard + 1; n <= total; ++n) {
            hid.button_caps_names.emplace_back("Button " + std::to_string(n));
        }
    }

    bool WineButtons::update(DeviceHIDInfo &hid, const State &state, double now) {
        auto &extra = hid.button_states.back();
        bool changed = false;
        for (size_t i = 0; i < extra.size(); ++i) {
            const bool pressed = state[i + standard];
            if (extra[i] == pressed) {
                continue;
            }
            extra[i] = pressed;
            hid.button_timing.back()[i].update(pressed, now);
            changed = true;
        }
        return changed;
    }

    std::shared_ptr<WineButtons> WineButtons::open(const std::string &gamepad) {
        if (!sysutils::is_wine() || !get_device_property_fn()) {
            return {};
        }
        GUID hid {};
        HidD_GetHidGuid(&hid);
        std::wstring bus;
        enumerate_interfaces(hid, [&](const char *path, HDEVINFO list, SP_DEVINFO_DATA info) {
            if (_stricmp(path, gamepad.c_str()) == 0) {
                bus = parent_bus(list, info);
            }
        });
        if (bus.empty()) {
            return {};
        }

        // Match the exact parent bus instance so identical controllers
        // without serial numbers are never paired by VID/PID or order.
        std::string sibling;
        bool ambiguous = false;
        enumerate_interfaces(xi_interface, [&](const char *path, HDEVINFO list, SP_DEVINFO_DATA info) {
            if (_wcsicmp(parent_bus(list, info).c_str(), bus.c_str()) != 0) {
                return;
            }
            if (!sibling.empty()) {
                ambiguous = true;
            }
            sibling = path;
        });
        if (ambiguous || sibling.empty()) {
            return {};
        }
        auto reader = std::make_shared<WineButtons>();
        if (!reader->connect(sibling.c_str())) {
            return {};
        }
        return reader;
    }

    void WineButtons::start(PublishCallback publish) {
        worker = std::thread([this, publish = std::move(publish)]() mutable {
            read(std::move(publish));
        });
    }

    WineButtons::~WineButtons() {
        if (worker.joinable()) {
            SetEvent(stop);
            worker.join();
        }
        if (ready) {
            CloseHandle(ready);
        }
        if (stop) {
            CloseHandle(stop);
        }
        if (descriptor) {
            HidD_FreePreparsedData(static_cast<PHIDP_PREPARSED_DATA>(descriptor));
        }
        if (input != INVALID_HANDLE_VALUE) {
            CloseHandle(input);
        }
    }

    bool WineButtons::connect(const char *path) {
        input = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (input == INVALID_HANDLE_VALUE) {
            return false;
        }
        PHIDP_PREPARSED_DATA preparsed = nullptr;
        HIDP_CAPS caps {};
        if (!HidD_GetPreparsedData(input, &preparsed)) {
            return false;
        }
        descriptor = preparsed;
        if (HidP_GetCaps(preparsed, &caps) != HIDP_STATUS_SUCCESS ||
                caps.UsagePage != 1 || (caps.Usage != 4 && caps.Usage != 5) ||
                !caps.InputReportByteLength || !caps.NumberInputButtonCaps) {
            return false;
        }

        USHORT count = caps.NumberInputButtonCaps;
        std::vector<HIDP_BUTTON_CAPS> buttons(count);
        if (HidP_GetButtonCaps(HidP_Input, buttons.data(), &count, preparsed) != HIDP_STATUS_SUCCESS) {
            return false;
        }
        for (USHORT i = 0; i < count; ++i) {
            const auto &cap = buttons[i];
            if (cap.UsagePage != 9) {
                continue;
            }
            // WineBus emits one numbered Button page. Avoid combining
            // overlapping usages from unrelated collections or reports.
            if (total) {
                return false;
            }
            total = button_count(cap);
            if (!total) {
                return false;
            }
            report_id = cap.ReportID;
            usages.resize(cap.Range.UsageMax);
        }
        if (!total) {
            return false;
        }
        report.resize(caps.InputReportByteLength);
        stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        return stop != nullptr && ready != nullptr;
    }

    void WineButtons::read(PublishCallback publish) {
        auto *preparsed = static_cast<PHIDP_PREPARSED_DATA>(descriptor);
        HANDLE events[] { stop, ready };
        State last;
        while (WaitForSingleObject(stop, 0) == WAIT_TIMEOUT) {
            OVERLAPPED operation {};
            operation.hEvent = ready;
            DWORD bytes = 0;
            ResetEvent(ready);
            if (!ReadFile(input, report.data(), static_cast<DWORD>(report.size()), &bytes, &operation)) {
                if (GetLastError() != ERROR_IO_PENDING) {
                    break;
                }
                if (WaitForMultipleObjects(2, events, FALSE, INFINITE) != WAIT_OBJECT_0 + 1) {
                    CancelIo(input);
                    GetOverlappedResult(input, &operation, &bytes, TRUE);
                    break;
                }
                if (!GetOverlappedResult(input, &operation, &bytes, FALSE)) {
                    break;
                }
            }
            if (!bytes) {
                break;
            }
            if (bytes != report.size() || static_cast<UCHAR>(report[0]) != report_id) {
                continue;
            }
            ULONG count = static_cast<ULONG>(usages.size());
            if (HidP_GetUsages(HidP_Input, 9, 0, usages.data(), &count, preparsed, report.data(), bytes)
                    != HIDP_STATUS_SUCCESS) {
                continue;
            }
            const auto state = extra_buttons(usages.data(), count, total);
            if (last != state) {
                publish(state);
            }
            last = state;
        }
        if (last.any()) {
            publish(State{});
        }
    }
}
