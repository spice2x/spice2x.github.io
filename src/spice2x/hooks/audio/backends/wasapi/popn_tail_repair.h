#pragma once

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstring>

namespace hooks::audio {
    // Some Pop'n PikaPika mixers leave the last stereo pair of each 10 ms
    // (441-frame) block empty when redirected to shared WASAPI under Wine.
    // Detect recurring dropouts before adding a one-frame interpolation delay,
    // leaving intact streams and isolated zero crossings untouched.
    class PopnTailRepair {
        using Frame = int32_t[2];
        Frame previous[3] {};
        unsigned consecutive = 0;
        static constexpr unsigned threshold = 3;

    public:
        void process(unsigned char *block, unsigned frames, int frame_bytes, bool silent) {
            if (silent || frames != 441 || frame_bytes != static_cast<int>(sizeof(Frame))) {
                consecutive = 0;
                return;
            }

            Frame tail[3];
            std::memcpy(tail, block + frames * sizeof(Frame) - sizeof(tail), sizeof(tail));
            if (consecutive < threshold) {
                const bool missing = !tail[2][0] && !tail[2][1] && (tail[1][0] || tail[1][1]);
                consecutive = missing ? consecutive + 1 : 0;
                std::memcpy(previous, tail, sizeof(tail));
                return;
            }

            // Delay by one frame so cubic interpolation can use two neighbours
            // on each side of the previous block boundary.
            auto &last = previous[2];
            if (!last[0] && !last[1] && (previous[1][0] || previous[1][1])) {
                Frame first[2];
                std::memcpy(first, block, sizeof(first));
                for (int c = 0; c < 2; ++c) {
                    const int64_t v = (4LL * previous[1][c] + 4LL * first[0][c]
                            - previous[0][c] - first[1][c]) / 6;
                    last[c] = static_cast<int32_t>(std::clamp<int64_t>(v, INT32_MIN, INT32_MAX));
                }
            }
            std::memmove(block + sizeof(Frame), block, (frames - 1) * sizeof(Frame));
            std::memcpy(block, last, sizeof(last));
            std::memcpy(previous, tail, sizeof(tail));
        }
    };
}
