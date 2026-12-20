#pragma once

#include <cmath>

namespace games::popn {
    // Measure PikaPika subscreen Present intervals independent of desktop
    // refresh rate. Require six consecutive intervals near 120 Hz (within
    // 2 ms scheduling jitter per 50 ms window) before skipping every other
    // subscreen present; any late frame displays immediately.
    class PanelCadence {
        double start_ms = -1.0;
        unsigned intervals = 0;
        bool verified = false;

    public:
        bool skip(double now_ms) {
            const double expected = start_ms + (intervals + 1) * (1000.0 / 120.0);
            if (start_ms < 0.0 || std::abs(now_ms - expected) > 2.0) {
                start_ms = now_ms;
                intervals = 0;
                verified = false;
                return false;
            }
            if (++intervals == 6) {
                start_ms = now_ms;
                intervals = 0;
                verified = true;
            }
            return verified && (intervals % 2 == 1);
        }
    };
}
