#include "games/iidx/emulated_camera.h"

// expose the Windows 7 Media Foundation interfaces and their C-style vtables
#ifdef _WIN32_WINNT
#undef _WIN32_WINNT
#endif
#define _WIN32_WINNT 0x0601
#define CINTERFACE

#include <mfobjects.h>
#include <mfidl.h>
#include <cfgmgr32.h>
#include <shlwapi.h>
#include <winioctl.h>
#include <usbioctl.h>
#ifdef _MSC_VER
#include <intrin.h>
#endif
#include <algorithm>
#include <cmath>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "avs/game.h"
#include "games/iidx/iidx.h"
#include "games/iidx/mf_wrappers.h"
#include "hooks/cfgmgr32hook.h"
#include "hooks/setupapihook.h"
#include "util/deferlog.h"
#include "util/detour.h"
#include "util/logging.h"
#include "util/memutils.h"
#include "util/utils.h"

namespace games::iidx {

    // cabinet hardware and camera profiles

    /*
     * cabinet cameras (VID:PID):
     * 288C:0002   480p30 on iidx25-26, 720p30 on iidx27-34
     * 05A3:9230   720p60 on iidx27-34
     * emulate 05A3:9230 only when the webcam advertises native 720p60 MJPEG.
     *
     * expected USB ports (top/front):
     *             LDJ                    TDJ
     * iidx25-26   1/7                    -
     * iidx27-29   1/7 (003)              4/9 (010)
     * iidx30      1/7 (003), 4/9 (012)   4/9 (010)
     * iidx31      4/9 (012)              4/9 (010 JA), 4/3 (010 JB)
     * iidx32-33   4/9 or 4/3 (012)       4/9 (010 JA), 4/3 (010 JB)
     * iidx34      4 (012, top only)      4 (010, top only)
     *
     * iidx32-33 (012) check the SMBIOS Type 2 baseboard product name:
     * Supermicro C7C242-CB-M selects 4/9, Asus H310M-IM-A selects 4/3.
     * unknown boards fall back to the cabinet subtype (LDJ-JI: 4/9).
     * native mode only emulates 4/9 configuration.
     */

    struct CameraProfile {
        const wchar_t *usb_id;
        UINT32 width;
        UINT32 height;
        UINT32 fps;
    };

    static constexpr CameraProfile SD_30 = {L"vid_288c&pid_0002&mi_00", 640, 480, 30};
    static constexpr CameraProfile HD_30 = {SD_30.usb_id, 1280, 720, 30};
    static constexpr CameraProfile HD_60 = {L"vid_05a3&pid_9230&mi_00", 1280, 720, 60};

    // cabinet wiring for each camera position
    struct CameraHardware {
        const char *position;
        DWORD device_instance;
        const char *controller_id;
        ULONG port_003;
        ULONG port_010_012;

        static constexpr char description[] = "USB Composite Device";
    };

    static constexpr CameraHardware TOP_CAMERA {
        .position = "top",
        .device_instance = 0xDEADBEEF,
        .controller_id = "USB\\VEN_1022&DEV_7908",
        .port_003 = 1,
        .port_010_012 = 4,
    };

    static constexpr CameraHardware FRONT_CAMERA {
        .position = "front",
        .device_instance = 0xBEEFDEAD,
        .controller_id = "USB\\VEN_1022&DEV_7914",
        .port_003 = 7,
        .port_010_012 = 9,
    };

    // webcam discovery and profile selection

    struct Webcam {
        std::wstring real_link;
        std::wstring reported_link;
        std::wstring driver_key;
    };

    struct CameraSlot {
        const CameraHardware &hardware;
        Webcam webcam {};
        bool port_logged = false;

        bool registered() const {
            return !webcam.real_link.empty();
        }
    };

    static CameraSlot cameras[] = {{TOP_CAMERA}, {FRONT_CAMERA}};
    static bool should_flip_cams = false;

    // registration serializes slot assignment and probing. hooks only lock published state.
    static std::mutex registration_mutex;
    static std::mutex camera_mutex;

    static decltype(MFEnumDeviceSources) *MFEnumDeviceSources_orig = nullptr;
    static decltype(DeviceIoControl) *DeviceIoControl_orig = nullptr;

    static bool hook_camera_vtable(IMFActivateVtbl *table);

    static constexpr std::wstring_view USB_PREFIX = L"\\\\?\\usb#";

