#include "bi3a_hook.h"

#include <cstddef>
#include <cstdint>

#include "io.h"
#include "misc/eamuse.h"
#include "rawinput/rawinput.h"
#include "util/execexe.h"

namespace games::ddr {
    struct AIO_SCI_COMM {};
    struct AIO_NMGR_IOB5 {};
    struct AIO_IOB5_BI3A_WRFIRM {};
    struct AIO_IOB5_BI3A {
        uint8_t counter = 0;
        uint8_t coins = 0;
        bool coin_pressed = false;
    };

    struct AIO_IOB5_BI3A_DEVSTATUS {
        uint8_t DevConnCounter;
        uint8_t IoCounter;
        uint8_t Reserved0[18];
        uint8_t DeviceCounter;
        uint8_t Reserved1[6];
        uint8_t PulseIn1Count;
        uint8_t PulseIn2Count;
        uint8_t Reserved2[23];
        uint8_t TestButton;
        uint8_t ServiceButton;
        uint8_t Reserved3[594];
    };
    static_assert(sizeof(AIO_IOB5_BI3A_DEVSTATUS) == 648);
    static_assert(offsetof(AIO_IOB5_BI3A_DEVSTATUS, PulseIn1Count) == 27);
    static_assert(offsetof(AIO_IOB5_BI3A_DEVSTATUS, TestButton) == 52);
    static_assert(offsetof(AIO_IOB5_BI3A_DEVSTATUS, ServiceButton) == 53);

    // each side has its own serial port, manager and controller
    static constexpr size_t SIDE_COUNT = 2;
    static constexpr uint32_t BI3A_DEVICE_TYPE = 0xf;
    static constexpr int32_t FIRMWARE_COMPLETE = 1;
    static AIO_IOB5_BI3A_WRFIRM firmware;
    static AIO_SCI_COMM sci[SIDE_COUNT];
    static AIO_NMGR_IOB5 managers[SIDE_COUNT];
    static AIO_IOB5_BI3A controllers[SIDE_COUNT];

    // libaio.dll
    static void (__fastcall *aioSci_Destroy_orig)(AIO_SCI_COMM *) = nullptr;
    static void (__fastcall *aioSci_GetCommStatus_orig)(AIO_SCI_COMM *, void *) = nullptr;
    static void (__fastcall *aioNodeMgr_BeginManage_orig)(AIO_NMGR_IOB5 *) = nullptr;
    static void (__fastcall *aioNodeMgr_Destroy_orig)(AIO_NMGR_IOB5 *) = nullptr;
    static int32_t (__fastcall *aioNodeMgr_GetState_orig)(AIO_NMGR_IOB5 *) = nullptr;
    static bool (__fastcall *aioNodeMgr_IsReady_orig)(AIO_NMGR_IOB5 *, int32_t) = nullptr;
    static bool (__fastcall *aioNodeMgr_IsError_orig)(AIO_NMGR_IOB5 *, int32_t) = nullptr;
    static void (__fastcall *aioNodeCtl_Destroy_orig)(AIO_IOB5_BI3A *) = nullptr;
    static int32_t (__fastcall *aioNodeCtl_GetState_orig)(AIO_IOB5_BI3A *) = nullptr;
    static bool (__fastcall *aioNodeCtl_IsReady_orig)(AIO_IOB5_BI3A *, int32_t) = nullptr;
    static bool (__fastcall *aioNodeCtl_IsError_orig)(AIO_IOB5_BI3A *, int32_t) = nullptr;
    static void (__fastcall *aioNodeCtl_UpdateDevicesStatus_orig)() = nullptr;

