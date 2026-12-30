#include <condition_variable>
#include <iostream>
#include <memory>
#include <optional>
#include <ranges>
#include <vector>

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <shlwapi.h>
#include <windows.h>
#include <cfg/configurator.h>

#include "api/modules/capture.h"
#include "acio/acio.h"
#include "acio/icca/icca.h"
#include "acio/mdxf/mdxf.h"
#include "api/controller.h"
#include "api/stream_server.h"
#include "avs/automap.h"
#include "avs/core.h"
#include "avs/ea3.h"
#include "avs/game.h"
#include "build/defs.h"
#include "cfg/spicecfg.h"
#include "cfg/config.h"
#include "cfg/screen_resize.h"
#include "easrv/easrv.h"
#include "external/cardio/cardio_runner.h"
#ifndef NO_SCARD
#include "external/scard/scard.h"
#endif
#include "games/game.h"
#include "games/io.h"
#include "games/bbc/bbc.h"
#include "games/bs/bs.h"
#include "games/ddr/ddr.h"
#include "games/dea/dea.h"
#include "games/drs/drs.h"
#include "games/gitadora/gitadora.h"
#include "games/hpm/hpm.h"
#include "games/iidx/iidx.h"
#include "games/iidx/poke.h"
#ifdef SPICE64
#include "games/iidx/camera.h"
#endif
#include "games/jb/jb.h"
#include "games/mga/mga.h"
#include "games/nost/nost.h"
#include "games/nost/poke.h"
#include "games/popn/popn.h"
#include "games/qma/qma.h"
#include "games/rb/rb.h"
#include "games/rb/touch_debug.h"
#include "games/rf3d/rf3d.h"
#include "games/sc/sc.h"
#include "games/scotto/scotto.h"
#include "games/sdvx/sdvx.h"
#include "games/sdvx/sdvx_live2d.h"
#include "games/shared/printer.h"
#include "games/silentscope/silentscope.h"
#include "games/mfc/mfc.h"
#include "games/ftt/ftt.h"
#include "games/loveplus/loveplus.h"
#include "games/we/we.h"
#include "games/otoca/otoca.h"
#include "games/shogikai/shogikai.h"
#include "games/pcm/pcm.h"
#include "games/onpara/onpara.h"
#include "games/bc/bc.h"
#include "games/ccj/ccj.h"
#include "games/ccj/trackball.h"
#include "games/qks/qks.h"
#include "games/mfg/mfg.h"
#include "games/pc/pc.h"
#include "games/udn/udn.h"
#include "games/cardconnect/cardconnect.h"
#include "games/cardconnect/printer.h"
#include "games/museca/museca.h"
#include "hooks/avshook.h"
#include "hooks/audio/audio.h"
#include "hooks/audio/asio_proxy.h"
#include "hooks/audio/backends/wasapi/downmix.h"
#include "hooks/debughook.h"
#include "hooks/devicehook.h"
#include "hooks/eventlog.h"
#include "hooks/graphics/nvenc_hook.h"
#include "hooks/input/dinput8/hook.h"
#include "hooks/graphics/graphics.h"
#include "hooks/lang.h"
#include "hooks/networkhook.h"
#include "hooks/icmphook_net.h"
#include "hooks/nicspoof.h"
#include "hooks/unisintrhook.h"
#include "launcher/launcher.h"
#include "launcher/logger.h"
#include "launcher/signal.h"
#include "launcher/richpresence.h"
#include "launcher/shutdown.h"
#include "launcher/options.h"
#include "misc/bt5api.h"
#include "misc/device.h"
#include "misc/eamuse.h"
#include "misc/hotkeys.h"
#include "misc/extdev.h"
#include "misc/ami2000.h"
#include "misc/sciunit.h"
#include "misc/sde.h"
#include "misc/wintouchemu.h"
#include "overlay/overlay.h"
#include "overlay/notifications.h"
#include "patcher/patch_manager.h"
#include "overlay/windows/iidx_seg.h"
#include "overlay/windows/obs.h"
#include "rawinput/rawinput.h"
#include "rawinput/touch.h"
#include "reader/reader.h"
#include "sdk/sdk.h"
#include "stubs/stubs.h"
#include "touch/touch.h"
#include "util/cpuutils.h"
#include "util/crypt.h"
#include "util/deferlog.h"
#include "util/fileutils.h"
#include "util/libutils.h"
#include "util/logging.h"
#include "util/peb.h"
#include "util/precise_timer.h"
#include "util/socd_cleaner.h"
#include "util/sysutils.h"
#include "util/tapeled.h"
#include "util/time.h"
#include "util/utils.h"
#include "avs/ssl.h"
#include "nvapi/nvapi.h"
#include "hooks/graphics/nvapi_hook.h"

// std::max
#ifdef max
#undef max
#endif

// constants
static const char *STUBS[] = {"kbt.dll", "kld.dll"};

// general settings
static std::vector<std::string> game_hooks;
static std::vector<std::string> early_hooks;
std::filesystem::path MODULE_PATH;
HANDLE LOG_FILE = INVALID_HANDLE_VALUE;
std::string LOG_FILE_PATH = "";
int LAUNCHER_ARGC = 0;
char **LAUNCHER_ARGV = nullptr;
std::unique_ptr<launcher::Options> LAUNCHER_OPTIONS;

std::mutex CARD_OVERRIDES_LOCK;
std::string CARD_OVERRIDES[2];

// sub-systems
std::unique_ptr<api::Controller> API_CONTROLLER;
std::unique_ptr<api::StreamServer> API_STREAM_SERVER;
std::unique_ptr<rawinput::RawInputManager> RI_MGR;

// trigger NVIDIA Optimus & AMD Enduro High Performance Graphics
extern "C" {
__declspec(dllexport) DWORD NvOptimusEnablement = 0x00000001;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}

static bool check_dll(const std::string &model) {
    if (cfg::CONFIGURATOR_STANDALONE) {
        return fileutils::file_exists(MODULE_PATH / model);
    } else {
        return fileutils::verify_header_pe(MODULE_PATH / model);
    }
}

// invalid sizes must not be treated as an explicit zero (driver minimum)
static std::optional<long> parse_buffer_size(const Option &option) {
    if (!option.is_active()) {
        return std::nullopt;
    }

    char *end;
    errno = 0;
    const auto size = std::strtol(option.value.c_str(), &end, 10);
    if (end == option.value.c_str() || *end || errno == ERANGE || size < 0) {
        log_warning("audio", "ignoring invalid -{}: expected a non-negative buffer size",
                option.get_definition().name);
        return std::nullopt;
    }
    return size;
}

void dump_button_bindings(std::vector<Button> *buttons);
void dump_analog_bindings();