    // \\?\usb#hardware#instance#{guid}\global -> usb\hardware\instance
    static std::wstring device_node(const std::wstring &link) {
        constexpr size_t prefix_length = std::wstring_view(L"\\\\?\\").size();
        auto node = link.substr(prefix_length, link.find(L"#{") - prefix_length);
        std::replace(node.begin(), node.end(), L'#', L'\\');
        return node;
    }

    static bool resolve_usb_device(std::wstring node, std::string &id, std::wstring &driver) {
        // composite cameras expose a video interface below the physical USB device
        DEVINST device;
        if (CM_Locate_DevNodeW(&device, node.data(), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) {
            return false;
        }
        if (StrStrIW(node.c_str(), L"&mi_") && CM_Get_Parent(&device, device, 0) != CR_SUCCESS) {
            return false;
        }

        // the game matches the instance ID; the hub identifies the port by driver key
        char instance[MAX_DEVICE_ID_LEN];
        wchar_t key[MAX_PATH + 1] {};
        ULONG size = MAX_PATH * sizeof(wchar_t);
        if (CM_Get_Device_IDA(device, instance, MAX_DEVICE_ID_LEN, 0) != CR_SUCCESS ||
                CM_Get_DevNode_Registry_PropertyW(device, CM_DRP_DRIVER, nullptr,
                        key, &size, 0) != CR_SUCCESS) {
            return false;
        }
        id = instance;
        driver = key;
        return !driver.empty();
    }

    // protected by registration_mutex across discovery and capture enumerations
    static std::unordered_set<std::wstring> unsupported_links;

    static const CameraProfile *select_profile(const std::wstring &link, bool &probe_failed) {
        // iidx25-26 only recognize the 480p30 profile
        if (!DeviceIoControl_orig) {
            return &SD_30;
        }

        std::vector<double> rates;
        const auto hr = get_native_mjpeg_rates(link.c_str(), HD_60.width, HD_60.height, rates);
        if (FAILED(hr)) {
            log_warning("iidx::cam", "cannot probe {} ({:#x}), reserving as 720p30 fallback",
                    ws2s(link), static_cast<ULONG>(hr));
            probe_failed = true;
            return nullptr;
        }

        // the game's 0.001 fps tolerance excludes 59.94 fps
        const auto supports = [&](const CameraProfile &profile) {
            return std::any_of(rates.begin(), rates.end(), [&](double rate) {
                return std::abs(rate - profile.fps) < 0.001;
            });
        };
        if (supports(HD_60)) {
            return &HD_60;
        }
        if (supports(HD_30)) {
            return &HD_30;
        }

        log_warning("iidx::cam", "skipping {}: no native MJPEG 720p30/60", ws2s(link));
        unsupported_links.insert(link);
        return nullptr;
    }

    struct CameraCandidate {
        IMFActivate *source;
        std::wstring link;
    };

    static void register_camera(CameraSlot &slot, const CameraCandidate &candidate,
            const CameraProfile &profile) {
        const auto &hardware = slot.hardware;
        const auto &[source, link] = candidate;

        // keep the instance and interface suffix intact, even with variable-length serials
        const auto instance = link.find(L'#', USB_PREFIX.size());
        const auto suffix = link.find(L"#{");
        if (instance == std::wstring::npos || suffix == std::wstring::npos ||
                instance + 1 >= suffix) {
            log_warning("iidx::cam", "invalid USB camera link: {}", ws2s(link));
            return;
        }

        // iidx25-26 check the controller ID. iidx27+ follows the physical USB tree.
        Webcam webcam;
        webcam.real_link = link;
        CFGMGR32_HOOK_SETTING setting {};
        setting.device_instance = hardware.device_instance;
        setting.parent_instance = ~setting.device_instance;
        if (!DeviceIoControl_orig) {
            setting.device_id = hardware.controller_id;
        } else if (!resolve_usb_device(device_node(link), setting.device_id, webcam.driver_key)) {
            log_warning("iidx::cam", "cannot resolve USB device: {}", ws2s(link));
            return;
        }

        // use the same hardware ID for the symbolic link and the device node
        webcam.reported_link = std::wstring(USB_PREFIX) + profile.usb_id + link.substr(instance);
        setting.device_node_id = ws2s(device_node(webcam.reported_link));

        // publish the slot once both hooks can identify the webcam
        {
            std::lock_guard lock(camera_mutex);
            if (!hook_camera_vtable(source->lpVtbl)) {
                return;
            }
            cfgmgr32hook_add(setting);
            slot.webcam = std::move(webcam);
        }

        log_info("iidx::cam", "{} camera: {} -> {} (MJPEG {}x{} @ {} fps)",
                hardware.position, ws2s(link), setting.device_node_id,
                profile.width, profile.height, profile.fps);
    }

    static void release_missing_cameras(const std::vector<CameraCandidate> &devices) {
        const auto missing = [&](const std::wstring &link) {
            return std::none_of(devices.begin(), devices.end(), [&](const auto &device) {
                return device.link == link;
            });
        };
        std::erase_if(unsupported_links, missing);

        std::lock_guard lock(camera_mutex);
        for (auto &slot : cameras) {
            if (slot.registered() && missing(slot.webcam.real_link)) {
                cfgmgr32hook_remove(slot.hardware.device_instance);
                slot.webcam = {};
                slot.port_logged = false;
            }
        }
    }

    // a disconnected top camera can leave a gap before a still-active front camera
    static CameraSlot *available_slot(const CameraCandidate &device) {
        CameraSlot *available = nullptr;
        for (auto &slot : cameras) {
            if (slot.webcam.real_link == device.link) {
                std::lock_guard lock(camera_mutex);
                hook_camera_vtable(device.source->lpVtbl);
                return nullptr;
            }
            if (!available && !slot.registered()) {
                available = &slot;
            }
        }
        return available;
    }

    static void assign_cameras(const std::vector<CameraCandidate> &devices) {
        std::vector<const CameraCandidate *> fallbacks;
        for (const auto &device : devices) {
            auto slot = available_slot(device);
            if (!slot || unsupported_links.contains(device.link)) {
                continue;
            }
            bool probe_failed = false;
            if (const auto profile = select_profile(device.link, probe_failed)) {
                register_camera(*slot, device, *profile);
            } else if (probe_failed) {
                fallbacks.push_back(&device);
            }
        }

        // keep enumeration order within each group, including when flipped
        for (const auto device : fallbacks) {
            if (auto slot = available_slot(*device)) {
                register_camera(*slot, *device, HD_30);
            }
        }
    }

    // Media Foundation hooks

    // activation objects can share a table or use a different one on the next enumeration
    using GetAllocatedStringFn = VTBL_TYPE(IMFActivate, GetAllocatedString);
    static std::unordered_map<IMFActivateVtbl *, GetAllocatedStringFn> original_get_strings;

    static HRESULT WINAPI GetAllocatedString_hook(IMFActivate *self, REFGUID key,
            LPWSTR *value, UINT32 *length);

    static HRESULT read_device_string(IMFActivate *source, REFGUID key, LPWSTR *value,
            UINT32 *length) {
        // release the lock before calling into Media Foundation
        GetAllocatedStringFn original;
        {
            std::lock_guard lock(camera_mutex);
            const auto entry = original_get_strings.find(source->lpVtbl);
            original = entry == original_get_strings.end()
                    ? source->lpVtbl->GetAllocatedString : entry->second;
            if (original == GetAllocatedString_hook) {
                log_warning("iidx::cam", "missing original GetAllocatedString for activation table");
                return E_UNEXPECTED;
            }
        }
        return original(source, key, value, length);
    }

    static bool is_game_caller(const void *address) {
        MEMORY_BASIC_INFORMATION caller {};
        return VirtualQuery(address, &caller, sizeof(caller)) &&
                caller.AllocationBase == avs::game::DLL_INSTANCE;
    }

    static HRESULT replace_symbolic_link(LPWSTR *value, UINT32 *length, const std::wstring &link) {
        const auto bytes = (link.size() + 1) * sizeof(wchar_t);
        auto replacement = static_cast<LPWSTR>(CoTaskMemRealloc(*value, bytes));
        if (!replacement) {
            CoTaskMemFree(*value);
            *value = nullptr;
            return E_OUTOFMEMORY;
        }
        *value = replacement;
        memcpy(*value, link.c_str(), bytes);
        if (length) {
            *length = static_cast<UINT32>(link.size());
        }
        return S_OK;
    }

    static HRESULT WINAPI GetAllocatedString_hook(IMFActivate *self, REFGUID key,
            LPWSTR *value, UINT32 *length) {
        const auto result = read_device_string(self, key, value, length);
        if (FAILED(result) || !value || !*value ||
                key != MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK) {
            return result;
        }

        // Media Foundation needs the real link to activate the webcam
#ifdef _MSC_VER
        const auto address = _ReturnAddress();
#else
        const auto address = __builtin_return_address(0);
#endif
        if (!is_game_caller(address)) {
            return result;
        }

        std::lock_guard lock(camera_mutex);
        for (const auto &slot : cameras) {
            if (slot.registered() && slot.webcam.real_link == *value) {
                const auto hr = replace_symbolic_link(value, length, slot.webcam.reported_link);
                return FAILED(hr) ? hr : result;
            }
        }
        return result;
    }

    // caller holds camera_mutex while publishing the original method and installing the hook
    static bool hook_camera_vtable(IMFActivateVtbl *table) {
        if (original_get_strings.contains(table)) {
            return true;
        }

        // MFCORE uses private methods beyond IMFActivate. patch the shared table in place.
        memutils::VProtectGuard guard(&table->GetAllocatedString,
                sizeof(table->GetAllocatedString), PAGE_READWRITE);
        if (guard.is_bad_address()) {
            log_warning("iidx::cam", "could not hook GetAllocatedString");
            return false;
        }
        original_get_strings[table] = table->GetAllocatedString;
        table->GetAllocatedString = GetAllocatedString_hook;
        return true;
    }

    static HRESULT WINAPI MFEnumDeviceSources_hook(IMFAttributes *attributes,
            IMFActivate ***sources, UINT32 *count) {
        const auto result = MFEnumDeviceSources_orig(attributes, sources, count);
        GUID type;
        if (FAILED(result) || FAILED(attributes->lpVtbl->GetGUID(attributes,
                MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, &type)) ||
                type != MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID) {
            return result;
        }

        // filtered or incomplete lists cannot establish that a webcam was disconnected
        std::lock_guard lock(registration_mutex);
        UINT32 attribute_count = 0;
        bool complete = SUCCEEDED(attributes->lpVtbl->GetCount(attributes, &attribute_count)) &&
                attribute_count == 1;
        std::vector<CameraCandidate> devices;

        // -iidxflipcams assigns cameras in reverse enumeration order
        for (UINT32 i = 0; i < *count; ++i) {
            const auto index = should_flip_cams ? *count - i - 1 : i;
            auto source = (*sources)[index];
            LPWSTR value = nullptr;
            UINT32 length = 0;
            if (FAILED(read_device_string(source,
                    MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &value, &length))) {
                complete = false;
                continue;
            }
            if (_wcsnicmp(value, USB_PREFIX.data(), USB_PREFIX.size()) == 0) {
                devices.push_back({source, std::wstring(value, length)});
            }
            CoTaskMemFree(value);
        }
        if (complete) {
            release_missing_cameras(devices);
        }
        assign_cameras(devices);
        return result;
    }

    // USB topology hooks

    static ULONG reported_usb_port(HANDLE hub, ULONG physical_port) {
        // the 003 build also expects 4/9 when the cabinet ROM selects TDJ.
        // iidx27-29: only the 010 build imports NVENC, even without -iidxtdj.
        // iidx30 introduced the 012 build with 4/9 wiring and no NVENC import.
        static const bool use_003_layout =
            !TDJ_MODE &&
            avs::game::is_ext(2019101600, 2022101899) &&
            !detour::iat_find("NvEncodeAPICreateInstance", avs::game::DLL_INSTANCE);

        // query the real port first. the driver key distinguishes two identical webcams.
        struct {
            USB_NODE_CONNECTION_DRIVERKEY_NAME name;
            wchar_t storage[MAX_PATH];
        } key {};
        key.name.ConnectionIndex = physical_port;
        DWORD bytes = 0;
        constexpr auto key_offset = offsetof(USB_NODE_CONNECTION_DRIVERKEY_NAME, DriverKeyName);
        if (!DeviceIoControl_orig(hub, IOCTL_USB_GET_NODE_CONNECTION_DRIVERKEY_NAME,
                &key, sizeof(key), &key, sizeof(key), &bytes, nullptr) ||
                key.name.ActualLength > bytes || bytes > sizeof(key) ||
                key.name.ActualLength < key_offset + 2 * sizeof(wchar_t) ||
                !wmemchr(key.name.DriverKeyName, L'\0',
                        (key.name.ActualLength - key_offset) / sizeof(wchar_t)) ||
                !key.name.DriverKeyName[0]) {
            return physical_port;
        }

        std::lock_guard lock(camera_mutex);
        for (auto &slot : cameras) {
            if (!slot.registered() ||
                    _wcsicmp(slot.webcam.driver_key.c_str(), key.name.DriverKeyName) != 0) {
                continue;
            }

            const auto port = use_003_layout ? slot.hardware.port_003 : slot.hardware.port_010_012;
            if (!slot.port_logged) {
                log_info("iidx::cam", "{} camera: USB port {} -> {}",
                        slot.hardware.position, physical_port, port);
                slot.port_logged = true;
            }
            return port;
        }
        return physical_port;
    }

    static BOOL WINAPI DeviceIoControl_hook(HANDLE hub, DWORD code, void *input, DWORD input_size,
            void *output, DWORD output_size, DWORD *returned, OVERLAPPED *overlapped) {
        const auto result = DeviceIoControl_orig(hub, code, input, input_size, output,
                output_size, returned, overlapped);

        // only inspect completed, synchronous hub queries. both layouts share this header.
        constexpr auto header_size = offsetof(USB_NODE_CONNECTION_INFORMATION_EX, PipeList);
        if (!result || overlapped || !output || !returned ||
                (code != IOCTL_USB_GET_NODE_CONNECTION_INFORMATION_EX &&
                 code != IOCTL_USB_GET_NODE_CONNECTION_INFORMATION) ||
                output_size < header_size || *returned < header_size) {
            return result;
        }

        auto connection = static_cast<USB_NODE_CONNECTION_INFORMATION_EX *>(output);
        if (!connection->DeviceDescriptor.idVendor || connection->DeviceIsHub) {
            return result;
        }

        // change only the returned port, preserving the status of the game's original query
        const auto error = GetLastError();
        connection->ConnectionIndex = reported_usb_port(hub, connection->ConnectionIndex);
        SetLastError(error);
        return result;
    }

    // initialization

    void init_emulated_camera_hook(bool flip_cams) {
        should_flip_cams = flip_cams;
        const auto game = avs::game::DLL_INSTANCE;
        if (!detour::iat_find("MFEnumDeviceSources", game)) {
            log_warning("iidx::cam", "MFEnumDeviceSources unavailable");
            return;
        }

        // iidx27 010 DLL can crash on 4:2:2 MJPEG webcams due to a bug in bm2dx;
        // its NVDEC decoder copies 720 chroma rows from a 720p NV12 surface with only 360.
        if (detour::iat_find("cuvidParseVideoData", game)) {
            constexpr auto warning = "NVDEC camera decoder detected; webcams using 4:2:2 MJPEG "
                                     "may cause the game to crash.";
            constexpr auto workaround = "  * try camhook instead (-iidxcabcams camhook) for this version.";
            log_warning("iidx::cam", "{} {}", warning, workaround);
            deferredlogs::defer_error_messages({warning, workaround});
        }

        // iidx27+ uses these imports to walk the USB tree and needs the real device list
        if (detour::iat_find("SetupDiGetDeviceInstanceIdA", game) &&
                detour::iat_find("SetupDiEnumDeviceInterfaces", game)) {
            DeviceIoControl_orig = detour::iat_try("DeviceIoControl", DeviceIoControl_hook, game);
            if (!DeviceIoControl_orig) {
                log_warning("iidx::cam", "cannot hook DeviceIoControl for USB hub discovery");
                return;
            }
            init_mf_library();
        }

        MFEnumDeviceSources_orig = detour::iat_try(
                "MFEnumDeviceSources", MFEnumDeviceSources_hook, game);
        if (!MFEnumDeviceSources_orig) {
            log_warning("iidx::cam", "could not hook MFEnumDeviceSources");
            return;
        }
        if (DeviceIoControl_orig) {
            init_camera_warmup();
            log_info("iidx::cam", "emulating USB hub camera discovery");
            return;
        }

        // iidx25-26 query the top camera first. SetupAPI alternates addresses on each query.
        log_info("iidx::cam", "emulating SetupAPI camera discovery");
        SETUPAPI_SETTINGS settings {};
        memcpy(settings.property_devicedesc, CameraHardware::description,
                sizeof(CameraHardware::description));
        for (size_t slot = 0; slot < std::size(cameras); ++slot) {
            settings.property_address[slot] = cameras[slot].hardware.port_003;
        }
        setupapihook_add(settings);
    }
}
