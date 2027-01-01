#pragma once

#include <memory>
#include <span>
#include <string_view>
#include <vector>
#include <type_traits>

#include "cfg/option.h"

namespace launcher {

    template<typename T>
    struct OptionsStruct {
        T GameExecutable;
        T OpenConfigurator;
        T OpenKFControl;
        T EAmusementEmulation;
        T ServiceURL;
        T PCBID;
        T Player1Card;
        T Player2Card;
        T Player1PinMacro;
        T Player2PinMacro;
        T AutoPinMacroTrigger0;
        T AutoPinMacroTrigger1;
        T WindowedMode;
        T InjectHook;
        T EarlyInjectHook;
        T ExecuteScript;
        T CaptureCursor;
        T ShowCursor;
        T PrimaryMonitor;
        T DXDisplayAdapter;
        T GraphicsForceSingleAdapter;
        T GraphicsForceRefresh;
        T FullscreenResolution;
        T FullscreenOrientationFlip;
        T FullscreenSubResolution;
        T FullscreenSubRefreshRate;
        T Graphics9On12;
        T spice2x_Dx9On12;
        T NoLegacy;
        T RichPresence;
        T DiscordAppID;
        T SmartEAmusement;
        T EAmusementMaintenance;
        T spice2x_EAmusementMaintenance;
        T AdapterNetwork;
        T AdapterSubnet;
        T DisableNetworkFixes;
        T HTTP11;
        T DisableSSL;
        T URLSlash;
        T SOFTID;
        T VREnable;
        T DisableOverlay;
        T OverlayKeyboardNavigation;
        T OverlayScaling;
        T NotificationPosition;
        T spice2x_FpsAutoShow;
        T spice2x_FpsOpposite;
        T FpsLocation;
        T spice2x_SubScreenAutoShow;
        T spice2x_IOPanelAutoShow;
        T spice2x_KeypadAutoShow;
        T LoadIIDXModule;
        T IIDXCameraOrderFlip;
        T IIDXDisableCameras;
        T IIDXCabCamAccess;
        T IIDXCamHook;
        T IIDXCamHookRatio;
        T IIDXCamHookOverride;
        T IIDXCamHookTopId;
        T IIDXCamHookFrontId;
        T IIDXSoundOutputDevice;
        T IIDXAsioDriver;
        T IIDXBIO2FW;
        T IIDXTDJMode;
        T spice2x_IIDXDigitalTTSensitivity;
        T IIDXDigitalTTSocd;
        T spice2x_IIDXLDJForce720p;
        T spice2x_IIDXTDJSubSize;
        T spice2x_IIDXLEDFontSize;
        T spice2x_IIDXLEDColor;
        T spice2x_IIDXLEDPos;
        T IIDXLEDBorderless;
        T IIDXNoDxva2;
        T IIDXRealtekVEFX;
        T LoadSoundVoltexModule;
        T SDVXForce720p;
        T SDVXPrinterEmulation;
        T SDVXPrinterOutputPath;
        T SDVXPrinterOutputClear;
        T SDVXPrinterOutputOverwrite;
        T SDVXPrinterOutputFormat;
        T SDVXPrinterJPGQuality;
        T SDVXDisableCameras;
        T SDVXNativeTouch;
        T spice2x_SDVXSubRedraw;
        T spice2x_SDVXDigitalKnobSensitivity;
        T SDVXDigitalKnobSocd;
        T spice2x_SDVXAsioDriver;
        T SDVXAsioTwoChannel;
        T SDVXDisableLive2D;
        T spice2x_SDVXSubPos;
        T SDVXSubMonitorOverride;
        T LoadDDRModule;
        T DDR43Mode;
        T DDRSkipCodecRegisteration;
        T LoadPopnMusicModule;
        T PopnMusicForceHDMode;
        T PopnMusicForceSDMode;
        T PopnNoSub;
        T PopnSubMonitorOverride;
        T PopnNativeTouch;
        T PopnSubRedraw;
        T LoadHelloPopnMusicModule;
        T LoadGitaDoraModule;
        T GitaDoraTwoChannelAudio;
        T GitaDoraDisableFrameLimiter;
        T GitaDoraCabinetType;
        T GitaDoraLefty;
        T GitaDoraWailHold;
        T GitaDoraPickAlgo;
        T GitaDoraSubOverlaySize;
        T GitaDoraArenaSingleWindow;
        T GitaDoraArenaWindowLayout;
        T GitaDoraArenaSubLayout;
        T GitaDoraArenaAsioDriver;
        T GitaDoraArenaRealtekAccess;
        T LoadJubeatModule;
        T LoadReflecBeatModule;
        T LoadShogikaiModule;
        T LoadBeatstreamModule;
        T LoadNostalgiaModule;
        T LoadDanceEvolutionModule;
        T LoadFutureTomTomModule;
        T LoadBBCModule;
        T LoadMetalGearArcadeModule;
        T LoadQuizMagicAcademyModule;
        T LoadRoadFighters3DModule;
        T LoadSteelChronicleModule;
        T LoadMahjongFightClubModule;
        T LoadScottoModule;
        T LoadDanceRushModule;
        T LoadWinningElevenModule;
        T LoadOtocaModule;
        T LoadLovePlusModule;
        T LoadChargeMachineModule;
        T LoadOngakuParadiseModule;
        T LoadBusouShinkiModule;
        T LoadCCJModule;
        T LoadQKSModule;
        T LoadMFGModule;
        T LoadPCModule;
        T LoadUDNModule;
        T LoadCardConnectModule;
        T LoadMusecaModule;
        T PathToModules;
        T ScreenshotFolder;
        T ConfigurationPath;
        T ScreenResizeConfigPath;
        T PatchManagerConfigPath;
        T IntelSDEFolder;
        T PathToEa3Config;
        T PathToAppConfig;
        T PathToAvsConfig;
        T PathToBootstrap;
        T PathToLog;
        T APITCPPort;
        T APIPassword;
        T APIVerboseLogging;
        T APISerialPort;
        T APISerialBaud;
        T APIPretty;
        T APIDebugMode;
        T APIScreenMirrorQuality;
        T APIScreenMirrorDivide;
        T APIStreamEnable;
        T EnableAllIOModules;
        T EnableACIOModule;
        T EnableICCAModule;
        T EnableDEVICEModule;
        T EnableEXTDEVModule;
        T EnableAMI2000Module;
        T EnableSCIUNITModule;
        T EnableDevicePassthrough;
        T ForceWinTouch;
        T ForceTouchEmulation;
        T InvertTouchCoordinates;
        T RawInputTouchAspectRatio;
        T DisableTouchCardInsert;
        T spice2x_TouchCardInsert;
        T ICCAReaderPort;
        T ICCAReaderPortToggle;
        T CardIOHIDReaderSupport;
        T CardIOHIDReaderOrderFlip;
        T CardIOHIDReaderOrderToggle;
        T HIDSmartCard;
        T HIDSmartCardOrderFlip;
        T HIDSmartCardOrderToggle;
        T HIDSmartCardIdConvert;
        T SextetStreamPort;
        T EnableBemaniTools5API;
        T RealtimeProcessPriority;
        T spice2x_ProcessPriority;
        T spice2x_ProcessAffinity;
        T spice2x_ProcessorEfficiencyClass;
        T HeapSize;
        T DisableGSyncDetection;
        T spice2x_NvapiProfile;
        T DisableAudioHooks;
        T spice2x_DisableVolumeHook;
        T AudioShared;
        T spice2x_LowLatencySharedAudio;
        T AudioBackend;
        T AsioDriverId;
        T AsioDriverName;
        T AudioDummy;
        T DownmixAudioToStereo;
        T VolumeBoost;
        T AudioResample;
        T AudioBufferSizeUnits;
        T AudioExclusiveBuffer;
        T AsioBufferSize;
        T AsioDownmixToStereo;
        T DelayBy5Seconds;
        T spice2x_DelayByNSeconds;
        T LoadStubs;
        T AdjustOrientation;
        T spice2x_AutoOrientation;
        T ChangeResolution;
        T LogLevel;
        T EAAutomap;
        T EANetdump;
        T BlockingLogger;
        T DebugCreateFile;
        T VerboseGraphicsLogging;
        T VerboseAVSLogging;
        T AllowEA3Verbose;
        T DisableColoredOutput;
        T DisableACPHook;
        T DisableSignalHandling;
        T DisableDebugHooks;
        T DisableAvsVfsDriveMountRedirection;
        T DisableAvsCache;
        T OutputPEB;
        T DumpSystemInfo;
        T BCArgs;
        T QKSArgs;
        T CCJArgs;
        T CCJMouseTrackball;
        T CCJMouseTrackballWithToggle;
        T CCJTrackballSensitivity;
        T MFGArgs;
        T MFGCabType;
        T MFGNoIO;
        T PCArgs;
        T PCNoIO;
        T PCKnobMode;
        T UDNArgs;
        T UDNNoIO;
        T CardConnectArgs;
        T CardConnectNoPrinter;
        T CardConnectPrinterDelay;
        T CardConnectPrinterOutputPath;
        T CardConnectPrinterOutputClear;
        T CardConnectPrinterOutputOverwrite;
        T CardConnectPrinterOutputFormat;
        T CardConnectPrinterJPGQuality;
        T spice2x_LightsOverallBrightness;
        T spice2x_WindowBorder;
        T spice2x_WindowSize;
        T spice2x_WindowPosition;
        T spice2x_WindowAlwaysOnTop;
        T WindowForceScaling;
        T WindowDisableRoundedCorners;
        T GitaDoraWindowedMainMonitor;
        T GitaDoraWindowedLeftMonitor;
        T GitaDoraWindowedRightMonitor;
        T GitaDoraWindowedSmallMonitor;
        T GitaDoraWindowedSmallSize;
        T GitaDoraWindowedSmallPosition;
        T spice2x_IIDXWindowedSubscreenSize;
        T spice2x_IIDXWindowedSubscreenPosition;
        T IIDXWindowedSubscreenBorderless;
        T IIDXWindowedSubscreenAlwaysOnTop;
        T spice2x_JubeatLegacyTouch;
        T JubeatTouchAlgo;
        T JubeatTouchDebug;
        T JubeatTouchDebounce;
        T RBTouchDebug;
        T spice2x_RBTouchScale;
        T RBTouchSize;
        T RBTouchPollRate;
        T spice2x_AsioForceUnload;
        T spice2x_IIDXNoESpec;
        T spice2x_IIDXWindowedTDJ;
        T spice2x_DRSDisableTouch;
        T spice2x_DRSTransposeTouch;
        T DRSRGBCameraHook;
        T spice2x_IIDXNativeTouch;
        T spice2x_IIDXNoSub;
        T IIDXSubMonitorOverride;
        T IIDXTDJKeypadPoke;
        T IIDXTDJKeypadEmu;
        T spice2x_AutoCard;
        T spice2x_TapeLedAlgorithm;
        T spice2x_NoNVAPI;
        T spice2x_NoD3D9DeviceHook;
        T spice2x_SDVXNoSub;
        T SDVXFullscreenLandscape;
        T spice2x_EnableSMXStage;
        T spice2x_EnableSMXDedicab;
        T IIDXRecQuality;
        T IIDXRecLocal;
        T IIDXRecDisable;
        T MidiAlgoVer;
        T MidiNoteSustain;
        T DDRP4IOBufferMode;
        T InputRequiresFocus;
        T NostalgiaPoke;
        T NostalgiaTouchMode;
        T ForceBackBufferCount;
        T MaximumFrameLatency;
        T SDVXWindowedSubscreenSize;
        T SDVXWindowedSubscreenPosition;
        T SDVXWindowedSubscreenBorderless;
        T SDVXWindowedSubscreenAlwaysOnTop;
        T PopnWindowedSubscreenSize;
        T PopnWindowedSubscreenPosition;
        T PopnWindowedSubscreenBorderless;
        T PopnWindowedSubscreenAlwaysOnTop;
        T LovePlusCamEnable;
        T LovePlusPrinterOutputPath;
        T LovePlusPrinterOutputClear;
        T LovePlusPrinterOutputOverwrite;
        T LovePlusPrinterOutputFormat;
        T LovePlusPrinterJPGQuality;
        T OptionConflictResolution;
        T OtocaCamHook;
        T DisableHighResTimer;
        T EnableICMPHook;
        T EnableNICSpoof;
        T NICSpoofIP;
        T NICSpoofHostRealIP;
        T NICSpoofPort;
        T AutoElevate;
        T CfgForceSoftwareRender;
        T OBSWebSocketEnabled;
        T OBSWebSocketHost;
        T OBSWebSocketPort;
        T OBSWebSocketPassword;
        T OBSWebSocketDebug;
        T ScreenshotIncludeOverlay;
        T ScreenshotSubscreens;

