#include "screen_resize.h"

#include <algorithm>
#include <cmath>
#include "avs/game.h"
#include "external/rapidjson/document.h"
#include "external/rapidjson/pointer.h"
#include "external/rapidjson/prettywriter.h"
#include "misc/eamuse.h"
#include "util/deferlog.h"
#include "util/utils.h"
#include "util/fileutils.h"
#include "hooks/graphics/graphics.h"

namespace cfg {

    // globals
    std::unique_ptr<cfg::ScreenResize> SCREENRESIZE;
    std::optional<std::string> SCREEN_RESIZE_CFG_PATH_OVERRIDE;

    ScreenResize::ScreenResize() {
        bool file_exists = false;
        if (SCREEN_RESIZE_CFG_PATH_OVERRIDE.has_value()) {
            this->config_path = SCREEN_RESIZE_CFG_PATH_OVERRIDE.value();
            if (fileutils::file_exists(this->config_path)) {
                log_info("ScreenResize", "loading config from: {}", this->config_path);
                file_exists = true;
            }
        } else {
            this->config_path =
                fileutils::get_config_file_path("ScreenResize", "spicetools_screen_resize.json", &file_exists);
        }
        if (file_exists) {
            this->config_load();
        }
    }

    ScreenResize::~ScreenResize() {
    }

    void ScreenResize::config_load() {
        std::string config = fileutils::text_read(this->config_path);
        if (config.empty()) {
            log_info("ScreenResize", "config is empty");
            return;
        }

        // parse document
        rapidjson::Document doc;
        doc.Parse(config.c_str());

        // check parse error
        auto error = doc.GetParseError();
        if (error) {
            log_warning("ScreenResize", "config parse error: {}", static_cast<uint32_t>(error));
            return;
        }

        // verify root is a dict
        if (!doc.IsObject()) {
            log_warning("ScreenResize", "config not found");
            return;
        }

        bool use_game_setting = false;

        std::string root("/");
        // try to find game-specific setting, if one exists
        {
            const auto game = rapidjson::Pointer("/sp2x_games/" + eamuse_get_game()).Get(doc);
            if (game && game->IsObject()) {
                use_game_setting = true;
                root = "/sp2x_games/" + eamuse_get_game() + "/";
            }
        }

        log_misc(
            "ScreenResize",
            "Loading fullscreen image settings. Game = {}, is_global = {}, JSON path: {}",
            eamuse_get_game(),
            use_game_setting,
            root);

        load_bool_value(doc, root + "enable_screen_resize", this->enable_screen_resize);
        if (this->enable_screen_resize) {
            log_misc("ScreenResize", "enabled by config file");
        }

        load_bool_value(doc, root + "enable_linear_filter", this->enable_linear_filter);
        for (size_t i = 0; i < std::size(this->scene_settings); i++) {
            auto& scene = this->scene_settings[i];
            const std::string prefix = fmt::format("scenes/{}/", i);
            load_int_value(doc, root + prefix + "offset_x", scene.offset_x);
            load_int_value(doc, root + prefix + "offset_y", scene.offset_y);
            load_float_value(doc, root + prefix + "scale_x", scene.scale_x);
            load_float_value(doc, root + prefix + "scale_y", scene.scale_y);
            load_bool_value(doc, root + prefix + "keep_aspect_ratio", scene.keep_aspect_ratio);

            int duplicate = 0;
            load_int_value(doc, root + prefix + "duplicate", duplicate);
            scene.duplicate = static_cast<cfg::ScreenDuplicateMode>(duplicate);

            load_split_config(doc, root + prefix, scene.split);
        }
        this->need_surface_clean = true;

        // windowed settings are always under game settings
        root = "/sp2x_games/" + eamuse_get_game() + "/";
        log_misc(
            "ScreenResize",
            "Loading window settings. Game = {}, JSON path: {}",
            eamuse_get_game(),
            root);
        load_bool_value(doc, root + "w_always_on_top", this->window_always_on_top);
        load_bool_value(doc, root + "w_enable_resize", this->enable_window_resize);
        load_bool_value(doc, root + "w_keep_aspect_ratio", this->client_keep_aspect_ratio);
        load_int_value(doc, root + "w_border_type", this->window_decoration);
        load_uint32_value(doc, root + "w_width", this->client_width);
        load_uint32_value(doc, root + "w_height", this->client_height);
        load_int_value(doc, root + "w_offset_x", this->window_offset_x);
        load_int_value(doc, root + "w_offset_y", this->window_offset_y);
    }

