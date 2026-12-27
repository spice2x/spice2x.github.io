#pragma once

#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <cstdint>

enum class OptionType {
    Bool,
    Text,
    Integer,
    Enum,
    Hex,
};

enum class OptionPickerType {
    None,
    AsioDriver,
    EACard,
    CpuAffinity,
    FilePath,
    DirectoryPath,
    Monitor,
};

// declaration order is the nav display order, and must stay grouped by
// launcher::Options::OptionsCategory (enforced in launcher/options.cpp)
enum class OptionCategory {
    DLLHooks,
    GameOptions,
    AdvancedGameOptions,
    CabPeripherals,

    Monitor,
    Graphics,
    FullScreenSettings,
    WindowedSettings,
    GameWindowedSettings,

    Audio,
    AudioLatency,
    AudioConversion,
    AudioHacks,

    Network,
    AutoPIN,
    AdvancedNetwork,
    NetworkDev,

    GeneralOverlay,
    GameOverlay,
    OBSControl,

    Performance,
    Miscellaneous,
    Mouse,
    TouchParameters,
    IOOptions,
    NFCCardReaders,

    PathOverrides,
    IOModules,
    Development,
    DebugLog,

    CompanionAPI,
    SerialAPI,
    APIDev,
    BT5API,

    Count,
};

// declaration order is the Quick Settings display order
enum class QuickSettingCategory {
    Game,
    Common,
    Network,
    Display,
    Audio,

    Count,
};

constexpr std::string_view to_string(OptionCategory category) {
    switch (category) {
        case OptionCategory::DLLHooks: return "DLL Hooks";
        case OptionCategory::GameOptions: return "Game Options";
        case OptionCategory::AdvancedGameOptions: return "Advanced Game Options";
        case OptionCategory::CabPeripherals: return "Cab Peripherals";
        case OptionCategory::Monitor: return "Monitor";
        case OptionCategory::Graphics: return "Graphics";
        case OptionCategory::FullScreenSettings: return "Full Screen Settings";
        case OptionCategory::WindowedSettings: return "Windowed Settings";
        case OptionCategory::GameWindowedSettings: return "Game Windowed Settings";
        case OptionCategory::Audio: return "Audio";
        case OptionCategory::AudioLatency: return "Audio Latency";
        case OptionCategory::AudioConversion: return "Audio Conversion";
        case OptionCategory::AudioHacks: return "Audio Hacks";
        case OptionCategory::Network: return "Network";
        case OptionCategory::AutoPIN: return "Auto PIN";
        case OptionCategory::AdvancedNetwork: return "Advanced Network";
        case OptionCategory::NetworkDev: return "Network Dev";
        case OptionCategory::GeneralOverlay: return "General Overlay";
        case OptionCategory::GameOverlay: return "Game Overlay";
        case OptionCategory::OBSControl: return "OBS Control";
        case OptionCategory::Performance: return "Performance";
        case OptionCategory::Miscellaneous: return "Miscellaneous";
        case OptionCategory::Mouse: return "Mouse";
        case OptionCategory::TouchParameters: return "Touch Parameters";
        case OptionCategory::IOOptions: return "I/O Options";
        case OptionCategory::NFCCardReaders: return "NFC Card Readers";
        case OptionCategory::PathOverrides: return "Path Overrides";
        case OptionCategory::IOModules: return "I/O Modules";
        case OptionCategory::Development: return "Development";
        case OptionCategory::DebugLog: return "Debug Log";
        case OptionCategory::CompanionAPI: return "Companion & API";
        case OptionCategory::SerialAPI: return "Serial API";
        case OptionCategory::APIDev: return "API Dev";
        case OptionCategory::BT5API: return "BT5 API";
        case OptionCategory::Count: break;
    }
    return "";
}

constexpr std::string_view to_string(QuickSettingCategory category) {
    switch (category) {
        case QuickSettingCategory::Game: return "Game";
        case QuickSettingCategory::Common: return "Common";
        case QuickSettingCategory::Network: return "Network";
        case QuickSettingCategory::Display: return "Display";
        case QuickSettingCategory::Audio: return "Audio";
        case QuickSettingCategory::Count: break;
    }
    return "";
}

// note: the abuse of std::initializer_list (which is technically a reference
// type, and the compiler extends the lifetime for us due to constexpr) means
// you shouldn't be creating these outside the global list in options.cpp
struct OptionDefinition {
    std::string_view title;
    // unique identifier used for flag matching but also stored in config files
    // (should not be changed once published for compat)
    std::string_view name;
    // what's displayed in the UI/logs as the flag name
    std::string_view display_name = "";
    // other strings that also work as the flag
    std::initializer_list<std::string_view> aliases
#ifdef __GNUC__
        = {}
#endif
    ;
    // what's displayed in the UI/logs as the tooltip
    std::string_view desc;
    OptionType type;
    bool hidden = false;
    std::string_view setting_name = "";
    std::string_view game_name = "";
    OptionCategory category = OptionCategory::Development;
    bool sensitive = false;
    std::initializer_list<std::pair<std::string_view, std::string_view>> elements
#ifdef __GNUC__
        = {}
#endif
    ;
    bool disabled = false;
    OptionPickerType picker = OptionPickerType::None;

    // for OptionPickerType::FilePath
    std::string_view file_extension = "";

    std::optional<QuickSettingCategory> quick_setting_category = std::nullopt;

    bool trim_whitespace = false;
};

class Option {
private:
    const OptionDefinition* definition = nullptr;
    std::string search_string;

public:
    std::string value;
    std::vector<Option> alternatives;
    bool disabled = false;
    bool conflicting = false;

    explicit Option(std::string value = "") :
        value(std::move(value)) {
    };

    inline const OptionDefinition &get_definition() const {
        return *this->definition;
    }

    inline void set_definition(const OptionDefinition &definition) {
        this->definition = &definition;
    }

    inline bool is_active() const {
        return !this->value.empty();
    }

    void value_add(std::string new_value);

    bool has_alternatives() const;
    bool value_bool() const;
    const std::string &value_text() const;
    std::vector<std::string> values() const;
    std::vector<std::string> values_text() const;
    uint32_t value_uint32() const;
    uint64_t value_hex64() const;
    bool search_match(const std::string &query_in_lower_case);
};