        // all() views the struct as an array of its members. formally UB, but every
        // compiler we target lays out same-typed members contiguously; these guard
        // against anything that isn't an Option sneaking into the struct.
        static constexpr bool valid() {
            return !std::is_polymorphic_v<OptionsStruct> &&
                alignof(OptionsStruct) == alignof(T) &&
                sizeof(OptionsStruct) % sizeof(T) == 0;
        }

        std::span<T> all() {
            static_assert(valid());
            return {reinterpret_cast<T *>(this), sizeof(*this) / sizeof(T)};
        }

        std::span<const T> all() const {
            static_assert(valid());
            return {reinterpret_cast<const T *>(this), sizeof(*this) / sizeof(T)};
        }
    };

    // options list - order matters
    struct Options : public OptionsStruct<Option> {
        enum class OptionsCategory {
            Everything,
            GameOptions,
            Display,
            Audio,
            Network,
            Overlay,
            Advanced,
            Dev,
            API
        };

        Options();

        Option *find(std::string_view name);
        const Option *find(std::string_view name) const;
    };

    extern bool USE_CMD_OVERRIDE;

    std::span<const OptionCategory> get_categories(Options::OptionsCategory group);
    std::span<const QuickSettingCategory> get_quick_setting_categories();
    bool has_flag(int argc, char *argv[], const OptionDefinition &definition);
    bool is_configurator(int argc, char *argv[]);
    std::unique_ptr<Options> parse_options(int argc, char *argv[], bool configurator);
    std::unique_ptr<Options> merge_options(const Options &options, const Options &overrides);

    struct GameVersion {
        std::string model;
        std::string dest;
        std::string spec;
        std::string rev;
        std::string ext;
    };

    std::string detect_bootstrap_release_code(const std::string& bootstrap_user);
    GameVersion detect_gameversion(const std::string& ea3_user, const std::string& bootstrap_user);
}
