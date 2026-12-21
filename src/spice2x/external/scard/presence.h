#pragma once

#include <cstdint>

// ACR122U + pcsc-lite can cycle power and briefly report an empty field
// while the same FeliCa card is still held against the reader. React to
// insertion immediately, but wait for continuous absence before rearming.
class CardPresence {
    bool occupied = false;
    bool removing = false;
    std::uint64_t since = 0;

public:
    bool active() const { return occupied; }

    bool insert() {
        removing = false;
        if (occupied) {
            return false;
        }
        occupied = true;
        return true;
    }

    void empty(std::uint64_t now) {
        if (occupied && !removing) {
            removing = true;
            since = now;
        }
    }

    bool removed(std::uint64_t now, std::uint64_t delay) {
        if (!removing || now < since || now - since < delay) {
            return false;
        }
        occupied = false;
        removing = false;
        return true;
    }
};

// Retry the observed two-byte "no data" reply (63 00) at most four times
// for FeliCa cards. Never retry a successful read or other protocols.
inline bool retry_felica_id(bool felica, unsigned attempt, const std::uint8_t *response, unsigned size) {
    return felica && attempt < 4 && size == 2 && response[0] == 0x63 && response[1] == 0x00;
}
