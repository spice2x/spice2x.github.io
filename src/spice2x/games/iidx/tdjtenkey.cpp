#include "tdjtenkey.h"

#include <iterator>

#include "misc/eamuse.h"
#include "util/detour.h"
#include "util/logging.h"
#include "util/sigscan.h"

namespace games::iidx::tdjtenkey {

    using KeyQuery = bool (*)(void *manager, unsigned int player, unsigned int key);
    using InputUpdate = intptr_t (*)(void *manager);

    // IIDX queries logical keys regardless of the shuffled PIN layout.
    // the reader's bitmask uses physical column order.
    constexpr eam_io_keypad_scan_code SCAN_CODES[] = {
        EAM_IO_KEYPAD_0, EAM_IO_KEYPAD_1, EAM_IO_KEYPAD_2, EAM_IO_KEYPAD_3,
        EAM_IO_KEYPAD_4, EAM_IO_KEYPAD_5, EAM_IO_KEYPAD_6, EAM_IO_KEYPAD_7,
        EAM_IO_KEYPAD_8, EAM_IO_KEYPAD_9,
        EAM_IO_KEYPAD_00, // erase during PIN entry
        EAM_IO_KEYPAD_DECIMAL,
    };

    struct Keypad {
        uint16_t pressed = 0;
        uint16_t held = 0;

        void update(uint16_t down) {
            // IIDX considers a key held only after its first frame
            const auto previous_down = pressed | held;
            pressed = down & ~previous_down;
            held = down & previous_down;
        }
    };

    static Keypad keypads[2];
    static InputUpdate update_orig = nullptr;

    // sample once per game update so repeated queries see the same press
    static intptr_t update_hook(void *manager) {
        for (size_t player = 0; player < std::size(keypads); ++player) {
            keypads[player].update(eamuse_get_keypad_state(player));
        }
        return update_orig(manager);
    }

    // PIN and press both use the first frame, but may need separate trampolines
    enum class Query { Press, Hold, Pin };

    template<Query Q>
    struct QueryHook {
        static inline KeyQuery original = nullptr;

        static bool matches_keypad(unsigned int player, unsigned int key) {
            if (player >= std::size(keypads) || key >= std::size(SCAN_CODES)) {
                return false;
            }
            const auto &pad = keypads[player];
            const auto buttons = Q == Query::Hold ? pad.held : pad.pressed;
            return (buttons & (1 << SCAN_CODES[key])) != 0;
        }

        static bool read(void *manager, unsigned int player, unsigned int key) {
            return matches_keypad(player, key) || original(manager, player, key);
        }

        static bool install(KeyQuery target, const char *name) {
            if (!detour::trampoline_try(target, read, &original)) {
                log_warning("iidx", "failed to hook TDJ keypad {} query", name);
                return false;
            }
            return true;
        }
    };

    void attach(HMODULE module) {
        const auto code = sigscan::code_section(module);
        if (code.empty()) {
            log_warning("iidx", "cannot locate game code for TDJ keypad input");
            return;
        }

        // note: iidx30 003 DLL doesn't match any of these!

        // the update prologue varies across releases. match the last button poll
        // and resolve the function entry using x64 unwind metadata.
        const auto update = reinterpret_cast<InputUpdate>(sigscan::find_unique_function(code,
            "??8B06"         // mov rax, [rsi or r14]     ; input device vtable
            "8B531C"         // mov edx, [rbx+0x1c]       ; button ID
            "??8BCE"         // mov rcx, rsi or r14       ; input device
            "FF50??"         // call [rax+disp8]          ; poll button
            "84C0"           // test al, al
            "7404"           // jz short +4
            "440B??20"       // or reg32, [rbx+0x20]      ; accumulate button mask
            "488B4310"       // mov rax, [rbx+0x10]       ; next tree link
            "80781900"));    // cmp byte ptr [rax+0x19], 0

        // each query signature is split around the call (E8 rel32) to the game function
        const auto pin = reinterpret_cast<KeyQuery>(sigscan::find_unique_call(code,
            "8BD5"           // mov edx, ebp             ; player
            "448BC7"         // mov r8d, edi             ; logical key
            "488BC8",        // mov rcx, rax             ; input manager
            "84C0"           // test al, al
            "7554"           // jnz short +0x54          ; key pressed
            "4883C604"       // add rsi, 4               ; next PIN key
            "493BF6"));      // cmp rsi, r14             ; end of key list

        const auto press = reinterpret_cast<KeyQuery>(sigscan::find_unique_call(code,
            "448BC3"         // mov r8d, ebx             ; logical key
            "8BD6"           // mov edx, esi             ; player
            "488BC8",        // mov rcx, rax             ; input manager
            "84C0"           // test al, al
            "7509"           // jnz short +0x09          ; key pressed
            "FFC3"           // inc ebx                  ; next key
            "83FB0C"         // cmp ebx, 12
            "7CE3"));        // jl short -0x1d           ; loop through all 12 keys

        const auto hold = reinterpret_cast<KeyQuery>(sigscan::find_unique_call(code,
            "4533C0"         // xor r8d, r8d             ; key 0
            "8BD7"           // mov edx, edi             ; player
            "488BC8",        // mov rcx, rax             ; input manager
            "84C0"           // test al, al
            "488D05????????" // lea rax, [rip+disp32]
            "480F45D8"));    // cmovne rbx, rax          ; select if held

        if (!pin || !press || !hold || !update) {
            log_info("iidx",
                "TDJ keypad signatures not recognized: PIN={}, press={}, hold={}, update={}",
                pin != nullptr, press != nullptr, hold != nullptr, update != nullptr);
            return;
        }

        if (!QueryHook<Query::Press>::install(press, "press") ||
            !QueryHook<Query::Hold>::install(hold, "hold")) {
            return;
        }

        // iidx27 (003-2020092900) uses the regular press query for PINs too
        if (pin != press && !QueryHook<Query::Pin>::install(pin, "PIN")) {
            return;
        }

        // start sampling last so partially installed hooks only pass through game input
        if (!detour::trampoline_try(update, update_hook, &update_orig)) {
            log_warning("iidx", "failed to hook TDJ input update");
            return;
        }

        log_info("iidx", "enabled direct TDJ keypad input");
    }
}