int main(int argc, char *argv[]) {

    // determine startup mode before initializing the exception handler
    LAUNCHER_ARGC = argc;
    LAUNCHER_ARGV = argv;
    cfg::CONFIGURATOR_STANDALONE = launcher::is_configurator(argc, argv);

#if !SPICE_XP
    // detach the private console created by UAC, but leave a shared terminal alone
    if (cfg::CONFIGURATOR_STANDALONE && sysutils::is_running_as_admin()) {
        DWORD pid;
        if (GetConsoleProcessList(&pid, 1) == 1) {
            FreeConsole();
        }
    }
#endif

    // register exception handler and control handler
    launcher::signal::init();

    // start logger
    logger::start();

    // get module path
    MODULE_PATH = libutils::module_file_name(nullptr).parent_path();

    // initialize crypt
    crypt::init();

    // initialize timer
    init_performance_counter();

    // api settings
    bool api_enable = false;
    bool api_pretty = false;
    bool api_debug = false;
    unsigned short api_port = 1337;
    bool api_stream_enable = false;
    std::string api_pass = "";
    std::vector<std::string> api_serial_port;
    std::vector<DWORD> api_serial_baud;

    // attach settings
    bool attach_io = false;
    bool attach_acio = false;
    bool attach_icca = false;
    bool attach_device = false;
    bool attach_extdev = false;
    bool attach_ami2000 = false;
    bool attach_sciunit = false;
    bool attach_cpusbxpkm_printer = false;
    bool attach_iidx = false;
    bool attach_sdvx = false;
    bool attach_jb = false;
    bool attach_rb = false;
    bool attach_shogikai = false;
    bool attach_mga = false;
    bool attach_sc = false;
    bool attach_popn = false;
    bool attach_ddr = false;
    bool attach_gitadora = false;
    bool attach_nostalgia = false;
    bool attach_bbc = false;
    bool attach_hpm = false;
    bool attach_qma = false;
    bool attach_dea = false;
    bool attach_mfc = false;
    bool attach_ftt = false;
    bool attach_bs = false;
    bool attach_loveplus = false;
    bool attach_scotto = false;
    bool attach_rf3d = false;
    bool attach_drs = false;
    bool attach_we = false;
    bool attach_otoca = false;
    bool attach_silentscope = false;
    bool attach_pcm = false;
    bool attach_onpara = false;
    bool attach_bc = false;
    bool attach_ccj = false;
    bool attach_qks = false;
    bool attach_mfg = false;
    bool attach_pc = false;
    bool attach_udn = false;
    bool attach_cardconnect = false;
    bool attach_museca = false;
    bool show_cursor_if_no_touch = false;

    // misc settings
    size_t user_heap_size = 0;
    unsigned short easrv_port = 0;
    bool easrv_maint = true;
    bool easrv_smart = false;
    bool load_stubs = false;
    bool netfix_disable = false;
    bool icmphook_enable = false;
    NicSpoofConfig nicspoof_cfg;
    bool lang_disable = false;
    std::string process_priority_str = "high";
    bool cardio_enabled = false;
    bool peb_print = false;
    bool rich_presence = false;
    bool automap = false;
    bool ssl_disable = false;
    bool dump_sysinfo = true;
    std::vector<std::string> sextet_devices;
    std::optional<rawinput::MidiNoteAlgorithm> midi_algo;

    // parse arguments
    LAUNCHER_OPTIONS = launcher::parse_options(argc, argv, cfg::CONFIGURATOR_STANDALONE);

    // command line override (must be done before merging options with cfg)
    if (LAUNCHER_OPTIONS->OptionConflictResolution.value_bool()) {
        launcher::USE_CMD_OVERRIDE = true;
    }

    // determine config file path - must be done before anything else
    const auto &cfg_path = LAUNCHER_OPTIONS->ConfigurationPath;
    if (cfg_path.is_active()) {
        CONFIG_PATH_OVERRIDE = cfg_path.value_text();
    }

    // detect model used to load option overrides
    auto options_version = launcher::detect_gameversion(
            LAUNCHER_OPTIONS->PathToEa3Config.value,
            LAUNCHER_OPTIONS->PathToBootstrap.value
    );
    if (!options_version.model.empty() && options_version.model.size() < 4) {
        if (options_version.dest.size() == 1) {
            avs::game::DEST[0] = options_version.dest[0];
        }
        if (options_version.spec.size() == 1) {
            avs::game::SPEC[0] = options_version.spec[0];
        }
        if (options_version.rev.size() == 1) {
            avs::game::REV[0] = options_version.rev[0];
        }
        if (options_version.ext.size() == 10) {
            strcpy(avs::game::EXT, options_version.ext.c_str());
        }
        strcpy(avs::game::MODEL, options_version.model.c_str());
        eamuse_autodetect_game();
    }

    // only a detected game needs saved options (including -runas) before elevation
    const auto &game = eamuse_get_game();
    auto options_ptr = LAUNCHER_OPTIONS.get();
    if (!cfg::CONFIGURATOR_STANDALONE || (!game.empty() && Config::getInstance().getStatus())) {
        options_ptr = games::get_options(game);
    }
    auto &options = options_ptr ? *options_ptr : *LAUNCHER_OPTIONS;

#if !SPICE_XP

    {
        // skip elevation only if AutoElevate is explicitly set to "user"
        const bool skip_elevation = options.AutoElevate.is_active() &&
            options.AutoElevate.value_text() == "user";
        if (!skip_elevation && !sysutils::is_running_as_admin()) {
            log_info("launcher", "relaunching with administrator privileges");
            // report failed or declined elevation through the exit code only
            exit(sysutils::relaunch_as_admin(cfg::CONFIGURATOR_STANDALONE));
        }
    }

#endif // !SPICE_XP

    if (cfg::CONFIGURATOR_STANDALONE && !Config::getInstance().getStatus()) {
        log_fatal("launcher", "could not load the configuration file: {}",
                CONFIG_PATH_OVERRIDE.empty() ? "%APPDATA%\\spicetools.xml" : CONFIG_PATH_OVERRIDE);
    }

    // check options
    // TODO: get rid of some booleans here and make use of the options directly
    // -ea, but ignored if -url is set
    if (options.EAmusementEmulation.value_bool() &&
        !options.ServiceURL.is_active()) {
        avs::ea3::URL_SLASH = 1;
        easrv_port = 8080;
    }

    if (options.SmartEAmusement.value_bool()) {
        easrv_smart = true;
    }
    if (options.EAmusementMaintenance.is_active()) {
        easrv_maint = options.EAmusementMaintenance.value_uint32() > 0;
    }
    if (options.spice2x_EAmusementMaintenance.value_bool()) {
        easrv_maint = true;
    }
    if (options.WindowedMode.value_bool()) {
        GRAPHICS_WINDOWED = true;
    }
    if (options.GraphicsForceRefresh.is_active()) {
        GRAPHICS_FORCE_REFRESH = options.GraphicsForceRefresh.value_uint32();
    }
    if (options.FullscreenSubRefreshRate.is_active()) {
        GRAPHICS_FORCE_REFRESH_SUB =
            options.FullscreenSubRefreshRate.value_uint32();
    }
    if (options.GraphicsForceSingleAdapter.value_bool()) {
        GRAPHICS_FORCE_SINGLE_ADAPTER = true;
    }
    if (options.ForceBackBufferCount.is_active()) {
        const auto n = options.ForceBackBufferCount.value_uint32();
        if (n == 2 || n == 3) {
            // user provided 2 => double buffering => 1 back buffer
            // user provided 3 => triple buffering => 2 back buffers
            GRAPHICS_FORCE_VSYNC_BUFFER = n - 1;
        } else {
            log_warning("graphics", "invalid parameter specified for -vsyncbuffer: {}", n);
        }
    }
    if (options.MaximumFrameLatency.is_active()) {
        const auto n = options.MaximumFrameLatency.value_uint32();
        if (1 <= n && n <= 20) {
            GRAPHICS_MAX_FRAME_LATENCY = n;
        } else {
            log_warning("graphics", "invalid -maxframelatency: {} (expected 1-20)", n);
        }
    }
    if (options.spice2x_IIDXNoSub.value_bool()) {
        GRAPHICS_FORCE_SINGLE_ADAPTER = true;
        GRAPHICS_PREVENT_SECONDARY_WINDOWS = true;
    }
    if (options.spice2x_SDVXNoSub.value_bool()) {
        GRAPHICS_FORCE_SINGLE_ADAPTER = true;
        GRAPHICS_PREVENT_SECONDARY_WINDOWS = true;
    }
    if (options.DXDisplayAdapter.is_active() &&
        options.DXDisplayAdapter.value_uint32() != D3DADAPTER_DEFAULT) {
        D3D9_ADAPTER = options.DXDisplayAdapter.value_uint32();

        // when we fix up adapter numbers, we only fix the first adapter, and not any subsequent
        // adapters, so we can't deal with multi-monitor games
        GRAPHICS_FORCE_SINGLE_ADAPTER = true;
    }
    if (options.CaptureCursor.value_bool()) {
        GRAPHICS_CAPTURE_CURSOR = true;
    }
    if (options.ShowCursor.value_bool()) {
        GRAPHICS_SHOW_CURSOR = true;
    }
    if (options.VerboseGraphicsLogging.value_bool()) {
        GRAPHICS_LOG_HRESULT = true;
    }
    if (options.VerboseAVSLogging.value_bool()) {
        hooks::avs::config::LOG = true;
    }
    if (options.AllowEA3Verbose.value_bool()) {
        avs::ea3::EA3_DEBUG_VERBOSE = true;
    }

    std::optional<graphics_orientation> monitor_orientation;
    if (options.spice2x_AutoOrientation.is_active()) {
        monitor_orientation =
            (graphics_orientation)options.spice2x_AutoOrientation.value_uint32();
    } else if (options.AdjustOrientation.value_bool()) {
        monitor_orientation = ORIENTATION_CW;
    }

    std::optional<std::pair<uint32_t, uint32_t>> monitor_resolution;
    if (options.ChangeResolution.is_active()) {
        std::pair<uint32_t, uint32_t> result;
        if (parse_width_height(options.ChangeResolution.value_text(), result)) {
            monitor_resolution = result;
        } else if (!cfg::CONFIGURATOR_STANDALONE) {
            log_fatal("launcher", "failed to parse -changeres");
        }
    }

    if (options.spice2x_NoD3D9DeviceHook.value_bool()) {
        D3D9_DEVICE_HOOK_DISABLE = true;
        // not strictly necessary as it will fail to init anyway, but cleaner to just disable it now
        overlay::ENABLED = false;
        // leaving these on without dx9hooks result in torn state and therefore failure to draw
        GRAPHICS_FORCE_SINGLE_ADAPTER = false;
    }

    if (options.spice2x_NvapiProfile.value_bool() && !cfg::CONFIGURATOR_STANDALONE) {
        nvapi::ADD_PROFILE = true;
    }
    if (options.spice2x_NoNVAPI.value_bool()) {
        nvapi_hook::BYPASS_NVAPI = true;
    }

    if (options.LogLevel.is_active()) {
        avs::core::LOG_LEVEL_CUSTOM = options.LogLevel.value_text();
    }
    for (auto &hook : options.InjectHook.values_text()) {
        std::string buffer;
        std::stringstream stream(hook);
        std::vector<std::string> tokens;
        while (stream >> buffer) {
            game_hooks.push_back(buffer);
        }
    }
    for (auto &hook : options.EarlyInjectHook.values_text()) {
        std::string buffer;
        std::stringstream stream(hook);
        std::vector<std::string> tokens;
        while (stream >> buffer) {
            early_hooks.push_back(buffer);
        }
    }
    if (options.LoadStubs.value_bool()) {
        load_stubs = true;
    }
    if (options.EnableAllIOModules.value_bool()) {
        attach_io = true;
    }
    if (options.EnableACIOModule.value_bool()) {
        attach_acio = true;
    }
    if (options.EnableICCAModule.value_bool()) {
        attach_icca = true;
    }
    if (options.EnableDEVICEModule.value_bool()) {
        attach_device = true;
    }
    if (options.EnableEXTDEVModule.value_bool()) {
        attach_extdev = true;
    }
    if (options.EnableAMI2000Module.value_bool()) {
        attach_ami2000 = true;
    }
    if (options.EnableSCIUNITModule.value_bool()) {
        attach_sciunit = true;
    }
    if (options.EnableDevicePassthrough.value_bool()) {
        hooks::device::ENABLE = false;
    }
    if (options.LoadSoundVoltexModule.value_bool()) {
        attach_sdvx = true;
    }
    if (options.spice2x_SDVXDigitalKnobSensitivity.is_active()) {
        games::sdvx::DIGITAL_KNOB_SENS = (uint8_t)
            options.spice2x_SDVXDigitalKnobSensitivity.value_uint32();
    }
    if (options.spice2x_SDVXAsioDriver.is_active()) {
        games::sdvx::ASIO_DRIVER = options.spice2x_SDVXAsioDriver.value_text();
    }
    if (options.SDVXAsioTwoChannel.value_bool()) {
        WrappedAsio::STEREO_DOWNMIX = WrappedAsio::StereoDownmix::Front;
    }
    if (options.spice2x_SDVXSubPos.is_active()) {
        auto txt = options.spice2x_SDVXSubPos.value_text();
        if (txt == "top") {
            games::sdvx::OVERLAY_POS = games::sdvx::SDVX_OVERLAY_TOP;
        } else if (txt == "center") {
            games::sdvx::OVERLAY_POS = games::sdvx::SDVX_OVERLAY_MIDDLE;
        } else if (txt == "bottomleft") {
            games::sdvx::OVERLAY_POS = games::sdvx::SDVX_OVERLAY_BOTTOM_LEFT;
        } else if (txt == "bottomright") {
            games::sdvx::OVERLAY_POS = games::sdvx::SDVX_OVERLAY_BOTTOM_RIGHT;
        }
        // else - bottom
    }
    if (options.spice2x_SDVXSubRedraw.value_bool()) {
        SUBSCREEN_FORCE_REDRAW = true;
    }
    if (options.SDVXSubMonitorOverride.is_active()) {
        sysutils::SECOND_MONITOR_OVERRIDE = options.SDVXSubMonitorOverride.value_text();
    }
    if (options.LoadIIDXModule.value_bool()) {
        attach_iidx = true;
    }
    if (options.IIDXCameraOrderFlip.value_bool()) {
        games::iidx::FLIP_CAMS = true;
    }

    // resolve camera access even when the IIDX module is disabled
    const auto &camera_access = options.IIDXCabCamAccess.value_text();
    if (options.IIDXCamHook.value_bool() || camera_access == "camhook") {
        games::iidx::CAB_CAMERA_ACCESS = games::iidx::cab_camera_access_mode::camhook;
        if (options.IIDXCamHookOverride.is_active()) {
            games::iidx::TDJ_CAMERA_OVERRIDE = options.IIDXCamHookOverride.value_text();
        }
        if (options.IIDXCamHookRatio.is_active()) {
            games::iidx::TDJ_CAMERA_PREFER_16_9 = options.IIDXCamHookRatio.value_text() != "43";
        }
    } else if (camera_access == "off" || options.IIDXDisableCameras.value_bool()) {
        games::iidx::CAB_CAMERA_ACCESS = games::iidx::cab_camera_access_mode::off;
    } else if (camera_access == "official" || camera_access == "on") {
        games::iidx::CAB_CAMERA_ACCESS = games::iidx::cab_camera_access_mode::official;
    } else if (camera_access == "native" || camera_access == "emulated" ||
            camera_access == "legacy") {
        games::iidx::CAB_CAMERA_ACCESS = games::iidx::cab_camera_access_mode::native;
    } else if (!camera_access.empty() && camera_access != "auto") {
        log_warning("launcher::iidx", "unknown camera access mode: {}", camera_access);
    }

    if (options.IIDXSoundOutputDevice.is_active()) {
        games::iidx::SOUND_OUTPUT_DEVICE = options.IIDXSoundOutputDevice.value_text();
    }
    if (options.IIDXAsioDriver.is_active()) {
        games::iidx::ASIO_DRIVER = options.IIDXAsioDriver.value_text();
    }
    if (options.IIDXTDJMode.value_bool()) {
        games::iidx::TDJ_MODE = true;
    }
    if (options.spice2x_IIDXDigitalTTSensitivity.is_active()) {
        games::iidx::DIGITAL_TT_SENS = (uint8_t)
            options.spice2x_IIDXDigitalTTSensitivity.value_uint32();
    }
    if (options.spice2x_IIDXLDJForce720p.value_bool()) {
        games::iidx::FORCE_720P = true;
    }
    if (options.spice2x_IIDXTDJSubSize.is_active()) {
        games::iidx::SUBSCREEN_OVERLAY_SIZE =
            options.spice2x_IIDXTDJSubSize.value_text();
    }
    if (!cfg::CONFIGURATOR_STANDALONE && options.spice2x_IIDXLEDFontSize.is_active()) {
        overlay::windows::IIDX_SEGMENT_FONT_SIZE =
            options.spice2x_IIDXLEDFontSize.value_uint32();
    }
    if (options.spice2x_IIDXLEDColor.is_active()) {
        overlay::windows::IIDX_SEGMENT_FONT_COLOR =
            options.spice2x_IIDXLEDColor.value_hex64();
    }
    if (options.spice2x_IIDXLEDPos.is_active()) {
        overlay::windows::IIDX_SEGMENT_LOCATION =
            options.spice2x_IIDXLEDPos.value_text();
    }
    if (options.IIDXLEDBorderless.value_bool()) {
        overlay::windows::IIDX_SEGMENT_BORDERLESS = true;
    }
    if (options.spice2x_IIDXNoESpec.value_bool()) {
        games::iidx::DISABLE_ESPEC_IO = true;
    }
    // should come later since this will override a few settings
    if (options.spice2x_IIDXWindowedTDJ.value_bool() ||
        (options.IIDXTDJMode.value_bool() && GRAPHICS_WINDOWED)) {
        games::iidx::TDJ_MODE = true;
        GRAPHICS_WINDOWED = true;
        games::iidx::SCREEN_MODE = "2";
    }
#ifdef SPICE64
    if (options.IIDXRecQuality.is_active()) {
        nvenc_hook::VIDEO_CQP_STRING_OVERRIDE = options.IIDXRecQuality.value_text();
    }
    if (options.IIDXRecDisable.value_bool()) {
        nvenc_hook::FORCE_DISABLE = true;
    }
#endif
    if (options.OtocaCamHook.value_bool()) {
        games::otoca::BYPASS_CAMERA = true;
    }

    if (options.LoadJubeatModule.value_bool()) {
        attach_jb = true;
    }
    if (options.LoadBeatstreamModule.value_bool()) {
        attach_bs = true;
    }
    if (options.LoadReflecBeatModule.value_bool()) {
        attach_rb = true;
    }
    if (options.LoadShogikaiModule.value_bool()) {
        attach_shogikai = true;
    }
    if (options.LoadPopnMusicModule.value_bool()) {
        attach_popn = true;
    }
    if (options.PopnMusicForceHDMode.value_bool()) {
        avs::ea3::PCB_TYPE = 1;
    }
    if (options.PopnMusicForceSDMode.value_bool()) {
        avs::ea3::PCB_TYPE = 0;
    }
    if (options.PopnNoSub.value_bool()) {
        GRAPHICS_FORCE_SINGLE_ADAPTER = true;
        GRAPHICS_PREVENT_SECONDARY_WINDOWS = true;
    }
    if (options.PopnSubMonitorOverride.is_active()) {
        sysutils::SECOND_MONITOR_OVERRIDE = options.PopnSubMonitorOverride.value_text();
    }
    if (options.PopnSubRedraw.value_bool()) {
        SUBSCREEN_FORCE_REDRAW = true;
    }
    if (options.LoadMetalGearArcadeModule.value_bool()) {
        attach_mga = true;
    }
    if (options.LoadGitaDoraModule.value_bool()) {
        attach_gitadora = true;
    }
    if (options.GitaDoraDisableFrameLimiter.value_bool()) {
        games::gitadora::DISABLE_FRAME_LIMITER = true;
    }
    if (options.GitaDoraCabinetType.is_active()) {
        games::gitadora::CAB_TYPE = options.GitaDoraCabinetType.value_uint32();
    }

    // gitadora arena layout
    if (options.GitaDoraArenaSingleWindow.value_bool()) {
        games::gitadora::ARENA_WINDOW_COUNT = 1;
    }
    if (options.GitaDoraArenaWindowLayout.is_active()) {
        const auto window_count = options.GitaDoraArenaWindowLayout.value_text();
        if (window_count == "1") {
            games::gitadora::ARENA_WINDOW_COUNT = 1;
        } else if (window_count == "2") {
            games::gitadora::ARENA_WINDOW_COUNT = 2;
        } else if (window_count == "4") {
            games::gitadora::ARENA_WINDOW_COUNT = 4;
        }
    }

    // gitadora arena sub layout
    if (options.GitaDoraArenaSubLayout.is_active()) {
        const auto text = options.GitaDoraArenaSubLayout.value_text();
        if (text == "landscape") {
            games::gitadora::ARENA_SUBSCREEN_LANDSCAPE = games::gitadora::ArenaSubscreenLandscape::Small;
        } else if (text == "combine") {
            games::gitadora::ARENA_SUBSCREEN_LANDSCAPE = games::gitadora::ArenaSubscreenLandscape::All;
        }
    }

    if (options.GitaDoraWailHold.is_active()) {
        socd::TILT_HOLD_MS = options.GitaDoraWailHold.value_uint32();
    }
    if (options.GitaDoraPickAlgo.is_active()) {
        const auto text = options.GitaDoraPickAlgo.value_text();
        if (text == "legacy") {
            games::gitadora::PICK_ALGO.reset();
        } else if (text == "neutral") {
            games::gitadora::PICK_ALGO = socd::SocdAlgorithm::Neutral;
        } else if (text == "raw") {
            games::gitadora::PICK_ALGO = socd::SocdAlgorithm::None;
        }
    }
    if (options.GitaDoraSubOverlaySize.is_active()) {
        games::gitadora::SUBSCREEN_OVERLAY_SIZE = options.GitaDoraSubOverlaySize.value_text();
    }
    if (options.GitaDoraArenaAsioDriver.is_active()) {
        games::gitadora::ASIO_DRIVER = options.GitaDoraArenaAsioDriver.value_text();
    }
    if (options.GitaDoraArenaRealtekAccess.value_bool()) {
        games::gitadora::ALLOW_REALTEK_AUDIO = true;
    }
    if (options.LoadNostalgiaModule.value_bool()) {
        attach_nostalgia = true;
    }
    if (options.LoadBBCModule.value_bool()) {
        attach_bbc = true;
    }
    if (options.LoadHelloPopnMusicModule.value_bool()) {
        attach_hpm = true;
    }
    if (options.LoadQuizMagicAcademyModule.value_bool()) {
        attach_qma = true;
    }
    if (options.LoadDanceEvolutionModule.value_bool()) {
        attach_dea = true;
    }
    if (options.LoadLovePlusModule.value_bool()) {
        attach_loveplus = true;
    }
    if (options.GitaDoraTwoChannelAudio.value_bool()) {
        games::gitadora::TWOCHANNEL = true;
        WrappedAsio::STEREO_DOWNMIX = WrappedAsio::StereoDownmix::Center;
    }
    if (options.GitaDoraLefty.is_active()) {
        const auto text = options.GitaDoraLefty.value_text();
        if (text == "p1") {
            games::gitadora::P1_LEFTY = true;
        } else if (text == "p2") {
            games::gitadora::P2_LEFTY = true;
        } else if (text == "both") {
            games::gitadora::P1_LEFTY = true;
            games::gitadora::P2_LEFTY = true;
        }
    }
    if (options.LoadDDRModule.value_bool()) {
        attach_ddr = true;
    }
    if (options.LoadMahjongFightClubModule.value_bool()) {
        attach_mfc = true;
    }
    if (options.LoadFutureTomTomModule.value_bool()) {
        attach_ftt = true;
    }
    if (options.LoadScottoModule.value_bool()) {
        attach_scotto = true;
    }
    if (options.LoadRoadFighters3DModule.value_bool()) {
        attach_rf3d = true;
    }
    if (options.LoadDanceRushModule.value_bool()) {
        attach_drs = true;
    }
    if (options.LoadWinningElevenModule.value_bool()) {
        attach_we = true;
    }
    if (options.LoadOtocaModule.value_bool()) {
        attach_otoca = true;
    }
    if (options.LoadChargeMachineModule.value_bool()) {
        attach_pcm = true;
    }
    if (options.LoadOngakuParadiseModule.value_bool()) {
        attach_onpara = true;
    }
    if (options.LoadBusouShinkiModule.value_bool()) {
        attach_bc = true;
    }
    if (options.LoadCCJModule.value_bool()) {
        attach_ccj = true;
    }
    if (options.LoadQKSModule.value_bool()) {
        attach_qks = true;
    }
    if (options.LoadMFGModule.value_bool()) {
        attach_mfg = true;
    }
    if (options.LoadPCModule.value_bool()) {
        attach_pc = true;
    }
    if (options.LoadUDNModule.value_bool()) {
        attach_udn = true;
    }
    if (options.LoadCardConnectModule.value_bool()) {
        attach_cardconnect = true;
    }
    if (options.LoadMusecaModule.value_bool()) {
        attach_museca = true;
    }
    if (options.DDR43Mode.value_bool()) {
        games::ddr::SDMODE = true;
    }
    if (options.DDRSkipCodecRegisteration.value_bool()) {
        games::ddr::NO_CODEC_REGISTRATION = true;
    }
    if (options.LoadSteelChronicleModule.value_bool()) {
        attach_sc = true;
    }
    if (options.DisableNetworkFixes.value_bool()) {
        netfix_disable = true;
    }
    if (options.EnableICMPHook.value_bool()) {
        icmphook_enable = true;
    }
    if (options.EnableNICSpoof.is_active()) {
        const auto &mode = options.EnableNICSpoof.value_text();
        if (mode == "offline" || mode == "/ENABLED") {
            nicspoof_cfg.mode = NicSpoofMode::Offline;
        } else if (mode == "tunnelhost") {
            nicspoof_cfg.mode = NicSpoofMode::TunnelHost;
        } else if (mode == "tunnelclient") {
            nicspoof_cfg.mode = NicSpoofMode::TunnelClient;
        } else {
            log_warning("launcher", "unknown -nicspoof value '{}', ignoring", mode);
        }
    }
    if (nicspoof_cfg.mode != NicSpoofMode::Off) {
        if (options.NICSpoofIP.is_active()) {
            unsigned a = 0, b = 0, c = 0, d = 0;
            char trail = 0;
            const auto &ip = options.NICSpoofIP.value_text();
            if (sscanf(ip.c_str(), "%u.%u.%u.%u%c", &a, &b, &c, &d, &trail) == 4 &&
                    a <= 255 && b <= 255 && c <= 255 && d <= 255) {
                nicspoof_cfg.local_ip = (a << 24) | (b << 16) | (c << 8) | d;
            } else {
                log_warning("launcher", "invalid -nicspoofip '{}'", ip);
            }
        }
        if (options.NICSpoofHostRealIP.is_active()) {
            nicspoof_cfg.hub_host =
                    options.NICSpoofHostRealIP.value_text();
        }
        if (options.NICSpoofPort.is_active()) {
            const uint32_t p =
                    options.NICSpoofPort.value_uint32();
            if (p == 0 || p > 65535) {
                log_warning("launcher", "invalid -nicspoofport {}", p);
            } else {
                nicspoof_cfg.tunnel_port = static_cast<uint16_t>(p);
            }
        }
    }
    if (options.DisableACPHook.value_bool()) {
        lang_disable = true;
    }
    if (options.DisableSignalHandling.value_bool()) {
        launcher::signal::DISABLE = true;
    }
    if (options.DebugCreateFile.value_bool()) {
        DEVICE_CREATEFILE_DEBUG = true;
    }
    if (options.BlockingLogger.value_bool()) {
        logger::BLOCKING = true;
    }
    if (options.OutputPEB.value_bool()) {
        peb_print = true;
    }
    if (options.DumpSystemInfo.is_active()) {
        if (options.DumpSystemInfo.value_text() == "all") {
            rawinput::DUMP_HID_DEVICES_TO_LOG = true;
        } else if (options.DumpSystemInfo.value_text() == "basic") {
            dump_sysinfo = true;
        } else {
            dump_sysinfo = false;
        }
    }
    if (options.EnableBemaniTools5API.value_bool()) {
        BT5API_ENABLED = true;
    }
    if (options.CardIOHIDReaderSupport.value_bool()) {
        cardio_enabled = true;
    }
    if (options.SDVXPrinterEmulation.value_bool()) {
        attach_cpusbxpkm_printer = true;
    }

    // printer overwrite
    if (options.SDVXPrinterOutputOverwrite.value_bool() ||
        options.LovePlusPrinterOutputOverwrite.value_bool() ||
        options.CardConnectPrinterOutputOverwrite.value_bool()) {
        games::shared::PRINTER_OVERWRITE_FILE = true;
    }

    // printer output path
    for (auto &path : options.SDVXPrinterOutputPath.values_text()) {
        games::shared::PRINTER_PATH.push_back(path);
    }
    for (auto &path : options.LovePlusPrinterOutputPath.values_text()) {
        games::shared::PRINTER_PATH.push_back(path);
    }
    for (auto &path : options.CardConnectPrinterOutputPath.values_text()) {
        games::shared::PRINTER_PATH.push_back(path);
    }

    // printer file format
    for (auto &path : options.SDVXPrinterOutputFormat.values_text()) {
        games::shared::PRINTER_FORMAT.push_back(path);
    }
    for (auto &path : options.LovePlusPrinterOutputFormat.values_text()) {
        games::shared::PRINTER_FORMAT.push_back(path);
    }
    for (auto &format : options.CardConnectPrinterOutputFormat.values_text()) {
        games::shared::PRINTER_FORMAT.push_back(format);
    }

    // printer JPG quality
    if (options.SDVXPrinterJPGQuality.is_active()) {
        games::shared::PRINTER_JPG_QUALITY = options.SDVXPrinterJPGQuality.value_uint32();
    } else if (options.LovePlusPrinterJPGQuality.is_active()) {
        games::shared::PRINTER_JPG_QUALITY = options.LovePlusPrinterJPGQuality.value_uint32();
    } else if (options.CardConnectPrinterJPGQuality.is_active()) {
        games::shared::PRINTER_JPG_QUALITY =
            options.CardConnectPrinterJPGQuality.value_uint32();
    }

    // printer output clear
    if (options.SDVXPrinterOutputClear.value_bool() ||
        options.LovePlusPrinterOutputClear.value_bool() ||
        options.CardConnectPrinterOutputClear.value_bool()) {
        games::shared::PRINTER_CLEAR = true;
    }

    if (options.HTTP11.is_active()) {
        avs::ea3::HTTP11 = options.HTTP11.value_uint32();
    }
    if (options.DisableSSL.value_bool()) {
        ssl_disable = true;
    }
    if (options.URLSlash.is_active()) {
        avs::ea3::URL_SLASH = options.URLSlash.value_uint32();
    }
    if (options.spice2x_ProcessPriority.is_active()) {
        process_priority_str = options.spice2x_ProcessPriority.value_text();
    } else if (options.RealtimeProcessPriority.value_bool()) {
        process_priority_str = "realtime";
    }
    if (options.HeapSize.is_active()) {
        user_heap_size = options.HeapSize.value_uint32();
    }
    if (options.DisableAvsVfsDriveMountRedirection.is_active()) {
        hooks::avs::config::DISABLE_VFS_DRIVE_REDIRECTION = true;
    }
    if (options.DisableAvsCache.is_active()) {
        hooks::avs::config::DISABLE_CACHE = true;
    }
    if (options.ScreenResizeConfigPath.is_active()) {
        cfg::SCREEN_RESIZE_CFG_PATH_OVERRIDE =
            options.ScreenResizeConfigPath.value_text();
    }
    if (options.PatchManagerConfigPath.is_active()) {
        patcher::PATCH_MANAGER_CFG_PATH_OVERRIDE =
            options.PatchManagerConfigPath.value_text();
    }
    if (options.PathToAppConfig.is_active()) {
        avs::ea3::APP_PATH = options.PathToAppConfig.value_text();
    }
    if (options.PathToAvsConfig.is_active()) {
        avs::core::CFG_PATH = options.PathToAvsConfig.value_text();
    }
    if (options.PathToEa3Config.is_active()) {
        avs::ea3::CFG_PATH = options.PathToEa3Config.value_text();
    }
    if (options.PathToBootstrap.is_active()) {
        avs::ea3::BOOTSTRAP_PATH = options.PathToBootstrap.value_text();
    }
    if (options.PathToLog.is_active()) {
        avs::core::LOG_PATH = options.PathToLog.value_text();
    }
    if (options.PCBID.is_active()) {
        avs::ea3::PCBID_CUSTOM = options.PCBID.value_text();
    }
    if (options.SOFTID.is_active()) {
        avs::ea3::SOFTID_CUSTOM = options.SOFTID.value_text();
    }
    if (options.ServiceURL.is_active()) {
        avs::ea3::URL_CUSTOM = options.ServiceURL.value_text();
    }
    if (options.PathToModules.is_active()) {
        std::error_code err;

        auto &path = options.PathToModules.value_text();
        auto module_path = std::filesystem::absolute(path, err);

        if (err) {
            if (cfg::CONFIGURATOR_STANDALONE) {
                log_warning("launcher", "failed to resolve module path '{}': {}", path, err.message());
            } else {
                log_fatal("launcher", "failed to resolve module path '{}': {}", path, err.message());
            }
        } else {
            MODULE_PATH = std::move(module_path);
            SetDllDirectoryW(MODULE_PATH.c_str());
        }
    }
    if (options.Player1Card.is_active()) {
        std::lock_guard<std::mutex> lock(CARD_OVERRIDES_LOCK);
        CARD_OVERRIDES[0] = options.Player1Card.value_text();
    }
    if (options.Player2Card.is_active()) {
        std::lock_guard<std::mutex> lock(CARD_OVERRIDES_LOCK);
        CARD_OVERRIDES[1] = options.Player2Card.value_text();
    }
    if (options.Player1PinMacro.is_active()) {
        PIN_MACRO_ENABLED = true;
        PIN_MACRO_VALUES[0] = options.Player1PinMacro.value_text();
    }
    if (options.Player2PinMacro.is_active()) {
        PIN_MACRO_ENABLED = true;
        PIN_MACRO_VALUES[1] = options.Player2PinMacro.value_text();
    }
    if (options.AutoPinMacroTrigger0.is_active()) {
        AUTO_PIN_MACRO_TRIGGER[0] = options.AutoPinMacroTrigger0.value_text();
    }
    if (options.AutoPinMacroTrigger1.is_active()) {
        AUTO_PIN_MACRO_TRIGGER[1] = options.AutoPinMacroTrigger1.value_text();
    }

    for (auto &reader : options.ICCAReaderPort.values_text()) {
        static int reader_id = 0;
        if (reader_id < 2) {
            start_reader_thread(reader, reader_id++);
        } else {
            if (!cfg::CONFIGURATOR_STANDALONE) {
                log_fatal("launcher", "too many readers specified (maximum is 2)");
            }
            break;
        }
    }
    for (auto &sextet : options.SextetStreamPort.values_text()) {
        sextet_devices.emplace_back(sextet);
    }
#ifndef NO_SCARD
    if (options.HIDSmartCard.value_bool()) {
        WINSCARD_CONFIG.cardinfo_callback = eamuse_scard_callback;
        scard_threadstart();
    }
    if (options.HIDSmartCardOrderFlip.value_bool()) {
        WINSCARD_CONFIG.flip_order = true;
    }
    if (options.HIDSmartCardOrderToggle.value_bool()) {
        WINSCARD_CONFIG.toggle_order = true;
    }
    if (options.HIDSmartCardIdConvert.is_active()) {
        const auto text = options.HIDSmartCardIdConvert.value_text();
        if (text == "fix") {
            WINSCARD_CONFIG.add_padding_to_old_cards = true;
        } else if (text == "all") {
            WINSCARD_CONFIG.add_padding_to_old_cards = true;
            WINSCARD_CONFIG.add_padding_to_felica = true;
        }
    }
#endif
    if (options.CardIOHIDReaderOrderFlip.value_bool()) {
        CARDIO_RUNNER_FLIP = true;
    }
    if (options.CardIOHIDReaderOrderToggle.value_bool()) {
        CARDIO_RUNNER_TOGGLE = true;
    }
    if (options.ICCAReaderPortToggle.is_active()) {
        start_reader_thread(options.ICCAReaderPortToggle.value_text(), -1);
    }
    if (!cfg::CONFIGURATOR_STANDALONE && options.IntelSDEFolder.is_active()) {
        sde_init(options.IntelSDEFolder.value_text());
    }
    if (options.AdapterNetwork.is_active()) {
        NETWORK_ADDRESS = options.AdapterNetwork.value_text();
    }
    if (options.AdapterSubnet.is_active()) {
        NETWORK_SUBNET = options.AdapterSubnet.value_text();
    }

    if (options.APITCPPort.is_active()) {
        const auto port = options.APITCPPort.value_uint32();
        if (cfg::CONFIGURATOR_STANDALONE && (port == 0 || port > 65535)) {
            log_warning("launcher", "ignoring invalid API port");
        } else {
            api_enable = true;
            api_port = static_cast<unsigned short>(port);
        }
    }
    if (options.APIPassword.is_active()) {
        api_pass = options.APIPassword.value_text();
    }
    if (options.APISerialPort.is_active()) {
        api_serial_port.push_back(options.APISerialPort.value_text());
    }
    if (options.APISerialBaud.is_active()) {
        api_serial_baud.push_back(options.APISerialBaud.value_uint32());
    }
    if (options.APIPretty.value_bool()) {
        api_pretty = true;
    }
    if (options.APIVerboseLogging.value_bool()) {
        api::LOGGING = true;
    }
    if (options.APIDebugMode.value_bool()) {
        api_debug = true;
    }
    if (options.APIScreenMirrorQuality.is_active()) {
        api::modules::CAPTURE_QUALITY = options.APIScreenMirrorQuality.value_uint32();
    }
    if (options.APIScreenMirrorDivide.is_active()) {
        const auto divide = options.APIScreenMirrorDivide.value_uint32();
        if (divide > 0 || !cfg::CONFIGURATOR_STANDALONE) {
            api::modules::CAPTURE_DIVIDE = divide;
        }
    }
    if (options.APIStreamEnable.value_bool() && !cfg::CONFIGURATOR_STANDALONE) {
        api_stream_enable = true;
    }

    if (options.DisableDebugHooks.value_bool()) {
        debughook::DEBUGHOOK_LOGGING = false;
    }
    if (options.ForceWinTouch.value_bool()) {
        rawinput::touch::DISABLED = true;
    }
    if (options.SDVXForce720p.value_bool()) {
        GRAPHICS_SDVX_FORCE_720 = true;
    }
#ifdef SPICE64
    // only the Live2D-capable SDVX versions are 64-bit, so this whole feature is
    // gated out of 32-bit builds and only armed for SDVX (model KFC).
    if (avs::game::is_model("KFC")) {
        auto live2d = options.SDVXDisableLive2D.value_text();
        if (live2d == "always") {
            GRAPHICS_SDVX_LIVE2D_MODE = SdvxLive2dMode::Always;
        } else if (live2d == "ingame") {
            GRAPHICS_SDVX_LIVE2D_MODE = SdvxLive2dMode::InGame;
            // scene detection runs independently of the SDVX game module
            games::sdvx::live2d_scene_detection_init();
        }
    }
#endif // SPICE64
    if (options.InvertTouchCoordinates.value_bool()) {
        rawinput::touch::INVERTED = true;
    }
    if (options.RawInputTouchAspectRatio.is_active()) {
        auto mode = options.RawInputTouchAspectRatio.value_text();
        if (mode == "on") {
            rawinput::touch::ASPECT_COMPENSATION_MODE = rawinput::touch::AspectMode::On;
        } else if (mode == "off") {
            rawinput::touch::ASPECT_COMPENSATION_MODE = rawinput::touch::AspectMode::Off;
        }
        // "auto" leaves the default (per-game)
    }
    // DisableTouchCardInsert is no longer honored in spice2x
    // if (options.DisableTouchCardInsert.value_bool()) {
    //     SPICETOUCH_CARD_DISABLE = true;
    // }
    if (options.spice2x_TouchCardInsert.value_bool()) {
        SPICETOUCH_CARD_DISABLE = false;
    }
    if (options.ForceTouchEmulation.value_bool()) {
        wintouchemu::FORCE = true;
    }
    if (options.Graphics9On12.value_bool()) {
        GRAPHICS_9_ON_12_STATE = DX9ON12_FORCE_ON;
    }
    if (options.spice2x_Dx9On12.is_active()) {
        auto &name = options.spice2x_Dx9On12.value_text();
        if (name == "0") {
            GRAPHICS_9_ON_12_STATE = DX9ON12_FORCE_OFF;
        } else if (name == "1") {
            GRAPHICS_9_ON_12_STATE = DX9ON12_FORCE_ON;
        }
        // do not explicitly set GRAPHICS_9_ON_12_STATE to default here; must respect
        // legacy Graphics9On12 option from above if set
    }
    if (options.NoLegacy.value_bool() && !cfg::CONFIGURATOR_STANDALONE) {
        rawinput::NOLEGACY = true;
    }
    if (options.RichPresence.value_bool()) {
        rich_presence = true;
    }
    if (options.DiscordAppID.is_active()) {
        richpresence::discord::APPID_OVERRIDE = options.DiscordAppID.value_text();
    }
    if (options.ScreenshotFolder.is_active()) {
        GRAPHICS_SCREENSHOT_DIR = options.ScreenshotFolder.value_text();
    }
    if (options.ScreenshotIncludeOverlay.value_bool()) {
        GRAPHICS_SCREENSHOT_INCLUDE_OVERLAY = true;
    }
    if (options.ScreenshotSubscreens.value_bool()) {
        GRAPHICS_SCREENSHOT_SUBSCREENS = true;
    }
    if (options.DisableColoredOutput.value_bool()) {
        logger::COLOR = false;
    }
    if (options.DisableOverlay.value_bool()) {
        overlay::ENABLED = false;
    }
    if (options.OverlayKeyboardNavigation.value_bool()) {
        overlay::ENABLE_KEYBOARD_NAVIGATION = true;
    }
    if (options.OverlayScaling.is_active() && !cfg::CONFIGURATOR_STANDALONE) {
        const auto val = options.OverlayScaling.value_uint32();
        if (10 <= val && val <= 400 && val != 100) {
            overlay::UI_SCALE_PERCENT = options.OverlayScaling.value_uint32();
        }
    }
    if (options.DisableAudioHooks.value_bool()) {
        hooks::audio::ENABLED = false;
        deferredlogs::defer_error_messages({
            "audio hooks are forcibly disabled by user (-audiohookdisable)",
            "    having hooks disabled means some required audio fixes are not being applied",
            "    if you have audio-related crashes, you should try again after clearing this option"
            });
    }
    if (options.spice2x_DisableVolumeHook.value_bool()) {
        hooks::audio::VOLUME_HOOK_ENABLED = false;
    }
    if (options.DownmixAudioToStereo.is_active()) {
        auto &name = options.DownmixAudioToStereo.value_text();
        hooks::audio::DOWNMIX_ALGORITHM = hooks::audio::Downmix::name_to_algorithm(name.c_str());
    }

    const auto &units = options.AudioBufferSizeUnits.value_text();
    if (!units.empty() && units != "ms" && units != "frames") {
        if (cfg::CONFIGURATOR_STANDALONE) {
            log_warning("audio", "invalid -buffersizeunits: {}, using ms", units);
        } else {
            log_fatal("audio", "invalid -buffersizeunits: expected ms or frames, got {}", units);
        }
    }
    hooks::audio::BUFFER_SIZE_IN_FRAMES = units == "frames";

    hooks::audio::EXCLUSIVE_BUFFER_SIZE = parse_buffer_size(options.AudioExclusiveBuffer);
    WrappedAsio::BUFFER_SIZE_OVERRIDE = parse_buffer_size(options.AsioBufferSize);

    if (options.AsioDownmixToStereo.is_active()) {
        // routes the selected pair onto the device's 2.0 front output; a non-None selection
        // implies force-two-channel (see WrappedAsio::force_two_channels)
        auto &name = options.AsioDownmixToStereo.value_text();
        WrappedAsio::STEREO_DOWNMIX = WrappedAsio::name_to_stereo_downmix(name.c_str());
    }
    if (options.VolumeBoost.is_active()) {
        const double decibels = std::strtod(
            options.VolumeBoost.value_text().c_str(), nullptr);
        if (decibels > 0.0) {
            hooks::audio::VOLUME_BOOST = (float) std::pow(10.0, decibels / 20.0);
        }
    }
    if (options.AudioResample.is_active()) {
        const uint32_t rate = options.AudioResample.value_uint32();
        if (rate > 0) {
            hooks::audio::RESAMPLE_RATE = rate;
        }
    }
    if (options.AudioShared.value_bool()) {
        hooks::audio::WASAPI_COMPATIBILITY_MODE = true;
    }

    if (options.AudioBackend.is_active()) {
        auto &name = options.AudioBackend.value_text();
        if (_stricmp(name.c_str(), "asio") == 0) {
            hooks::audio::USE_ASIO_BACKEND = true;
        } else if (_stricmp(name.c_str(), "waveout") == 0) {
            log_info("launcher", "ignoring obsolete -audiobackend waveout");
        } else if (!cfg::CONFIGURATOR_STANDALONE) {
            log_fatal("launcher", "invalid audio backend: {}", name);
        }
    }

    if (options.AsioDriverId.is_active()) {
        hooks::audio::ASIO_DRIVER_ID = options.AsioDriverId.value_uint32();
    }
    if (options.AsioDriverName.is_active()) {
        hooks::audio::USE_ASIO_BACKEND = true;
        hooks::audio::ASIO_DRIVER_NAME = options.AsioDriverName.value_text();
        // this new option overrides the old one
        hooks::audio::ASIO_DRIVER_ID.reset();
    }

    if (options.EAAutomap.value_bool()) {
        easrv_maint = false;
        automap = true;
        avs::automap::ENABLED = true;
        avs::automap::PATCH = true;
        avs::automap::RESTRICT_NETWORK = true;
        avs::automap::DUMP = true;
    }
    if (options.EANetdump.value_bool()) {
        easrv_maint = false;
        automap = true;
        avs::automap::ENABLED = true;
        avs::automap::PATCH = false;
        avs::automap::RESTRICT_NETWORK = true;
        avs::automap::DUMP = true;
    }
    if (options.GameExecutable.is_active()) {
        avs::game::DLL_NAME = options.GameExecutable.value_text();
    }
    if (options.spice2x_LightsOverallBrightness.is_active()) {
        rawinput::HID_LIGHT_BRIGHTNESS =
            (uint8_t)options.spice2x_LightsOverallBrightness.value_uint32();
    }
    if (options.spice2x_FpsAutoShow.value_bool()) {
        overlay::AUTO_SHOW_FPS = true;
    }
    if (options.spice2x_FpsOpposite.value_bool()) {
        // deprecated flag: equivalent to anchoring the FPS window top-left
        overlay::FPS_LOCATION = overlay::FpsLocation::TopLeft;
    }
    if (options.FpsLocation.is_active()) {
        const auto txt = options.FpsLocation.value_text();
        if (txt == "topright") {
            overlay::FPS_LOCATION = overlay::FpsLocation::TopRight;
        } else if (txt == "topleft") {
            overlay::FPS_LOCATION = overlay::FpsLocation::TopLeft;
        } else if (txt == "bottomleft") {
            overlay::FPS_LOCATION = overlay::FpsLocation::BottomLeft;
        } else if (txt == "bottomright") {
            overlay::FPS_LOCATION = overlay::FpsLocation::BottomRight;
        }
    }
    if (options.spice2x_SubScreenAutoShow.value_bool()) {
        overlay::AUTO_SHOW_SUBSCREEN = true;
    }
    if (options.spice2x_IOPanelAutoShow.value_bool()) {
        overlay::AUTO_SHOW_IOPANEL = true;
    }
    if (options.spice2x_KeypadAutoShow.is_active()) {
        auto s = options.spice2x_KeypadAutoShow.value_uint32();
        switch (s) {
            case 1:
                overlay::AUTO_SHOW_KEYPAD_P1 = true;
                break;
            case 2:
                overlay::AUTO_SHOW_KEYPAD_P2 = true;
                break;
            case 3:
                overlay::AUTO_SHOW_KEYPAD_P1 = true;
                overlay::AUTO_SHOW_KEYPAD_P2 = true;
                break;
        }
    }
    if (options.spice2x_WindowBorder.is_active()) {
        GRAPHICS_WINDOW_STYLE = options.spice2x_WindowBorder.value_uint32();
    }
    if (options.spice2x_WindowSize.is_active()) {
        std::pair<uint32_t, uint32_t> result;
        if (parse_width_height(options.spice2x_WindowSize.value_text(), result)) {
            GRAPHICS_WINDOW_SIZE = result;
        } else if (!cfg::CONFIGURATOR_STANDALONE) {
            log_fatal("launcher", "failed to parse -windowsize");
        }
    }
    if (options.spice2x_WindowPosition.is_active()) {
        GRAPHICS_WINDOW_POS = options.spice2x_WindowPosition.value_text();
    }
    GRAPHICS_WINDOW_ALWAYS_ON_TOP = options.spice2x_WindowAlwaysOnTop.value_bool();
    GRAPHICS_WINDOW_BACKBUFFER_SCALE = options.WindowForceScaling.value_bool();
    GRAPHICS_WINDOW_DISABLE_ROUNDED_CORNERS = options.WindowDisableRoundedCorners.value_bool();
    if (options.GitaDoraWindowedMainMonitor.is_active()) {
        GRAPHICS_GITADORA_MAIN_MONITOR =
            options.GitaDoraWindowedMainMonitor.value_text();
    }
    if (options.GitaDoraWindowedLeftMonitor.is_active()) {
        GRAPHICS_GITADORA_LEFT_MONITOR =
            options.GitaDoraWindowedLeftMonitor.value_text();
    }
    if (options.GitaDoraWindowedRightMonitor.is_active()) {
        GRAPHICS_GITADORA_RIGHT_MONITOR =
            options.GitaDoraWindowedRightMonitor.value_text();
    }
    if (options.GitaDoraWindowedSmallMonitor.is_active()) {
        GRAPHICS_GITADORA_SMALL_MONITOR =
            options.GitaDoraWindowedSmallMonitor.value_text();
    }
    if (options.GitaDoraWindowedSmallSize.is_active()) {
        GRAPHICS_GITADORA_SMALL_SIZE =
            options.GitaDoraWindowedSmallSize.value_text();
    }
    if (options.GitaDoraWindowedSmallPosition.is_active()) {
        GRAPHICS_GITADORA_SMALL_POS =
            options.GitaDoraWindowedSmallPosition.value_text();
    }

    // IIDX/SDVX/Pop'n Windowed Subscreen
    if (options.spice2x_IIDXWindowedSubscreenSize.is_active()) {
        GRAPHICS_WSUB_SIZE = options.spice2x_IIDXWindowedSubscreenSize.value_text();
    } else if (options.SDVXWindowedSubscreenSize.is_active()) {
        GRAPHICS_WSUB_SIZE = options.SDVXWindowedSubscreenSize.value_text();
    } else if (options.PopnWindowedSubscreenSize.is_active()) {
        GRAPHICS_WSUB_SIZE = options.PopnWindowedSubscreenSize.value_text();
    }
    if (options.spice2x_IIDXWindowedSubscreenPosition.is_active()) {
        GRAPHICS_WSUB_POS = options.spice2x_IIDXWindowedSubscreenPosition.value_text();
    } else if (options.SDVXWindowedSubscreenPosition.is_active()) {
        GRAPHICS_WSUB_POS = options.SDVXWindowedSubscreenPosition.value_text();
    } else if (options.PopnWindowedSubscreenPosition.is_active()) {
        GRAPHICS_WSUB_POS = options.PopnWindowedSubscreenPosition.value_text();
    }
    if (options.IIDXWindowedSubscreenBorderless.value_bool() ||
        options.SDVXWindowedSubscreenBorderless.value_bool() ||
        options.PopnWindowedSubscreenBorderless.value_bool()) {
        GRAPHICS_WSUB_BORDERLESS = true;
    }
    if (options.IIDXWindowedSubscreenAlwaysOnTop.value_bool() ||
        options.SDVXWindowedSubscreenAlwaysOnTop.value_bool() ||
        options.PopnWindowedSubscreenAlwaysOnTop.value_bool()) {
        GRAPHICS_WSUB_ALWAYS_ON_TOP = true;
    }
    if (options.IIDXSubMonitorOverride.is_active()) {
        sysutils::SECOND_MONITOR_OVERRIDE = options.IIDXSubMonitorOverride.value_text();
    }

    if (options.spice2x_JubeatLegacyTouch.value_bool()) {
        games::jb::TOUCH_ALGORITHM = games::jb::JubeatTouchAlgorithm::Legacy;
    }
    if (options.JubeatTouchAlgo.is_active()) {
        if (options.JubeatTouchAlgo.value_text() == "accurate") {
            games::jb::TOUCH_ALGORITHM = games::jb::JubeatTouchAlgorithm::AcAccurate;
        } else if (options.JubeatTouchAlgo.value_text() == "legacy") {
            games::jb::TOUCH_ALGORITHM = games::jb::JubeatTouchAlgorithm::Legacy;
        } else if (options.JubeatTouchAlgo.value_text() == "plus") {
            games::jb::TOUCH_ALGORITHM = games::jb::JubeatTouchAlgorithm::Plus;
        } else {
            games::jb::TOUCH_ALGORITHM = games::jb::JubeatTouchAlgorithm::Improved;
        }
    }
    if (options.JubeatTouchDebug.is_active()) {
        auto mode = options.JubeatTouchDebug.value_text();
        if (mode == "none") {
            games::jb::TOUCH_DEBUG_OVERLAY = games::jb::JubeatTouchDebugMode::JbTouchDebugNone;
        } else if (mode == "box") {
            games::jb::TOUCH_DEBUG_OVERLAY = games::jb::JubeatTouchDebugMode::JbTouchDebugBox;
        } else if (mode == "all") {
            games::jb::TOUCH_DEBUG_OVERLAY = games::jb::JubeatTouchDebugMode::JbTouchDebugAll;
        } else {
            games::jb::TOUCH_DEBUG_OVERLAY = games::jb::JubeatTouchDebugMode::JbTouchDebugAuto;
        }
    }

    if (options.JubeatTouchDebounce.is_active()) {
        games::jb::TOUCH_DEBOUNCE_MS =
            options.JubeatTouchDebounce.value_uint32();
    }

    // reflec beat touch emulation
    games::rb::TOUCH_DEBUG_OVERLAY = options.RBTouchDebug.value_bool();
    if (options.spice2x_RBTouchScale.is_active()) {
        games::rb::TOUCH_SCALING = options.spice2x_RBTouchScale.value_uint32();
    }
    // -rbtouchsize is deprecated and ignored; touch emulation always uses the 3x3 model
    if (options.RBTouchPollRate.is_active()) {
        games::rb::TOUCH_POLL_RATE = options.RBTouchPollRate.value_uint32();
    }

    if (options.spice2x_AsioForceUnload.value_bool()) {
        hooks::audio::ASIO_FORCE_UNLOAD_ON_STOP = true;
    }
    if (options.spice2x_DRSDisableTouch.value_bool()) {
        games::drs::DISABLE_TOUCH = true;
    }
    if (options.spice2x_DRSTransposeTouch.value_bool()) {
        games::drs::TRANSPOSE_TOUCH = true;
    }
    if (options.DRSRGBCameraHook.value_bool()) {
        games::drs::RGB_CAMERA_HOOK = true;
    }
    if (options.spice2x_AutoCard.is_active()) {
        const auto text = options.spice2x_AutoCard.value_text();
        if (text == "p1") {
            AUTO_INSERT_CARD[0] = true;
        } else if (text == "p2") {
            AUTO_INSERT_CARD[1] = true;
        } else if (text == "both") {
            AUTO_INSERT_CARD[0] = true;
            AUTO_INSERT_CARD[1] = true;
        }
    }
    if (options.spice2x_LowLatencySharedAudio.value_bool()) {
        hooks::audio::LOW_LATENCY_SHARED_WASAPI = true;
    }
    if (options.spice2x_TapeLedAlgorithm.is_active()) {
        const auto text = options.spice2x_TapeLedAlgorithm.value_text();
        if (text == "off") {
            tapeledutils::TAPE_LED_ALGORITHM = tapeledutils::TAPE_LED_USE_NONE;
        } else if (text == "avg") {
            tapeledutils::TAPE_LED_ALGORITHM = tapeledutils::TAPE_LED_USE_AVERAGE;
        } else if (text == "first") {
            tapeledutils::TAPE_LED_ALGORITHM = tapeledutils::TAPE_LED_USE_FIRST;
        } else if (text == "last") {
            tapeledutils::TAPE_LED_ALGORITHM = tapeledutils::TAPE_LED_USE_LAST;
        }
    }
    if (options.CCJTrackballSensitivity.is_active()) {
        games::ccj::TRACKBALL_SENSITIVITY = (uint8_t)
                options.CCJTrackballSensitivity.value_uint32();
    }
    if (options.CCJMouseTrackball.value_bool()) {
        games::ccj::MOUSE_TRACKBALL = true;
    }
    if (options.CCJMouseTrackballWithToggle.value_bool()) {
        games::ccj::MOUSE_TRACKBALL_USE_TOGGLE = true;
    }
    if (options.BCArgs.is_active()) {
        games::bc::BC_INJECT_ARGS = options.BCArgs.value_text();
    }
    if (options.CCJArgs.is_active()) {
        games::ccj::CCJ_INJECT_ARGS = options.CCJArgs.value_text();
    }
    if (options.QKSArgs.is_active()) {
        games::qks::QKS_INJECT_ARGS = options.QKSArgs.value_text();
    }
    if (options.MFGArgs.is_active()) {
        games::mfg::MFG_INJECT_ARGS = options.MFGArgs.value_text();
    }
    if (options.MFGCabType.is_active()) {
        games::mfg::MFG_CABINET_TYPE = options.MFGCabType.value_text();
    }
    if (options.MFGNoIO.is_active()) {
        games::mfg::MFG_NO_IO = options.MFGNoIO.value_bool();
    }
    if (options.PCArgs.is_active()) {
        games::pc::PC_INJECT_ARGS = options.PCArgs.value_text();
    }
    if (options.PCNoIO.is_active()) {
        games::pc::PC_NO_IO = options.PCNoIO.value_bool();
    }
    if (options.PCKnobMode.value_bool()) {
        games::pc::PC_KNOB_MODE = true;
    }
    if (options.UDNArgs.is_active()) {
        games::udn::UDN_INJECT_ARGS = options.UDNArgs.value_text();
    }
    if (options.UDNNoIO.is_active()) {
        games::udn::UDN_NO_IO = options.UDNNoIO.value_bool();
    }
    if (options.CardConnectArgs.is_active()) {
        games::cardconnect::CARDCONNECT_INJECT_ARGS =
            options.CardConnectArgs.value_text();
    }
    games::cardconnect::PRINTER_DISABLED =
        options.CardConnectNoPrinter.value_bool();
    if (options.CardConnectPrinterDelay.value_bool()) {
        games::cardconnect::PRINTER_SIMULATE_DELAY = true;
    }
    if (options.spice2x_EnableSMXStage.value_bool()) {
        rawinput::ENABLE_SMX_STAGE = true;
    }
    if (options.spice2x_EnableSMXDedicab.value_bool()) {
        rawinput::ENABLE_SMX_DEDICAB = true;
    }
    if (options.InputRequiresFocus.is_active()) {
        const auto &text = options.InputRequiresFocus.value_text();
        if (text == "always") {
            rawinput::NAIVE_REQUIRE_FOCUS = true;
            rawinput::RAWINPUT_REQUIRE_FOCUS = true;
        } else if (text == "never") {
            rawinput::NAIVE_REQUIRE_FOCUS = false;
            rawinput::RAWINPUT_REQUIRE_FOCUS = false;
        }
    }
    if (options.DDRP4IOBufferMode.is_active()) {
        if (options.DDRP4IOBufferMode.value_text() == "thread") {
            acio::MDXF_BUFFER_FILL_MODE = acio::MDXFBufferFillMode::THREAD_MODE;
        } else if (options.DDRP4IOBufferMode.value_text() == "backfill") {
            acio::MDXF_BUFFER_FILL_MODE = acio::MDXFBufferFillMode::BACKFILL_MODE;
        } else if (options.DDRP4IOBufferMode.value_text() == "timestamp") {
            acio::MDXF_BUFFER_FILL_MODE = acio::MDXFBufferFillMode::TIMESTAMP_MODE;
        }
    }

    if (options.MidiAlgoVer.is_active()) {
        if (options.MidiAlgoVer.value_text() == "legacy") {
            midi_algo = rawinput::MidiNoteAlgorithm::LEGACY;
        } else if (options.MidiAlgoVer.value_text() == "v2") {
            midi_algo = rawinput::MidiNoteAlgorithm::V2;
        } else if (options.MidiAlgoVer.value_text() == "v2_drum") {
            midi_algo = rawinput::MidiNoteAlgorithm::V2_DRUM;
        }
        // else - automatic (no value)
    }
    if (cfg::CONFIGURATOR_STANDALONE) {
        // three reasons for this hardcoded value
        //   1) poll rate is tied to framerate in spicecfg, and the software ImGui renderer has
        //      inconsistent framerate, often failing to meet 60fps
        //   2) the default is 20ms which is 1 frame, which is too quick for the user to see
        //   3) to help with binding process
        rawinput::MIDI_NOTE_SUSTAIN = 100;
    } else if (options.MidiNoteSustain.is_active()) {
        rawinput::MIDI_NOTE_SUSTAIN = options.MidiNoteSustain.value_uint32();
    }

    if (options.LovePlusCamEnable.value_bool()) {
        games::loveplus::CAMERA_ENABLE = true;
    }

    if (options.DisableHighResTimer.value_bool()) {
        timeutils::TIMER_HACKS_DISABLE = true;
    }

    if (options.CfgForceSoftwareRender.value_bool()) {
        cfg::CONFIGURATOR_FORCE_SOFTWARE_RENDER = true;
    }

    // OBS WebSocket overlay settings
    if (options.OBSWebSocketEnabled.value_bool()) {
        overlay::windows::OBS_CONTROL_ENABLED = true;
    }
    if (options.OBSWebSocketHost.is_active()) {
        overlay::windows::OBS_CONTROL_HOST = options.OBSWebSocketHost.value_text();
    }
    if (options.OBSWebSocketPort.is_active()) {
        const auto obs_port = options.OBSWebSocketPort.value_uint32();
        if (obs_port > 0 && obs_port <= 65535) {
            overlay::windows::OBS_CONTROL_PORT = static_cast<uint16_t>(obs_port);
        }
    }
    if (options.OBSWebSocketPassword.is_active()) {
        overlay::windows::OBS_CONTROL_PASSWORD = options.OBSWebSocketPassword.value_text();
    }
    if (options.OBSWebSocketDebug.value_bool()) {
        overlay::windows::OBS_CONTROL_DEBUG = true;
    }

    // API debugging
    if (api_debug && !cfg::CONFIGURATOR_STANDALONE) {
        API_CONTROLLER = std::make_unique<api::Controller>(api_port, api_pass, api_pretty);
        for (size_t i = 0; i < std::min(api_serial_port.size(), api_serial_baud.size()); i++) {
            API_CONTROLLER->listen_serial(api_serial_port[i], api_serial_baud[i]);
        }
        while (API_CONTROLLER->server_running) {
            Sleep(100);
        }
        log_fatal("launcher", "API server stopped");
    }

    // delay
    if (!cfg::CONFIGURATOR_STANDALONE) {
        DWORD delayInSeconds = 0;
        if (options.spice2x_DelayByNSeconds.is_active()) {
            delayInSeconds = (DWORD)options.spice2x_DelayByNSeconds.value_uint32();
        } else if (options.DelayBy5Seconds.value_bool()) {
            delayInSeconds = 5;
        }

        if (0 < delayInSeconds) {
            log_info("launcher", "delay by {}ms...", delayInSeconds * 1000);
            Sleep(delayInSeconds * 1000);
        }
    }

    // create log file
    // configurator does not write a log file because it tends to cause the
    // config file to be corrupt...
    if (!cfg::CONFIGURATOR_STANDALONE) {
        avs::core::create_log();
    }

    // log
#if SPICE_XP
    #ifdef SPICE64
        log_info("launcher", "SpiceTools Bootstrap (x64) (spice2x) for WinXP");
    #else
        log_info("launcher", "SpiceTools Bootstrap (x32) (spice2x) for WinXP");
    #endif
#else
    #ifdef SPICE64
        log_info("launcher", "SpiceTools Bootstrap (x64) (spice2x)");
    #else
        // spice.exe and spice_laa.exe share the same compiled objects; the only
        // difference is the large-address-aware bit set at link time. detect it
        // at runtime so the log line stays accurate without a separate compile.
        if (sysutils::is_large_address_aware()) {
            log_info("launcher", "SpiceTools Bootstrap (x32 - Large Address Aware) (spice2x)");
        } else {
            log_info("launcher", "SpiceTools Bootstrap (x32) (spice2x)");
        }
    #endif
#endif

    log_info("launcher", "{}", VERSION_STRING);
    if (sysutils::is_wine()) {
        log_info("launcher", "running under Wine");
    }

    // note: distribution of modified version of this software without providing source is GPLv3 license violation.
    log_info("launcher", "spice2x is free & open source software; if you paid for it, you were scammed");
    log_info("launcher", "visit https://spice2x.github.io to download the latest version for free");

    // log command line arguments
    std::ostringstream arguments;
    for (auto &root_option : options.all()) {
        for (const auto &option : std::array{
                    std::span<const Option>(&root_option, 1),
                    std::span<const Option>(root_option.alternatives),
                } | std::views::join) {
            if (option.is_active()) {
                auto &definition = option.get_definition();

                arguments << "                                      ";
                arguments << "-";

                if (definition.display_name.empty()) {
                    arguments << definition.name;
                } else {
                    arguments << definition.display_name;
                }

                if (definition.type != OptionType::Bool) {
                    arguments << " ";

                    if (definition.sensitive) {
                        arguments << std::string(5, '*');
                    } else {
                        arguments << option.value;
                    }
                }

                arguments << "\n";
            }
        }
    }
    log_info("launcher", "arguments:\n{}", arguments.str());

    // print out conflicts
    size_t conflicts = 0;
    for (const auto &option : options.all()) {
        // InjectHook / EarlyInjectHook accept multiple values, so command line and
        // spicecfg entries are merged rather than conflicting; don't warn about them
        if (&option == &options.InjectHook || &option == &options.EarlyInjectHook) {
            continue;
        }
        // ignore Boolean values
        if (option.get_definition().type == OptionType::Bool) {
            continue;
        }
        if (option.conflicting) {
            conflicts += 1;
            const auto& value = option.get_definition().sensitive ? "*****" : option.value;
            if (launcher::USE_CMD_OVERRIDE) {
                log_warning(
                    "launcher",
                    "multiple values for -{}, command line args take precedence: {}",
                    option.get_definition().name,
                    value);
            } else {
                log_warning(
                    "launcher",
                    "multiple values for -{}, spicecfg values take precedence: {}",
                    option.get_definition().name,
                    value);
            }
        }
    }
    if (conflicts) {
        if (launcher::USE_CMD_OVERRIDE) {
            log_info(
                "launcher",
                "user specified -cmdoverride, therefore command line args took precedence over spicecfg");
        } else {
            log_warning(
                "launcher",
                "spicecfg values take precedence over command line args; to change this behavior, use -cmdoverride");
        }
    }

    if (options.GameExecutable.is_active() && !cfg::CONFIGURATOR_STANDALONE) {
        log_warning(
            "launcher",
            "WARNING - user specified -exec option\n\n\n"
            "!!!                                                             !!!\n"
            "!!! Using -exec option disables all game-specific hooks!        !!!\n"
            "!!! Unless you know exactly what you are doing, clear -exec     !!!\n"
            "!!!   and try again. Using -exec by itself will result in weird !!!\n"
            "!!!   errors and loss of functionality.                         !!!\n"
            "!!!                                                             !!!\n"
            );
        deferredlogs::defer_error_messages({
            "-exec option disables all game-specific hooks and I/O emulation",
            "    you must combine this with other flags or have appropriate arcade hardware",
            "    this also turns off many auto-troubleshooter checks",
            "    which means that this analysis will be incomplete",
            "    you need to manually check the logs for failures"
            });
    }

    if (options.PathToModules.is_active() && !cfg::CONFIGURATOR_STANDALONE) {
        log_warning(
            "launcher",
            "WARNING - user specified -modules option\n\n\n"
            "!!!                                                             !!!\n"
            "!!! Using -modules changes which game DLLs get loaded!          !!!\n"
            "!!! Unless you know exactly what you are doing, clear -modules  !!!\n"
            "!!!   and try again; usually this is accidentally set by users  !!!\n"
            "!!!   without understanding the implications.                   !!!\n"
            "!!!                                                             !!!\n"
            );
        deferredlogs::defer_error_messages({
            "-modules option specified by user",
            "    game DLLs and patches are loaded from that folder instead of the spice folder,",
            "    and it is also prepended to the DLL search path, so dependencies may resolve to",
            "    unexpected copies; instead, clear -modules option and place spice binaries in",
            "    the intended game directory",
            });
    }

    if (launcher::signal::DISABLE && !cfg::CONFIGURATOR_STANDALONE) {
        log_warning(
            "launcher",
            "WARNING - user specified -signaldisable option\n\n\n"
            "!!!                                                              !!!\n"
            "!!! Using -signaldisable option disables all exception handling, !!!\n"
            "!!! which means when the game crashes it will likely just vanish !!!\n"
            "!!! without troubleshooting information in the logs.             !!!\n"
            "!!!                                                              !!!\n"
            );
    }

    if (options.FullscreenResolution.is_active()) {
        std::pair<uint32_t, uint32_t> result;
        if (parse_width_height(options.FullscreenResolution.value_text(), result)) {
            GRAPHICS_FS_CUSTOM_RESOLUTION = result;
        } else if (!cfg::CONFIGURATOR_STANDALONE) {
            log_fatal("launcher", "failed to parse -forceres");
        }
    }

    if (options.FullscreenSubResolution.is_active()) {
        std::pair<uint32_t, uint32_t> result;
        if (parse_width_height(options.FullscreenSubResolution.value_text(), result)) {
            GRAPHICS_FS_CUSTOM_RESOLUTION_SUB = result;
        } else if (!cfg::CONFIGURATOR_STANDALONE) {
            log_fatal("launcher", "failed to parse -forceressub");
        }
    }

    if (options.SDVXFullscreenLandscape.value_bool() && !GRAPHICS_WINDOWED) {
#if SPICE64
        GRAPHICS_FS_ORIENTATION_SWAP = true;
#else
        log_warning("launcher", "-sdvxlandscape is not supported in 32-bit SDVX, ignoring...");
#endif
    }

    if (options.FullscreenOrientationFlip.value_bool() && !GRAPHICS_WINDOWED) {
        GRAPHICS_FS_ORIENTATION_SWAP = true;
    }

    // camhook needs exclusive access to the webcams
    if (!cfg::CONFIGURATOR_STANDALONE &&
            (games::iidx::CAB_CAMERA_ACCESS == games::iidx::cab_camera_access_mode::off ||
             games::iidx::CAB_CAMERA_ACCESS == games::iidx::cab_camera_access_mode::camhook)) {
        log_misc("launcher::iidx", "CONNECT_CAMERA env var set to 0");
        SetEnvironmentVariable("CONNECT_CAMERA", "0");
    }

    if (games::iidx::SOUND_OUTPUT_DEVICE.has_value() &&
        games::iidx::SOUND_OUTPUT_DEVICE.value() != "auto" &&
        !cfg::CONFIGURATOR_STANDALONE) {
        log_info(
            "launcher::iidx",
            "using user-supplied \"{}\" for SOUND_OUTPUT_DEVICE",
            games::iidx::SOUND_OUTPUT_DEVICE.value());
        SetEnvironmentVariable("SOUND_OUTPUT_DEVICE", games::iidx::SOUND_OUTPUT_DEVICE.value().c_str());
    }

    // deleted options
    if (options.OpenKFControl.value_bool() && !cfg::CONFIGURATOR_STANDALONE) {
        log_fatal("launcher", "KFControl has been removed from spice2x; please use an older version.");
    }
    if (options.VREnable.value_bool()) {
        log_warning("launcher", "-vr has been removed from spice2x; ignoring");
    }
    if (options.ExecuteScript.is_active()) {
        log_warning("launcher", "-script has been removed from spice2x; ignoring");
    }

    // disable automatic system/monitor sleep
    if (!SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED)) {
        log_warning("launcher", "could not set thread execution state: {}", GetLastError());
    }

    if (!cfg::CONFIGURATOR_STANDALONE) {

        // set process priority
        cpuutils::set_processor_priority(process_priority_str);

        // set process affinity
        if (options.spice2x_ProcessAffinity.is_active()) {
            uint64_t affinity = options.spice2x_ProcessAffinity.value_hex64();
            cpuutils::set_processor_affinity(affinity, true);

        // efficiency class (but only if no affinity is set)
        } else if (options.spice2x_ProcessorEfficiencyClass.is_active()) {
            const auto eff_class_str =
                options.spice2x_ProcessorEfficiencyClass.value_text();
            if (eff_class_str == "ecores") {
                cpuutils::set_processor_affinity(cpuutils::CpuEfficiencyClass::PreferECores);
            } else if (eff_class_str == "pcores") {
                cpuutils::set_processor_affinity(cpuutils::CpuEfficiencyClass::PreferPCores);
            }
        }

        // initialize nvapi if available
        nvapi::initialize();
        // add application profile to nvcp
        nvapi::set_profile_settings();
        // keep ALT+F4 available during lengthy non-standalone boot
        hotkeys::start();
        // enable subscreen touch emulation
        if (options.spice2x_IIDXEmulateSubscreenKeypadTouch.is_active()) {
            games::iidx::ENABLE_POKE = true;
        }
        if (options.NostalgiaPoke.is_active()) {
            games::nost::ENABLE_POKE = true;
        }
        if (options.NostalgiaTouchMode.is_active()) {
            if (overlay::ENABLED) {
                games::nost::ENABLE_TOUCH_MODE = true;
            } else {
                log_warning(
                    "launcher",
                    "Nostalgia Touch Mode requires the global overlay; ignoring -nosttouch");
            }
        }
    }

    // early hooks
    if (!cfg::CONFIGURATOR_STANDALONE) {
        for (auto &hook : early_hooks) {
            log_info("launcher", "loading early hook DLL {}", hook);
            libutils::print_dll_info(hook);
            HMODULE module;
            if (!(module = libutils::try_library(hook))) {
                log_warning("launcher", "failed to load early hook {}: {}", hook, get_last_error_string());
                deferredlogs::defer_error_messages({
                    fmt::format("failed to load early hook {}:", hook),
                    fmt::format("    {}", get_last_error_string())
                    });
            }
        }
    }

    // auto detect game if not specified
    if (avs::game::DLL_NAME.empty()) {
        bool module_path_tried = false;
        do {

            // IIDX
            if (check_dll("bm2dx.dll")) {
                avs::game::DLL_NAME = "bm2dx.dll";
                attach_io = true;
                attach_iidx = true;
                // automatically show cursor in windowed mode to interact with second window (sub)
                if (GRAPHICS_WINDOWED) {
                    GRAPHICS_SHOW_CURSOR = true;
                }
                break;
            }

            // SDVX
            if (check_dll("soundvoltex.dll")) {
                avs::game::DLL_NAME = "soundvoltex.dll";
                attach_io = true;
                attach_sdvx = true;
#ifdef SPICE64
                debughook::DEBUGHOOK_LOGGING = false;
#endif
                // automatically show cursor in windowed mode to interact with second window (sub)
                if (GRAPHICS_WINDOWED) {
                    GRAPHICS_SHOW_CURSOR = true;
                }
                break;
            }

            // JB
            if (check_dll("jubeat.dll")) {
                avs::game::DLL_NAME = "jubeat.dll";
                attach_io = true;
                attach_jb = true;
                break;
            }

            if (check_dll("jubeat2019.dll")) {
                avs::game::DLL_NAME = "jubeat2019.dll";
                attach_io = true;
                attach_jb = true;
                break;
            }

            // RB
            if (check_dll("reflecbeat.dll")) {
                avs::game::DLL_NAME = "reflecbeat.dll";
                attach_io = true;
                attach_rb = true;
                break;
            }

            // Shogikai
            if (check_dll("shogi_engine.dll")) {
                avs::game::DLL_NAME = "system.dll";
                attach_io = true;
                attach_shogikai = true;
                show_cursor_if_no_touch = true;
                break;
            }

            // PCM & MGA
            if (check_dll("launch.dll")) {
                avs::game::DLL_NAME = "launch.dll";
                attach_io = true;

                // MGA uses ESS while PCM does not
                if (check_dll("ess.dll")) {
                    attach_mga = true;
                } else {
                    attach_pcm = true;
                }

                break;
            }

            // DEA
            if (check_dll("arkkdm.dll")) {
                avs::game::DLL_NAME = "arkkdm.dll";
                attach_io = true;
                attach_dea = true;

                // the game is windowed by default unless we set the env
                if (GRAPHICS_WINDOWED) {
                    GRAPHICS_WINDOWED = false;
                } else {
                    SetEnvironmentVariable("DAMAC_VIEWER_FULLSCREEN", "0");
                }

                break;
            }

            // BS
            if (check_dll("beatstream.dll")) {
                avs::game::DLL_NAME = "beatstream.dll";
                attach_io = true;
                attach_bs = true;

                // game crash fix
                easrv_maint = false;
                show_cursor_if_no_touch = true;
                break;
            }

            // RF3D
            if (check_dll("jgt.dll")) {
                avs::game::DLL_NAME = "jgt.dll";
                attach_io = true;
                attach_rf3d = true;
                break;
            }

            // MUSECA
            if (check_dll("museca.dll")) {
                avs::game::DLL_NAME = "museca.dll";
                attach_io = true;
                attach_museca = true;
                break;
            }

            // pop'n Lapistoria/eclale/UsaNeko/peace
            if (check_dll("popn22.dll")) {
                avs::game::DLL_NAME = "popn22.dll";
                attach_io = true;
                attach_popn = true;
                break;
            }

            // pop'n Sunny Park
            if (check_dll("popn21.dll")) {
                avs::game::DLL_NAME = "popn21.dll";
                attach_io = true;
                attach_popn = true;
                break;
            }

            // pop'n Fantasia
            if (check_dll("popn20.dll")) {
                avs::game::DLL_NAME = "popn20.dll";
                attach_io = true;
                attach_popn = true;
                break;
            }

            // pop'n Tune Street
            if (check_dll("popn19.dll")) {
                avs::game::DLL_NAME = "popn19.dll";
                attach_io = true;
                attach_popn = true;
                break;
            }

            // DDR Ace/A20 (bio2)
            if (check_dll("arkmdxbio2.dll")) {
                avs::game::DLL_NAME = "arkmdxbio2.dll";
                attach_io = true;
                attach_ddr = true;
                break;
            }

            // DDR Ace/A20 (p3io)
            if (check_dll("arkmdxp3.dll")) {
                avs::game::DLL_NAME = "arkmdxp3.dll";
                attach_io = true;
                attach_ddr = true;
                break;
            }

            // DDR Ace/A20 (p4io)
            if (check_dll("arkmdxp4.dll")) {
                avs::game::DLL_NAME = "arkmdxp4.dll";
                attach_io = true;
                attach_ddr = true;
                break;
            }

            // DDR 2013/2014 (old cabinets)
            if (check_dll("mdxja_945.dll")) {
                avs::game::DLL_NAME = "mdxja_945.dll";
                attach_io = true;
                attach_ddr = true;
                break;
            }

            // DDR 2013/2014 (white cabinet)
            if (check_dll("mdxja_hm65.dll")) {
                avs::game::DLL_NAME = "mdxja_hm65.dll";
                attach_io = true;
                attach_ddr = true;
                break;
            }

            // DDR X2/X3
            if (check_dll("ddr.dll")) {
                avs::game::DLL_NAME = "ddr.dll";
                attach_io = true;
                attach_ddr = true;
                break;
            }

            // GitaDora
            if (check_dll("gdxg.dll")) {
                avs::game::DLL_NAME = "gdxg.dll";
                attach_io = true;
                attach_device = true;
                attach_extdev = true;
                attach_ami2000 = true;
                attach_gitadora = true;
                break;
            }

            // Nostalgia
            if (check_dll("nostalgia.dll")) {
                avs::game::DLL_NAME = "nostalgia.dll";
                attach_io = true;
                attach_nostalgia = true;
                show_cursor_if_no_touch = true;
                break;
            }

            // Bishi Bashi Channel
            if (check_dll("bsch.dll")) {
                avs::game::DLL_NAME = "bsch.dll";
                attach_io = true;
                attach_bbc = true;
                break;
            }

            if (check_dll("popn.dll")) {
                avs::game::DLL_NAME = "popn.dll";
                attach_io = true;

                if (check_dll("libaio-iob2_video.dll")) {
                    // pop'n music (pika cabinet)
                    attach_popn = true;
                    // automatically show cursor in windowed mode to interact with second window (sub)
                    if (GRAPHICS_WINDOWED) {
                        GRAPHICS_SHOW_CURSOR = true;
                    }
                } else {
                    // HELLO! Pop'n Music
                    attach_hpm = true;
                }
                break;
            }

            // Quiz Magic Academy
            if (check_dll("client.dll")) {
                avs::game::DLL_NAME = "client.dll";
                attach_io = true;
                attach_qma = true;
                break;
            }

            // LovePlus
            if (check_dll("arkklp.dll")) {
                avs::game::DLL_NAME = "arkklp.dll";
                attach_io = true;
                attach_loveplus = true;
                attach_cpusbxpkm_printer = true;
                break;
            }

            // Steel Chronicle
            if (check_dll("arkkgg.dll")) {
                avs::game::DLL_NAME = "arkkgg.dll";
                attach_io = true;
                attach_sc = true;
                easrv_maint = false;
                break;
            }

            // Mahjong Fight Club
            if (check_dll("allinone.dll")) {
                avs::game::DLL_NAME = "system.dll";
                attach_io = true;
                attach_mfc = true;
                break;

            // Mahjong Fight Club - 2025?
            // they removed allinone.dll and moved i/o into system.dll
            } else if (check_dll("system.dll") && fileutils::file_exists("data/mfc.ini")) {
                avs::game::DLL_NAME = "system.dll";
                attach_io = true;
                attach_mfc = true;
                break;
            }

            // FutureTomTom
            if (check_dll("arkmmd.dll")) {
                avs::game::DLL_NAME = "arkmmd.dll";
                attach_io = true;
                attach_ftt = true;

                // the game is windowed by default unless we set the env
                if (!GRAPHICS_WINDOWED) {
                    SetEnvironmentVariable("DAMAC_VIEWER_FULLSCREEN", "0");
                }

                break;
            }

            // Scotto
            if (check_dll("scotto.dll")) {
                avs::game::DLL_NAME = "scotto.dll";
                attach_io = true;
                attach_scotto = true;
                break;
            }

            // TsumTsum
            if (check_dll("arko26.dll")) {
                avs::game::DLL_NAME = "arko26.dll";
                attach_io = true;
                break;
            }

            // DANCERUSH
            if (check_dll("superstep.dll")) {
                avs::game::DLL_NAME = "superstep.dll";
                attach_io = true;
                attach_drs = true;
                break;
            }

            // Winning Eleven 2012
            if (check_dll("weac12_bootstrap_release.dll")) {
                avs::game::DLL_NAME = "weac12_bootstrap_release.dll";
                attach_io = true;
                attach_we = true;
                break;
            }

            // Winning Eleven 2014
            if (check_dll("arknck.dll")) {
                avs::game::DLL_NAME = "arknck.dll";
                attach_io = true;
                attach_we = true;
                show_cursor_if_no_touch = true;
                break;
            }

            // Otoca D'or
            if (check_dll("arkkep.dll")) {
                avs::game::DLL_NAME = "arkkep.dll";
                attach_io = true;
                attach_otoca = true;
                break;
            }

            // Silent Scope: Bone Eater
            if (check_dll("arkndd.dll")) {
                avs::game::DLL_NAME = "arkndd.dll";
                attach_io = true;
                attach_silentscope = true;
                break;
            }

            // Ongaku Paradise
            if (check_dll("arkjc9.dll")) {
                avs::game::DLL_NAME = "arkjc9.dll";
                attach_io = true;
                attach_onpara = true;
                break;
            }

            // Chase Chase Jokers
            if (check_dll("kamunity.dll") && fileutils::file_exists("game/chaseproject.exe")) {
                avs::game::DLL_NAME = "kamunity.dll";
                attach_io = true;
                attach_ccj = true;
                show_cursor_if_no_touch = true;
                break;
            }

            // QuizKnock STADIUM
            if (check_dll("kamunity.dll") && fileutils::file_exists("game/uks.exe")) {
                avs::game::DLL_NAME = "kamunity.dll";
                attach_io = true;
                attach_qks = true;
                show_cursor_if_no_touch = true;
                break;
            }

            // Mahjong Fight Girl
            if (check_dll("kamunity.dll") && fileutils::dir_exists("game/MFGClient_Data")) {
                avs::game::DLL_NAME = "kamunity.dll";
                attach_io = true;
                attach_mfg = true;
                launcher::signal::USE_VEH_WORKAROUND = true;
                show_cursor_if_no_touch = true;
                break;
            }

            // Polaris Chord
            if (check_dll("kamunity.dll") && fileutils::file_exists("game/svm.exe")) {
                avs::game::DLL_NAME = "kamunity.dll";
                attach_io = true;
                attach_pc = true;
                launcher::signal::USE_VEH_WORKAROUND = true;
                show_cursor_if_no_touch = true;
                break;
            }

            // Dance Dance Revolution (Unity)
            if (check_dll("kamunity.dll") && fileutils::dir_exists(games::ddr::UNITY_DATA_DIR)) {
                avs::game::DLL_NAME = "kamunity.dll";
                attach_io = true;
                attach_ddr = true;
                launcher::signal::USE_VEH_WORKAROUND = true;
                show_cursor_if_no_touch = true;
                break;
            }

            // DANCE aROUND
            if (check_dll("kamunity.dll") && fileutils::dir_exists("game/dancearound_Data")) {
                avs::game::DLL_NAME = "kamunity.dll";
                attach_io = true;
                attach_udn = true;
                launcher::signal::USE_VEH_WORKAROUND = true;
                show_cursor_if_no_touch = true;
                break;
            }

            // Card Connect
            if (check_dll("kamunity.dll") && fileutils::file_exists("game/tcs.exe")) {
                avs::game::DLL_NAME = "kamunity.dll";
                attach_io = true;
                attach_cardconnect = true;
                break;
            }

            // Busou Shinki: Armored Princess Battle Conductor
            if (check_dll("kamunity.dll") && fileutils::file_exists("game/bsac_app.exe")) {
                avs::game::DLL_NAME = "kamunity.dll";
                attach_io = true;
                attach_bc = true;
                show_cursor_if_no_touch = true;
                break;
            }

            // try module path
            if (!module_path_tried) {
                module_path_tried = true;

                MODULE_PATH /= "modules";
                SetDllDirectoryW(MODULE_PATH.c_str());

                MODULE_PATH /= "";

                continue;
            }

            // usage error
            if (!cfg::CONFIGURATOR_STANDALONE) {
                log_warning(
                    "launcher",
                    "module auto detection failed!\n\n"
                    "This usually means one of the following:\n\n"
                    "  1. You put spice executables in the wrong place, or\n"
                    "  2. XML files in prop directory are malformed or missing, or\n"
                    "  3. You passed in invalid options (do not specify -exec or -modules if you don't know what you're doing)\n\n"
                );

                log_fatal("launcher", "module auto detection failed, see log.txt for troubleshooting");
            }
            break;

        } while (true);
    }

    // set error mode to show all errors
    SetErrorMode(0);

    // set the AVS heap size to a default value varying by game
    avs::core::set_default_heap_size(avs::game::DLL_NAME);

    // load the games
    std::vector<games::Game *> games;
    if (attach_popn) {
        games.push_back(new games::popn::POPNGame());
    }
    if (attach_bbc) {
        avs::core::set_default_heap_size("bsch.dll");
        games.push_back(new games::bbc::BBCGame());
    }
    if (attach_ddr) {
        const bool unity = avs::game::DLL_NAME == "kamunity.dll" &&
                fileutils::dir_exists(games::ddr::UNITY_DATA_DIR);
        avs::core::set_default_heap_size(unity ? "kamunity.dll" : "arkmdxp3.dll");
        games.push_back(new games::ddr::DDRGame(unity));
    }
    if (attach_iidx) {
        avs::core::set_default_heap_size("bm2dx.dll");
        games.push_back(new games::iidx::IIDXGame());
    }
    if (attach_sdvx) {
        avs::core::set_default_heap_size("soundvoltex.dll");
        games.push_back(new games::sdvx::SDVXGame());
    }
    if (attach_jb) {
        avs::core::set_default_heap_size(avs::game::DLL_NAME);
        games.push_back(new games::jb::JBGame());
    }
    if (attach_nostalgia) {
        avs::core::set_default_heap_size("nostalgia.dll");
        games.push_back(new games::nost::NostGame());
    }
    if (attach_gitadora) {
        games.push_back(new games::gitadora::GitaDoraGame());
    }
    if (attach_hpm) {
        avs::core::set_default_heap_size("popn.dll");
        games.push_back(new games::hpm::HPMGame());
    }
    if (attach_mga) {
        games.push_back(new games::mga::MGAGame());
    }
    if (attach_sc) {
        games.push_back(new games::sc::SCGame());
    }
    if (attach_rb) {
        games.push_back(new games::rb::RBGame());
    }
    if (attach_shogikai) {
        games.push_back(new games::shogikai::ShogikaiGame());
    }
    if (attach_qma) {
        avs::core::set_default_heap_size("client.dll");
        games.push_back(new games::qma::QMAGame());
    }
    if (attach_dea) {
        games.push_back(new games::dea::DEAGame());
    }
    if (attach_mfc) {
        avs::core::set_default_heap_size("system.dll");
        games.push_back(new games::mfc::MFCGame());
    }
    if (attach_ftt) {
        avs::core::set_default_heap_size("arkmmd.dll");
        games.push_back(new games::ftt::FTTGame());
    }
    if (attach_bs) {
        games.push_back(new games::bs::BSGame());
    }
    if (attach_loveplus) {
        games.push_back(new games::loveplus::LovePlusGame());
    }
    if (attach_scotto) {
        avs::core::set_default_heap_size("scotto.dll");
        games.push_back(new games::scotto::ScottoGame());
    }
    if (attach_rf3d) {
        games.push_back(new games::rf3d::RF3DGame());
    }
    if (attach_museca) {
        games.push_back(new games::museca::MusecaGame());
    }
    if (attach_drs) {
        avs::core::set_default_heap_size("superstep.dll");
        games.push_back(new games::drs::DRSGame());
    }
    if (attach_we) {
        games.push_back(new games::we::WEGame());
    }
    if (attach_otoca) {
        games.push_back(new games::otoca::OtocaGame());
    }
    if (attach_silentscope) {
        games.push_back(new games::silentscope::SilentScopeGame());
    }
    if (attach_pcm) {
        games.push_back(new games::pcm::PCMGame());
    }
    if (attach_onpara) {
        avs::core::set_default_heap_size("arkjc9.dll");
        games.push_back(new games::onpara::OnparaGame());
    }
    if (attach_bc) {
        avs::core::set_default_heap_size("kamunity.dll");
        games.push_back(new games::bc::BCGame());
    }
    if (attach_ccj) {
        avs::core::set_default_heap_size("kamunity.dll");
        games.push_back(new games::ccj::CCJGame());
    }
    if (attach_qks) {
        avs::core::set_default_heap_size("kamunity.dll");
        games.push_back(new games::qks::QKSGame());
    }
    if (attach_mfg) {
        avs::core::set_default_heap_size("kamunity.dll");
        games.push_back(new games::mfg::MFGGame());
    }
    if (attach_pc) {
        avs::core::HEAP_SIZE = 536870912; // 512MB
        games.push_back(new games::pc::PCGame());
    }
    if (attach_udn) {
        avs::core::HEAP_SIZE = 1073741824; // 1GB
        games.push_back(new games::udn::UDNGame());
    }
    if (attach_cardconnect) {
        show_cursor_if_no_touch = true;
        avs::core::set_default_heap_size("kamunity.dll");
        games.push_back(new games::cardconnect::CardConnectGame());
    }

    // apply user heap size, if defined
    if (user_heap_size > 0) {
        avs::core::HEAP_SIZE = user_heap_size;
    }

    // call pre-attach
    for (auto game : games) {
        game->pre_attach();
    }

    // run configuration utility
    if (cfg::CONFIGURATOR_STANDALONE) {
        // cardio thread for cfg
        if (cardio_enabled) {
            cardio_runner_start(true);
        }

        if (!midi_algo.has_value()) {
            midi_algo = rawinput::MidiNoteAlgorithm::V2;
        }
        rawinput::set_midi_algorithm(midi_algo.value());

        // only use the debug default port when no port was specified
        const bool use_default_port = api_debug && !options.APITCPPort.is_active() &&
                !launcher::has_flag(argc, argv, options.APITCPPort.get_definition());
        if (api_enable || use_default_port) {
            API_CONTROLLER = std::make_unique<api::Controller>(api_port, api_pass, api_pretty);
            for (size_t i = 0; i < std::min(api_serial_port.size(), api_serial_baud.size()); i++) {
                API_CONTROLLER->listen_serial(api_serial_port[i], api_serial_baud[i]);
            }
        }
        exit(spicecfg_run(sextet_devices));
    }

    // log some DLLs found in path (purely for troubleshooting purposes to detect
    // dxvk, ForceD3D9On12, ifs_layeredfs, etc)
    libutils::warn_if_dll_exists("d3d8.dll");
    if (libutils::warn_if_dll_exists("d3d9.dll")) {

#if SPICE64
        // dx9 subscreen games
        if (avs::game::is_model({"LDJ", "KFC", "M39", "M32"})) {
            log_warning(
                "launcher",
                "custom d3d9.dll detected - may cause graphics and touch-emulation issues");
            deferredlogs::defer_error_messages({
                "found custom d3d9.dll",
                "    custom d3d9.dll wrappers may cause subscreen and touch-emulation issues",
                "    if you encounter problems, close the game, remove the custom d3d9.dll and retry"
            });
        }
#endif
    }

    libutils::warn_if_dll_exists("d3d10core.dll");
    libutils::warn_if_dll_exists("d3d11.dll");
    libutils::warn_if_dll_exists("d3d12.dll");
    libutils::warn_if_dll_exists("dxgi.dll");
    libutils::warn_if_dll_exists("opengl32.dll");
    libutils::warn_if_dll_exists("nvcuda.dll");
    libutils::warn_if_dll_exists("nvcuvid.dll");
    libutils::warn_if_dll_exists("nvEncodeAPI64.dll");
    libutils::warn_if_dll_exists("msvcr100.dll");
    libutils::warn_if_dll_exists("dsound.dll");

    // complain loudly & early about dll load ordering issue
    libutils::check_duplicate_dlls();

    // print cpu features
    if (!cfg::CONFIGURATOR_STANDALONE && dump_sysinfo) {
        cpuutils::print_cpu_features();
        sysutils::print_os();
        sysutils::print_smbios();
        sysutils::print_gpus();
    }

    // fix up monitor
    if (options.PrimaryMonitor.is_active()) {
        change_primary_monitor(options.PrimaryMonitor.value_text());
    }
    update_monitor_on_boot(monitor_orientation, GRAPHICS_FORCE_REFRESH, monitor_resolution);

    // initialize raw input
    RI_MGR = std::make_unique<rawinput::RawInputManager>();
    for (const auto &device : sextet_devices) {
        RI_MGR->sextet_register(device);
    }

    // print devices
    RI_MGR->devices_print();

    auto buttons = games::get_buttons(eamuse_get_game());
    log_misc("rawinput", "Button mappings:");
    dump_button_bindings(buttons);

    log_misc("rawinput", "Keypad button mappings:");
    auto keypads = games::get_buttons_keypads(eamuse_get_game());
    dump_button_bindings(keypads);

    log_misc("rawinput", "Overlay button mappings:");
    auto overlay_buttons = games::get_buttons_overlay(eamuse_get_game());
    dump_button_bindings(overlay_buttons);

    log_misc("rawinput", "Analog mappings:");
    dump_analog_bindings();

    // mappings are ready; begin screenshot and coin polling during late startup
    hotkeys::enable_raw_input();
    hotkeys::enable_input();

    // for certain games, show cursor if no touch is available (must be called after RI_MGR is available)
    if (show_cursor_if_no_touch && !is_touch_available("launcher::main")) {
        GRAPHICS_SHOW_CURSOR = true;
    }

    // cardio
    if (cardio_enabled) {
        cardio_runner_start(true);
    }

    // load stubs
    if (load_stubs) {
        for (const auto &stub : STUBS) {
            if (fileutils::verify_header_pe(MODULE_PATH / stub)) {
                libutils::load_library(MODULE_PATH / stub);
            } else {
                log_warning("launcher", "failed to load stubs!");
                load_stubs = false;
            }
        }
    }

    // locale hook
    if (!lang_disable) {
        hooks::lang::early_init();
    }

    // use high resolution timer for this process
    timeutils::set_timer_resolution();

    // load DLLs
    avs::core::load_dll();
    avs::ea3::load_dll();

    // NIC spoof / matching tunnel first so divert owns overlapping ws2_32
    // MinHook slots (bind/sendto/recvfrom/...). ICMP then installs only the
    // non-overlapping socket-creation hooks and is reached via icmphook_try_*.
    if (nicspoof_cfg.mode != NicSpoofMode::Off) {
        nicspoof_configure(nicspoof_cfg);
        nicspoof_init();
    }

    // ICMP emulation (opt-in; after tunnel so hooks do not collide)
    if (icmphook_enable) {
        icmphook_net_init();
    }

    // net fix
    if (!netfix_disable) {
        networkhook_init();
    }

    // boot AVS
    avs::core::boot();

    // initialize SSL
    if (!ssl_disable) {
        avs::ssl::init();
    }

    // copy defaults to nvram
    avs::core::copy_defaults();

    // prepare patches (registers the DLL-load notification before the game DLL loads)
    patcher::init();

    // load game
    avs::game::load_dll();
    hooks::eventlog::init(avs::game::DLL_INSTANCE);

    // attach games
    for (auto game : games) {
        game->attach();
    }

