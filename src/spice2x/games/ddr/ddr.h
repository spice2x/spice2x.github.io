#pragma once

#include "games/game.h"
#include <cstdint>

namespace games::ddr {

    inline constexpr char UNITY_DATA_DIR[] = "game/stomp_Data";

    // settings
    extern bool SDMODE;
    extern bool NO_CODEC_REGISTRATION;

    // Buffers to store RGB data for tape LEDs on gold cabinets
    const size_t TAPELED_DEVICE_COUNT = 11;
    extern uint8_t DDR_TAPELEDS[TAPELED_DEVICE_COUNT][50][3];

    class DDRGame : public games::Game {
    public:
        explicit DDRGame(bool unity);
        virtual void pre_attach() override;
        virtual void attach() override;
        virtual void detach() override;

    private:
        const bool unity;
        void register_codecs();
    };

    void get_analog_x_axis(int player, bool &left, bool &right);
    void get_analog_y_axis(int player, bool &up, bool &down);
}
