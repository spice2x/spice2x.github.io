#pragma once

#include <initializer_list>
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
    std::string_view category = "Development";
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

    std::string_view quick_setting_category = "";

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
