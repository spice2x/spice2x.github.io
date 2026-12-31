#pragma once

#include <cstdint>

// ACR122U + pcsc-lite can cycle power and briefly report an empty field
// while the same FeliCa card is still held against the reader. React to
// insertion immediately, but wait for continuous absence before rearming.
class CardPresence {
    bool occupied = false;
    bool removing = false;
    std::uint64_t since = 0;

    // a failed read is tried again while the card is held, but not forever
    static constexpr unsigned MAX_READS = 10;
    static constexpr std::uint64_t RETRY_DELAY_MS = 250;
    bool unread = false;
    unsigned reads = 0;
    std::uint64_t retry_at = 0;

public:
    bool active() const { return occupied; }

    void insert() {
        removing = false;
        if (occupied) {
            return;
        }
        occupied = true;
        unread = true;
        reads = 0;
        retry_at = 0;
    }

    bool should_read(std::uint64_t now) const {
        return unread && !removing && now >= retry_at;
    }

    void read_done(bool handled, std::uint64_t now) {
        unread = !handled && ++reads < MAX_READS;
        retry_at = now + RETRY_DELAY_MS;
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
        unread = false;
        return true;
    }
};

// Retry the observed two-byte "no data" reply (63 00) at most four times
// for FeliCa cards. Never retry a successful read or other protocols.
inline bool retry_felica_id(bool felica, unsigned attempt, const std::uint8_t *response, unsigned size) {
    return felica && attempt < 4 && size == 2 && response[0] == 0x63 && response[1] == 0x00;
}