#if SPICE64 && !SPICE_XP
    if (!cfg::CONFIGURATOR_STANDALONE) {
        if (games::iidx::CAB_CAMERA_ACCESS == games::iidx::cab_camera_access_mode::camhook) {
            games::iidx::init_camera_hooks();
        }
        if (!D3D9_DEVICE_HOOK_DISABLE) {
            nvenc_hook::initialize();
        }
    }
#endif

    // attach stub functions
    if (!load_stubs) {
        stubs::attach();
    }

    // locale hook
    if (!lang_disable) {
        hooks::lang::init();
    }

    // exception/signal hook
    launcher::signal::attach();

    // audio hook
    hooks::audio::init();

    // DirectInput 8 hook
    hooks::input::dinput8::init();

    // D3D9 hook
    graphics_init();

    // debug hook
    debughook::attach();

    // device debug
    if (DEVICE_CREATEFILE_DEBUG) {
        devicehook_init();
    }

    // server
    if (easrv_port != 0u && !easrv_smart) {
        easrv_start(easrv_port, easrv_maint, 4, 8);
    }

    // acio attach
    if (attach_io || attach_acio) {
        acio::attach();
    }

    // acio icca attach
    if (attach_icca) {
        acio::attach_icca();
    }

    // device attach
    if (attach_io || attach_device) {
        spicedevice_attach();
    }

    // ext dev attach
    if (attach_io || attach_extdev) {
        extdev_attach();
    }

    // ami 2000 card reader attach
    if (attach_io || attach_ami2000) {
        ami2000_attach();
    }

    // sci unit attach
    if (attach_io || attach_sciunit) {
        sciunit_attach();
    }

    // SDVX printer attach
    if (attach_cpusbxpkm_printer) {
        games::shared::printer_attach();
    }

    // net fix
    if (!netfix_disable) {
        networkhook_init();
    }