    bool ScreenResize::load_bool_value(rapidjson::Document& doc, std::string path, bool& value) {
        const auto v = rapidjson::Pointer(path).Get(doc);
        if (!v) {
            log_misc("ScreenResize", "{} not found", path);
            return false;
        }
        if (!v->IsBool()) {
            log_warning("ScreenResize", "{} is invalid type", path);
            return false;
        }
        value = v->GetBool();
        return true;
    }

    bool ScreenResize::load_int_value(rapidjson::Document& doc, std::string path, int& value) {
        const auto v = rapidjson::Pointer(path).Get(doc);
        if (!v) {
            log_misc("ScreenResize", "{} not found", path);
            return false;
        }
        if (!v->IsInt()) {
            log_warning("ScreenResize", "{} is invalid type", path);
            return false;
        }
        value = v->GetInt();
        return true;
    }

    bool ScreenResize::load_uint32_value(rapidjson::Document& doc, std::string path, uint32_t& value) {
        const auto v = rapidjson::Pointer(path).Get(doc);
        if (!v) {
            log_misc("ScreenResize", "{} not found", path);
            return false;
        }
        if (!v->IsUint()) {
            log_warning("ScreenResize", "{} is invalid type", path);
            return false;
        }
        value = v->GetUint();
        return true;
    }

    bool ScreenResize::load_float_value(rapidjson::Document& doc, std::string path, float& value) {
        const auto v = rapidjson::Pointer(path).Get(doc);
        if (!v) {
            log_misc("ScreenResize", "{} not found", path);
            return false;
        }
        if (v->IsInt()) {
            value = v->GetInt();
            return true;
        }
        if (v->IsDouble()) {
            value = v->GetDouble();
            return true;
        }
        if (v->IsFloat()) {
            value = v->GetFloat();
            return true;
        }
        return false;
    }

    static void load_split_scale(
            const rapidjson::Document &doc, const std::string &path, float &scale) {
        const auto value = rapidjson::Pointer(path).Get(doc);
        if (!value) {
            return;
        }
        if (value->IsNumber()) {
            const double number = value->GetDouble();
            if (std::isfinite(number) && number >= split_region_setting::min_scale &&
                number <= split_region_setting::max_scale) {
                scale = static_cast<float>(number);
                return;
            }
        }
        log_warning("ScreenResize", "{} must be a number from {} to {}; using default",
            path, split_region_setting::min_scale, split_region_setting::max_scale);
        scale = split_region_setting::default_scale;
    }

    void ScreenResize::load_split_region(
            rapidjson::Document &doc, const std::string &path, split_region_setting &region) {
        load_int_value(doc, path + "offset_x", region.offset_x);
        load_int_value(doc, path + "offset_y", region.offset_y);
        load_split_scale(doc, path + "scale_x", region.scale_x);
        load_split_scale(doc, path + "scale_y", region.scale_y);
        load_bool_value(doc, path + "keep_aspect_ratio", region.keep_aspect_ratio);
    }

    void ScreenResize::load_split_config(
            rapidjson::Document &doc, const std::string &path, split_screen_setting &split) {
        load_bool_value(doc, path + "split_mode", split.enabled);
        const auto ratio = rapidjson::Pointer(path + "split_ratio").Get(doc);
        if (ratio) {
            if (ratio->IsNumber() && std::isfinite(ratio->GetDouble())) {
                split.ratio = static_cast<float>(std::clamp(
                    ratio->GetDouble(), split_screen_setting::min_ratio,
                    split_screen_setting::max_ratio));
            } else {
                log_warning("ScreenResize", "{}split_ratio must be a finite number", path);
            }
        }
        load_bool_value(doc, path + "split_swap_sides", split.swap_sides);
        load_split_region(doc, path + "split_left/", split.left);
        load_split_region(doc, path + "split_right/", split.right);
    }

