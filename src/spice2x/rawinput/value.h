#pragma once

#include <cstddef>
#include <vector>

namespace rawinput {
    // unlike digital edges, an axis change cannot be undone by flipping a bit
    template<class T>
    struct ValueHistory {
        struct Change {
            double time;
            T before;
            T after;
        };
        static constexpr size_t CAPACITY = 32;
        std::vector<Change> changes;
        size_t count = 0;

        void update(T before, T after, double time) {
            if (before == after) {
                return;
            }
            if (changes.empty()) {
                changes.resize(CAPACITY);
            }
            if (count && changes[(count - 1) % CAPACITY].time == time) {
                changes[(count - 1) % CAPACITY].after = after;
                return;
            }
            changes[count % CAPACITY] = {time, before, after};
            ++count;
        }

        // replay (previous, cutoff] and return the value at the cutoff
        template<class Visitor>
        T read(T current, double previous, double cutoff, Visitor visit) const {
            const auto oldest = count > CAPACITY ? count - CAPACITY : 0;
            auto end = count;
            while (end > oldest && changes[(end - 1) % CAPACITY].time > cutoff) {
                --end;
                current = changes[end % CAPACITY].before;
            }
            if (previous != 0.0) {
                auto first = end;
                while (first > oldest && changes[(first - 1) % CAPACITY].time > previous) {
                    --first;
                }
                for (auto i = first; i < end; ++i) {
                    visit(changes[i % CAPACITY]);
                }
            }
            return current;
        }
    };
}