#if defined(_UCRT) || (defined(_MSC_VER) && _MSC_VER >= 1900)
    log_info("launcher", "C runtime: UCRT");
#else
    log_info("launcher", "C runtime: MSVCRT");
#endif

    // load hooks
    for (auto &hook : game_hooks) {
        log_info("launcher", "loading hook DLL {}", hook);
        libutils::print_dll_info(hook);
        HMODULE module;
        if (!(module = libutils::try_library(hook))) {
            log_warning("launcher", "failed to load hook {}: {}", hook, get_last_error_string());
            deferredlogs::defer_error_messages({
                fmt::format("failed to load hook {}:", hook),
                fmt::format("    {}", get_last_error_string())
                });
        } else {
            bt5api_hook(module);
            sdk::register_sdk_hooks(hook, module);
        }
    }

    // layeredfs
    if (fileutils::dir_exists("data_mods") &&
        GetModuleHandleA("ifs_hook.dll") == nullptr) {
        log_warning("launcher", "data_mods directory found, but ifs_hook.dll is not loaded; mods will not load");
        deferredlogs::defer_error_messages({
            "data_mods directory was found, but ifs_hook.dll is not loaded",
            "    your mods will not load",
            "    to fix this, download ifs_layeredfs and add it as a DLL hook (-k)",
            "    https://github.com/mon/ifs_layeredfs"
            });
    }

    // apply patches
    patcher::apply_patches_on_start();

    // load AVS-EA3
    avs::ea3::boot(easrv_port, easrv_maint, easrv_smart);

    // eamuse init
    eamuse_autodetect_game();

    // notification position: apply per-game default first, then the explicit
    // user option (if set) wins over the default.
    overlay::notifications::apply_game_default_position(eamuse_get_game());
    if (options.NotificationPosition.is_active()) {
        const auto txt = options.NotificationPosition.value_text();
        if (txt == "topleft") {
            overlay::notifications::POSITION = overlay::notifications::Position::TopLeft;
        } else if (txt == "topright") {
            overlay::notifications::POSITION = overlay::notifications::Position::TopRight;
        } else if (txt == "bottomleft") {
            overlay::notifications::POSITION = overlay::notifications::Position::BottomLeft;
        } else if (txt == "bottomright") {
            overlay::notifications::POSITION = overlay::notifications::Position::BottomRight;
        } else if (txt == "off") {
            overlay::notifications::ENABLED = false;
        }
    }

    // unis device hook
    unisintrhook_init();

    // BT5API
    if (BT5API_ENABLED) {
        bt5api_init();
    }

    // init SDK
    sdk::init_sdk_modules();

    // API
    if (api_enable || std::min(api_serial_port.size(), api_serial_baud.size()) > 0) {
        API_CONTROLLER = std::make_unique<api::Controller>(api_port, api_pass, api_pretty);
    }
    for (size_t i = 0; i < std::min(api_serial_port.size(), api_serial_baud.size()); i++) {
        API_CONTROLLER->listen_serial(api_serial_port[i], api_serial_baud[i]);
    }
    // the websocket already sits on the API port plus one, so the stream takes plus two
    if (api_stream_enable) {
        if (!api_enable) {
            log_fatal("launcher", "video stream requires API port to be set (-api)");
        } else if (api_port + 2 > 65535) {
            log_fatal(
                "launcher",
                "ignoring the video stream, API port {} leaves no room for port plus two",
                api_port);
        } else {
            API_STREAM_SERVER = std::make_unique<api::StreamServer>(
                    static_cast<unsigned short>(api_port + 2));
        }
    }

    // pin macro
    if (!cfg::CONFIGURATOR_STANDALONE && PIN_MACRO_ENABLED) {
        eamuse_pin_macro_start_thread();
    }

    // print PEB
    if (peb_print) {
        peb::peb_print();
    }

    // enable automap
    if (automap) {
        avs::automap::enable();
    }

    // initialize rich presence
    if (rich_presence) {
        richpresence::init();
    }

    // turn off controlled game lights
    auto lights = games::get_lights(eamuse_get_game());
    if (lights) {
        for (auto &light : *lights) {
            GameAPI::Lights::writeLight(RI_MGR, light, 0.f);
        }
        RI_MGR->devices_flush_output();
    }

    // update rawinput midi algorithm, which is game-dependent
    if (!midi_algo.has_value()) {
        if (games::gitadora::is_drum() || avs::game::is_model("MMD")) {
            // GITADORA DrumMania, FutureTomTom
            midi_algo = rawinput::MidiNoteAlgorithm::V2_DRUM;
        } else {
            midi_algo = rawinput::MidiNoteAlgorithm::V2;
        }
    }
    rawinput::set_midi_algorithm(midi_algo.value());

    // attach games
    for (auto game : games) {
        game->post_attach();
    }

    // game start
    log_info("launcher", "calling game entry");
    avs::game::entry_main();

    // stop screenshot and coin polling; mapped SuperExit and ALT+F4 remain active
    hotkeys::disable_input();

    // clear presence
    richpresence::shutdown();

    // detach games
    for (auto game : games) {
        game->detach();
    }

    // sci unit detach
    if (attach_io || attach_sciunit) {
        sciunit_detach();
    }

    // ext dev detach
    if (attach_io || attach_extdev) {
        extdev_detach();
    }

    // device detach
    if (attach_io || attach_device) {
        spicedevice_detach();
    }

    // acio detach
    if (attach_io || attach_acio) {
        acio::detach();
    }

    // delete games
    while (!games.empty()) {
        delete games.back();
        games.pop_back();
    }

    // free api controller
    API_STREAM_SERVER.reset();
    API_CONTROLLER.reset();

    eamuse_pin_macro_stop_thread();

    // BT5API
    if (BT5API_ENABLED) {
        bt5api_dispose();
    }

    sdk::fini_sdk_modules(true);

    // stop raw input
    hotkeys::disable_raw_input();
    RI_MGR.reset();

    // debug hook
    debughook::detach();