    // libaio-iob.dll and libaio-iob5.dll
    static void (__fastcall *aioNCtlIob_GetNodeInfo_orig)(AIO_IOB5_BI3A *, void *) = nullptr;
    static AIO_IOB5_BI3A_WRFIRM *(__fastcall *aioIob5Bi3a_CreateWriteFirmContext_orig)() = nullptr;
    static void (__fastcall *aioIob5Bi3a_DestroyWriteFirmContext_orig)(
            AIO_IOB5_BI3A_WRFIRM *) = nullptr;
    static int32_t (__fastcall *aioIob5Bi3a_WriteFirmGetState_orig)(
            AIO_IOB5_BI3A_WRFIRM *) = nullptr;
    static bool (__fastcall *aioIob5Bi3a_WriteFirmIsCompleted_orig)(int32_t) = nullptr;
    static bool (__fastcall *aioIob5Bi3a_WriteFirmIsError_orig)(int32_t) = nullptr;
    static uint32_t (__fastcall *aioIob5Bi3a_WriteFirmGetDeviceCount_orig)(
            AIO_IOB5_BI3A_WRFIRM *) = nullptr;
    static uint32_t (__fastcall *aioIob5Bi3a_WriteFirmGetDeviceSerialNumber_orig)(
            AIO_IOB5_BI3A_WRFIRM *, uint32_t) = nullptr;
    static AIO_SCI_COMM *(__fastcall *aioIob5Bi3a_OpenSciUsbCdc_orig)(uint64_t) = nullptr;
    static AIO_NMGR_IOB5 *(__fastcall *aioNMgrIob5_Create_orig)(AIO_SCI_COMM *, uint32_t) = nullptr;
    static AIO_IOB5_BI3A *(__fastcall *aioIob5Bi3a_Create_orig)(
            AIO_NMGR_IOB5 *, uint32_t, void *) = nullptr;
    static void (__fastcall *aioIob5Bi3a_GetDeviceStatus_orig)(
            AIO_IOB5_BI3A *, AIO_IOB5_BI3A_DEVSTATUS *) = nullptr;
    static void (__fastcall *aioIob5Bi3a_SetWatchDogTimer_orig)(AIO_IOB5_BI3A *, uint16_t) = nullptr;
    static void (__fastcall *aioIob5Bi3a_AddCounter_orig)(
            AIO_IOB5_BI3A *, uint32_t, uint32_t) = nullptr;
    static void (__fastcall *aioIob5Bi3a_SetOutputData_orig)(
            AIO_IOB5_BI3A *, uint32_t, uint8_t) = nullptr;
    static void (__fastcall *aioIob5Bi3a_SetTapeLedDataLimit_orig)(
            AIO_IOB5_BI3A *, uint32_t, uint8_t, uint8_t) = nullptr;
    static void (__fastcall *aioIob5Bi3a_SetTapeLedDataPart_orig)(
            AIO_IOB5_BI3A *, uint32_t, uint32_t, const uint8_t *, uint32_t, bool) = nullptr;

    template<typename T>
    static bool is_emulated(T *handle, const T (&devices)[SIDE_COUNT]) {
        for (const auto &device : devices) {
            if (handle == &device) {
                return true;
            }
        }
        return false;
    }

    // firmware and device enumeration
    static AIO_IOB5_BI3A_WRFIRM *__fastcall aioIob5Bi3a_CreateWriteFirmContext() {
        return &firmware;
    }

    static void __fastcall aioIob5Bi3a_DestroyWriteFirmContext(AIO_IOB5_BI3A_WRFIRM *ctx) {
        if (ctx != &firmware) {
            aioIob5Bi3a_DestroyWriteFirmContext_orig(ctx);
        }
    }

    static int32_t __fastcall aioIob5Bi3a_WriteFirmGetState(AIO_IOB5_BI3A_WRFIRM *ctx) {
        return ctx == &firmware ? FIRMWARE_COMPLETE : aioIob5Bi3a_WriteFirmGetState_orig(ctx);
    }

    static bool __fastcall aioIob5Bi3a_WriteFirmIsCompleted(int32_t state) {
        return state == FIRMWARE_COMPLETE || aioIob5Bi3a_WriteFirmIsCompleted_orig(state);
    }

    static bool __fastcall aioIob5Bi3a_WriteFirmIsError(int32_t state) {
        return state != FIRMWARE_COMPLETE && aioIob5Bi3a_WriteFirmIsError_orig(state);
    }

    static uint32_t __fastcall aioIob5Bi3a_WriteFirmGetDeviceCount(AIO_IOB5_BI3A_WRFIRM *ctx) {
        return ctx == &firmware ? std::size(sci) : aioIob5Bi3a_WriteFirmGetDeviceCount_orig(ctx);
    }

    static uint32_t __fastcall aioIob5Bi3a_WriteFirmGetDeviceSerialNumber(
            AIO_IOB5_BI3A_WRFIRM *ctx, uint32_t index) {
        return ctx == &firmware ? index :
                aioIob5Bi3a_WriteFirmGetDeviceSerialNumber_orig(ctx, index);
    }

    static AIO_SCI_COMM *__fastcall aioIob5Bi3a_OpenSciUsbCdc(uint64_t serial) {
        // the upper 32 bits identify the device type; the lower 32 hold the enumerated serial
        const auto index = static_cast<uint32_t>(serial);
        if (index < std::size(sci) && (serial >> 32) == BI3A_DEVICE_TYPE) {
            return &sci[index];
        }
        return aioIob5Bi3a_OpenSciUsbCdc_orig(serial);
    }

