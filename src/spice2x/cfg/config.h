#pragma once

#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>

#include "external/tinyxml2/tinyxml2.h"

#include "game.h"

namespace launcher {
    struct Options;
}

// settings
extern std::string CONFIG_PATH_OVERRIDE;

struct ConfigKeypadBindings {
    std::string keypads[2];
    std::filesystem::path card_paths[2];
};

class Config {
public:
    static Config &getInstance();
    bool getStatus();
    bool createConfigFile();

    bool addGame(Game &game, bool save = true);

    // flush pending in-memory changes to disk; intended to be paired with
    // addGame(game, false) in bulk-init paths so we write the XML once instead
    // of once per game
    void save();

    bool updateBinding(const Game &game, const Button &button, int alternative);
    bool updateBinding(const Game &game, const Analog &analog);
    bool updateBinding(const Game &game, ConfigKeypadBindings &keypads);
    bool updateBinding(const Game &game, const Light &light, int alternative);
    bool updateBinding(const Game &game, const Option &option);

    std::vector<Button> getButtons(const std::string &game);
    std::vector<Button> getButtons(Game *);

    std::vector<Analog> getAnalogs(const std::string &game);
    std::vector<Analog> getAnalogs(Game *);

    ConfigKeypadBindings getKeypadBindings(const std::string &game);
    ConfigKeypadBindings getKeypadBindings(Game *);

    std::vector<Light> getLights(const std::string &game);
    std::vector<Light> getLights(Game *);

    std::unique_ptr<launcher::Options> getOptions(const std::string &game);
    std::unique_ptr<launcher::Options> getOptions(Game *);

private:
    Config();
    Config(const Config &);
    ~Config() = default;

    const Config &operator=(const Config &);

    tinyxml2::XMLDocument configFile;
    bool status;
    std::filesystem::path configLocation;
    std::filesystem::path configLocationTemp;

    bool firstFillConfigFile();
    void saveConfigFile();
};