    static void save_split_region(
            rapidjson::Document &doc, const std::string &path, const split_region_setting &region) {
        rapidjson::Pointer(path + "offset_x").Set(doc, region.offset_x);
        rapidjson::Pointer(path + "offset_y").Set(doc, region.offset_y);
        rapidjson::Pointer(path + "scale_x").Set(doc, region.scale_x);
        rapidjson::Pointer(path + "scale_y").Set(doc, region.scale_y);
        rapidjson::Pointer(path + "keep_aspect_ratio").Set(doc, region.keep_aspect_ratio);
    }

    static void save_split_config(
            rapidjson::Document &doc, const std::string &path, const split_screen_setting &split) {
        rapidjson::Pointer(path + "split_mode").Set(doc, split.enabled);
        rapidjson::Pointer(path + "split_ratio").Set(doc, split.ratio);
        rapidjson::Pointer(path + "split_swap_sides").Set(doc, split.swap_sides);
        save_split_region(doc, path + "split_left/", split.left);
        save_split_region(doc, path + "split_right/", split.right);
    }

    void ScreenResize::config_save() {
        rapidjson::Document doc;
        std::string config = fileutils::text_read(this->config_path);
        if (!config.empty()) {
            doc.Parse(config.c_str());
            log_misc("ScreenResize", "existing config file found");
        }
        if (!doc.IsObject()) {
            log_misc("ScreenResize", "clearing out config file");
            doc.SetObject();
        }

        // always save under per-game settings
        std::string root("/sp2x_games/" + eamuse_get_game() + "/");

        log_misc(
            "ScreenResize",
            "Game = {}, JSON path = {}",
            eamuse_get_game(),
            root);

        // full screen image settings
        rapidjson::Pointer(root + "enable_screen_resize").Set(doc, this->enable_screen_resize);
        rapidjson::Pointer(root + "enable_linear_filter").Set(doc, this->enable_linear_filter);
        for (size_t i = 0; i < std::size(this->scene_settings); i++) {
            auto& scene = this->scene_settings[i];
            const std::string prefix = fmt::format("scenes/{}/", i);
            rapidjson::Pointer(root + prefix + "offset_x").Set(doc, scene.offset_x);
            rapidjson::Pointer(root + prefix + "offset_y").Set(doc, scene.offset_y);
            rapidjson::Pointer(root + prefix + "scale_x").Set(doc, scene.scale_x);
            rapidjson::Pointer(root + prefix + "scale_y").Set(doc, scene.scale_y);
            rapidjson::Pointer(root + prefix + "keep_aspect_ratio").Set(doc, scene.keep_aspect_ratio);
            rapidjson::Pointer(root + prefix + "duplicate").Set(doc, scene.duplicate);

            save_split_config(doc, root + prefix, scene.split);
        }

        // windowed mode settings
        rapidjson::Pointer(root + "w_always_on_top").Set(doc, this->window_always_on_top);
        rapidjson::Pointer(root + "w_enable_resize").Set(doc, this->enable_window_resize);
        rapidjson::Pointer(root + "w_keep_aspect_ratio").Set(doc, this->client_keep_aspect_ratio);
        rapidjson::Pointer(root + "w_border_type").Set(doc, this->window_decoration);
        rapidjson::Pointer(root + "w_width").Set(doc, this->client_width);
        rapidjson::Pointer(root + "w_height").Set(doc, this->client_height);
        rapidjson::Pointer(root + "w_offset_x").Set(doc, this->window_offset_x);
        rapidjson::Pointer(root + "w_offset_y").Set(doc, this->window_offset_y);

        // build JSON
        rapidjson::StringBuffer buffer;
        rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(buffer);
        if (!doc.Accept(writer)) {
            log_warning("ScreenResize", "unable to serialize config; existing file left unchanged");
            return;
        }

        // save to file
        if (fileutils::write_config_file("ScreenResize", this->config_path, buffer.GetString())) {
            // this->config_dirty = false;
        } else {
            log_warning("ScreenResize", "unable to save config file");
        }
    }
}