    static void __fastcall aioSci_Destroy(AIO_SCI_COMM *port) {
        if (!is_emulated(port, sci)) {
            aioSci_Destroy_orig(port);
        }
    }

    static void __fastcall aioSci_GetCommStatus(AIO_SCI_COMM *port, void *status) {
        if (!is_emulated(port, sci)) {
            aioSci_GetCommStatus_orig(port, status);
        }
    }

    // node managers
    static AIO_NMGR_IOB5 *__fastcall aioNMgrIob5_Create(AIO_SCI_COMM *port, uint32_t mode) {
        if (!is_emulated(port, sci)) {
            return aioNMgrIob5_Create_orig(port, mode);
        }
        return &managers[port - sci];
    }

    static void __fastcall aioNodeMgr_BeginManage(AIO_NMGR_IOB5 *mgr) {
        if (!is_emulated(mgr, managers)) {
            aioNodeMgr_BeginManage_orig(mgr);
        }
    }

    static void __fastcall aioNodeMgr_Destroy(AIO_NMGR_IOB5 *mgr) {
        if (!is_emulated(mgr, managers)) {
            aioNodeMgr_Destroy_orig(mgr);
        }
    }

    static int32_t __fastcall aioNodeMgr_GetState(AIO_NMGR_IOB5 *mgr) {
        return is_emulated(mgr, managers) ? 1 : aioNodeMgr_GetState_orig(mgr);
    }

    static bool __fastcall aioNodeMgr_IsReady(AIO_NMGR_IOB5 *mgr, int32_t state) {
        return is_emulated(mgr, managers) || aioNodeMgr_IsReady_orig(mgr, state);
    }

    static bool __fastcall aioNodeMgr_IsError(AIO_NMGR_IOB5 *mgr, int32_t state) {
        return !is_emulated(mgr, managers) && aioNodeMgr_IsError_orig(mgr, state);
    }

    // node controllers
    static AIO_IOB5_BI3A *__fastcall aioIob5Bi3a_Create(
            AIO_NMGR_IOB5 *mgr, uint32_t id, void *settings) {
        if (!is_emulated(mgr, managers)) {
            return aioIob5Bi3a_Create_orig(mgr, id, settings);
        }
        return &controllers[mgr - managers];
    }

    static void __fastcall aioNodeCtl_Destroy(AIO_IOB5_BI3A *node) {
        if (!is_emulated(node, controllers)) {
            aioNodeCtl_Destroy_orig(node);
        }
    }

    static int32_t __fastcall aioNodeCtl_GetState(AIO_IOB5_BI3A *node) {
        return is_emulated(node, controllers) ? 1 : aioNodeCtl_GetState_orig(node);
    }

    static bool __fastcall aioNodeCtl_IsReady(AIO_IOB5_BI3A *node, int32_t state) {
        return is_emulated(node, controllers) || aioNodeCtl_IsReady_orig(node, state);
    }

    static bool __fastcall aioNodeCtl_IsError(AIO_IOB5_BI3A *node, int32_t state) {
        return !is_emulated(node, controllers) && aioNodeCtl_IsError_orig(node, state);
    }

    static void __fastcall aioNodeCtl_UpdateDevicesStatus() {
        RI_MGR->devices_flush_output();
    }

    static void __fastcall aioNCtlIob_GetNodeInfo(AIO_IOB5_BI3A *node, void *info) {
        if (!is_emulated(node, controllers)) {
            aioNCtlIob_GetNodeInfo_orig(node, info);
        }
    }

    static void __fastcall aioIob5Bi3a_GetDeviceStatus(
            AIO_IOB5_BI3A *node, AIO_IOB5_BI3A_DEVSTATUS *status) {
        if (!is_emulated(node, controllers)) {
            return aioIob5Bi3a_GetDeviceStatus_orig(node, status);
        }

        *status = {};
        status->DevConnCounter = 1;
        status->IoCounter = status->DeviceCounter = ++node->counter;

        GameAPI::Buttons::PollContext context;
        auto &buttons = get_buttons();
        const auto pressed = [&](size_t button) {
            return GameAPI::Buttons::getState(RI_MGR, buttons.at(button), &context);
        };

        // each side has its own service switch and swiper; Test and API coins stay on P1
        const bool primary = node == &controllers[0];
        if (primary) {
            status->TestButton = pressed(Buttons::TEST);
            node->coins += eamuse_coin_consume_stock();
        }
        status->ServiceButton = pressed(primary ? Buttons::SERVICE : Buttons::P2_SERVICE);

        // the swiper reports a cumulative pulse count, not a held switch
        const bool coin = pressed(primary ? Buttons::COIN_MECH : Buttons::P2_COIN_MECH);
        if (coin && !node->coin_pressed) {
            ++node->coins;
        }
        node->coin_pressed = coin;
        status->PulseIn1Count = node->coins;
    }