#ifndef NO_SCARD
    // scard
    scard_fini();
#endif

    // stop reader thread in case it was running
    stop_reader_thread();

    // cardio
    if (cardio_enabled) {
        cardio_runner_stop();
    }

    // server
    if (easrv_port != 0u) {
        easrv_shutdown();
    }

    // AVS EA3 shutdown
    avs::ea3::shutdown();

    // AVS cleanup
    avs::core::shutdown();

    // dispose crypt
    crypt::dispose();

    // end early/late ALT+F4 monitoring at the same teardown point as legacy SuperExit
    hotkeys::stop();

    // disable poke
    games::iidx::poke::disable();

#if SPICE64 && !SPICE_XP
    games::iidx::camera_release();
#endif

    // shutdown
    log_warning("launcher", "end");
    launcher::stop_subsystems();

    return 0;
}

void dump_button_bindings(std::vector<Button> *buttons) {
    if (!buttons) {
        return;
    }

    for (auto button = buttons->begin(); button != buttons->end(); ++button) {
        if (!button->isSet()) {
            continue;
        }

        if (button->isNaive()) {
            log_misc(
                "rawinput", "    [{}] dev=Naive, vkey={} ({})",
                button->getName(),
                button->getVKey(),
                button->getVKeyString()
                );
        } else {
            log_misc(
                "rawinput", "    [{}] dev={}, vkey={}, analogtype={}",
                button->getName(),
                button->getDeviceIdentifier(),
                button->getVKey(),
                static_cast<uint32_t>(button->getAnalogType())
                );
        }

        for (auto& alt : button->getAlternatives()) {
            if (!alt.isValid()) {
                continue;
            }
            if (alt.isNaive()) {
                log_misc(
                    "rawinput", "    [{}] (alt) dev=Naive, vkey={} ({})",
                    alt.getName(),
                    alt.getVKey(),
                    alt.getVKeyString()
                    );
            } else {
                log_misc(
                    "rawinput", "    [{}] (alt) dev={}, vkey={}, analogtype={}",
                    alt.getName(),
                    alt.getDeviceIdentifier(),
                    alt.getVKey(),
                    static_cast<uint32_t>(alt.getAnalogType())
                    );
            }
        }
    }
}

void dump_analog_bindings() {
    auto analogs = games::get_analogs(eamuse_get_game());
    if (!analogs) {
        return;
    }
    for (auto& analog : *analogs) {
        if (!analog.isSet()) {
            continue;
        }
        log_misc(
            "rawinput", "    [{}] dev={}, index={}",
            analog.getName(),
            analog.getDeviceIdentifier(),
            analog.getIndex()
            );
    }
}