    static void __fastcall aioIob5Bi3a_SetWatchDogTimer(AIO_IOB5_BI3A *node, uint16_t count) {
        if (!is_emulated(node, controllers)) {
            aioIob5Bi3a_SetWatchDogTimer_orig(node, count);
        }
    }

    static void __fastcall aioIob5Bi3a_AddCounter(
            AIO_IOB5_BI3A *node, uint32_t index, uint32_t count) {
        if (!is_emulated(node, controllers)) {
            aioIob5Bi3a_AddCounter_orig(node, index, count);
        }
    }

    static void __fastcall aioIob5Bi3a_SetOutputData(
            AIO_IOB5_BI3A *node, uint32_t pin, uint8_t data) {
        if (!is_emulated(node, controllers)) {
            aioIob5Bi3a_SetOutputData_orig(node, pin, data);
        }
    }

    static void __fastcall aioIob5Bi3a_SetTapeLedDataLimit(AIO_IOB5_BI3A *node, uint32_t channel,
            uint8_t scale, uint8_t limit) {
        if (!is_emulated(node, controllers)) {
            aioIob5Bi3a_SetTapeLedDataLimit_orig(node, channel, scale, limit);
        }
    }

    static void __fastcall aioIob5Bi3a_SetTapeLedDataPart(AIO_IOB5_BI3A *node, uint32_t channel,
            uint32_t offset, const uint8_t *data, uint32_t count, bool reverse) {
        if (!is_emulated(node, controllers)) {
            aioIob5Bi3a_SetTapeLedDataPart_orig(node, channel, offset, data, count, reverse);
        }
    }

    void bi3a_hook_init() {
        constexpr auto aio = "libaio.dll";
        constexpr auto iob = "libaio-iob.dll";
        constexpr auto iob5 = "libaio-iob5.dll";
        execexe::load_library(aio);
        execexe::load_library(iob);
        execexe::load_library(iob5);

#define HOOK_AIO(dll, name) execexe::trampoline(dll, #name, name, &name##_orig)
        HOOK_AIO(aio, aioSci_Destroy);
        HOOK_AIO(aio, aioSci_GetCommStatus);
        HOOK_AIO(aio, aioNodeMgr_BeginManage);
        HOOK_AIO(aio, aioNodeMgr_Destroy);
        HOOK_AIO(aio, aioNodeMgr_GetState);
        HOOK_AIO(aio, aioNodeMgr_IsReady);
        HOOK_AIO(aio, aioNodeMgr_IsError);
        HOOK_AIO(aio, aioNodeCtl_Destroy);
        HOOK_AIO(aio, aioNodeCtl_GetState);
        HOOK_AIO(aio, aioNodeCtl_IsReady);
        HOOK_AIO(aio, aioNodeCtl_IsError);
        HOOK_AIO(aio, aioNodeCtl_UpdateDevicesStatus);
        HOOK_AIO(iob, aioNCtlIob_GetNodeInfo);

        HOOK_AIO(iob5, aioIob5Bi3a_CreateWriteFirmContext);
        HOOK_AIO(iob5, aioIob5Bi3a_DestroyWriteFirmContext);
        HOOK_AIO(iob5, aioIob5Bi3a_WriteFirmGetState);
        HOOK_AIO(iob5, aioIob5Bi3a_WriteFirmIsCompleted);
        HOOK_AIO(iob5, aioIob5Bi3a_WriteFirmIsError);
        HOOK_AIO(iob5, aioIob5Bi3a_WriteFirmGetDeviceCount);
        HOOK_AIO(iob5, aioIob5Bi3a_WriteFirmGetDeviceSerialNumber);
        HOOK_AIO(iob5, aioIob5Bi3a_OpenSciUsbCdc);
        HOOK_AIO(iob5, aioNMgrIob5_Create);
        HOOK_AIO(iob5, aioIob5Bi3a_Create);
        HOOK_AIO(iob5, aioIob5Bi3a_GetDeviceStatus);
        HOOK_AIO(iob5, aioIob5Bi3a_SetWatchDogTimer);
        HOOK_AIO(iob5, aioIob5Bi3a_AddCounter);
        HOOK_AIO(iob5, aioIob5Bi3a_SetOutputData);
        HOOK_AIO(iob5, aioIob5Bi3a_SetTapeLedDataLimit);
        HOOK_AIO(iob5, aioIob5Bi3a_SetTapeLedDataPart);
#undef HOOK_AIO
    }
}
