/**
 * MIT-License
 * Copyright (c) 2018 by nolm <nolan@nolm.name>
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to
 * deal in the Software without restriction, including without limitation the
 * rights to use, copy, modify, merge, publish, distribute, sublicense, and/or
 * sell copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
 * IN THE SOFTWARE.
 *
 * Modified version.
 */

#ifndef NO_SCARD

#include "scard.h"
#include "presence.h"

#include <windows.h>
#include <winscard.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <thread>
#include <type_traits>
#include <vector>

#include "hooks/sleephook.h"
#include "util/logging.h"
#include "util/sysutils.h"
#include "util/time.h"
#include "util/utils.h"

#define MAX_APDU_SIZE 255
#define SCARD_POLL_INTERVAL_MS 100
#define SCARD_WINE_ABSENCE_MS 1100

// set to detect all cards, reduce polling rate to 500ms.
// based off acr122u reader, see page 26 in api document.
// https://www.acs.com.hk/en/download-manual/419/API-ACR122U-2.04.pdf
#define PICC_OPERATING_PARAMS 0xDFu
static const BYTE PICC_OPERATING_PARAM_CMD[5] = {0xFFu, 0x00u, 0x51u, PICC_OPERATING_PARAMS, 0x00u};

// return bytes from device
#define PICC_SUCCESS 0x90u

static const BYTE UID_CMD[5] = { 0xFFu, 0xCAu, 0x00u, 0x00u, 0x00u };

enum scard_atr_protocol {
    SCARD_ATR_PROTOCOL_ISO14443_PART3 = 0x03,
    SCARD_ATR_PROTOCOL_ISO15693_PART3 = 0x0B,
    SCARD_ATR_PROTOCOL_ISO15693_PART4 = 0x0C,
    SCARD_ATR_PROTOCOL_FELICA_212K = 0x11,
    SCARD_ATR_PROTOCOL_FELICA_424K = 0x12,
};

namespace {
    struct WinSCardApi {
        HMODULE module = nullptr;
        decltype(&SCardEstablishContext) EstablishContext = nullptr;
        decltype(&SCardReleaseContext) ReleaseContext = nullptr;
        decltype(&SCardListReadersA) ListReaders = nullptr;
        decltype(&SCardFreeMemory) FreeMemory = nullptr;
        decltype(&SCardGetStatusChangeA) GetStatusChange = nullptr;
        decltype(&SCardConnectA) Connect = nullptr;
        decltype(&SCardDisconnect) Disconnect = nullptr;
        decltype(&SCardTransmit) Transmit = nullptr;
        decltype(&SCardStatusA) Status = nullptr;
        LPCSCARD_IO_REQUEST pci_t0 = nullptr;
        LPCSCARD_IO_REQUEST pci_t1 = nullptr;

        bool load() {
            if (module != nullptr) {
                return true;
            }
            HMODULE mod = LoadLibraryW(L"winscard.dll");
            if (mod == nullptr) {
                log_warning("scard", "could not load winscard.dll (error {}); smart card support unavailable",
                        GetLastError());
                return false;
            }
            auto resolve = [mod](auto &fn, const char *name) {
                fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(GetProcAddress(mod, name));
                return fn != nullptr;
            };
            const bool ok =
                resolve(EstablishContext, "SCardEstablishContext") &&
                resolve(ReleaseContext, "SCardReleaseContext") &&
                resolve(ListReaders, "SCardListReadersA") &&
                resolve(FreeMemory, "SCardFreeMemory") &&
                resolve(GetStatusChange, "SCardGetStatusChangeA") &&
                resolve(Connect, "SCardConnectA") &&
                resolve(Disconnect, "SCardDisconnect") &&
                resolve(Transmit, "SCardTransmit") &&
                resolve(Status, "SCardStatusA");
            if (!ok) {
                log_warning("scard", "winscard.dll is missing required PC/SC exports");
                FreeLibrary(mod);
                return false;
            }
            static const SCARD_IO_REQUEST fallback_t0 = { SCARD_PROTOCOL_T0, sizeof(SCARD_IO_REQUEST) };
            static const SCARD_IO_REQUEST fallback_t1 = { SCARD_PROTOCOL_T1, sizeof(SCARD_IO_REQUEST) };
            const auto *sym_t0 = reinterpret_cast<LPCSCARD_IO_REQUEST>(GetProcAddress(mod, "g_rgSCardT0Pci"));
            const auto *sym_t1 = reinterpret_cast<LPCSCARD_IO_REQUEST>(GetProcAddress(mod, "g_rgSCardT1Pci"));
            pci_t0 = sym_t0 ? sym_t0 : &fallback_t0;
            pci_t1 = sym_t1 ? sym_t1 : &fallback_t1;
            module = mod;
            return true;
        }
    };

    struct CardGuard {
        const WinSCardApi &api;
        SCARDHANDLE handle = 0;

        void disconnect() {
            if (handle) {
                const LONG ret = api.Disconnect(handle, SCARD_LEAVE_CARD);
                if (ret != SCARD_S_SUCCESS) {
                    log_info("scard", "failed SCardDisconnect: 0x{:08x}", static_cast<unsigned>(ret));
                }
                handle = 0;
            }
        }

        ~CardGuard() { disconnect(); }
    };
}

static std::atomic<bool> should_exit { false };
static WinSCardApi winscard_api {};

winscard_config_t WINSCARD_CONFIG = {};

// Returns false if the read failed and is worth trying again.
static bool scard_update(SCARDCONTEXT hContext, LPCSTR readerName, uint8_t unit_no) {
    const bool wine = sysutils::is_wine();

    // Connect to the smart card.
    LONG lRet = 0;
    SCARDHANDLE hCard{};
    DWORD dwActiveProtocol{};
    for (int retry = 0; retry < 10; retry++) {
        if ((lRet = winscard_api.Connect(hContext, readerName, SCARD_SHARE_EXCLUSIVE,
                SCARD_PROTOCOL_T0 | SCARD_PROTOCOL_T1, &hCard, &dwActiveProtocol)) == SCARD_S_SUCCESS) {
            break;
        }
        Sleep(20);
    }

    if (lRet != SCARD_S_SUCCESS) {
        log_warning("scard", "error connecting to the card: 0x{:08x}", static_cast<unsigned>(lRet));
        return false;
    }

    // Disconnect cleanly on every exit path so the reader is not left locked.
    CardGuard connection { winscard_api, hCard };

    // set the reader params (pcsc-lite under Wine already configures the reader)
    lRet = 0;
    auto pci = dwActiveProtocol == SCARD_PROTOCOL_T1 ? winscard_api.pci_t1 : winscard_api.pci_t0;
    DWORD cbRecv = MAX_APDU_SIZE;
    BYTE pbRecv[MAX_APDU_SIZE];
    if (!wine) {
        if ((lRet = winscard_api.Transmit(hCard, pci, PICC_OPERATING_PARAM_CMD, sizeof(PICC_OPERATING_PARAM_CMD),
                nullptr, pbRecv, &cbRecv)) != SCARD_S_SUCCESS) {
            log_warning("scard", "error setting PICC params: 0x{:08x}", static_cast<unsigned>(lRet));
            return false;
        }

        if (cbRecv > 2 && pbRecv[0] != PICC_SUCCESS && pbRecv[1] != PICC_OPERATING_PARAMS) {
            log_warning("scard", "PICC params not valid 0x{:02x} != 0x{:02x}",
                    static_cast<unsigned>(pbRecv[1]), static_cast<unsigned>(PICC_OPERATING_PARAMS));
            return false;
        }
    }

    // Read ATR to determine card type.
    CHAR szReader[200];
    DWORD cchReader = 200;
    BYTE atr[32];
    DWORD cByteAtr = 32;
    lRet = winscard_api.Status(hCard, szReader, &cchReader, nullptr, nullptr, atr, &cByteAtr);
    if (lRet != SCARD_S_SUCCESS) {
        log_warning("scard", "error getting card status: 0x{:08x}", static_cast<unsigned>(lRet));
        return false;
    }

    // Only care about 20-byte ATRs returned by arcade-type smart cards
    if (cByteAtr != 20) {
        log_warning("scard", "ignoring card with len(atr) = {} ({})", cByteAtr, bin2hex(atr, cByteAtr));
        return true;
    } else {
        // https://pcsc-tools.apdu.fr/smartcard_list.txt
        log_misc("scard", "atr string (format of card) = {}", bin2hex(atr, cByteAtr));
    }

    // Figure out if we should reverse the UID returned by the card based on the ATR protocol
    BYTE cardProtocol = atr[12];
    BOOL shouldReverseUid = false;
    bool is_felica = false;
    if (cardProtocol == SCARD_ATR_PROTOCOL_ISO14443_PART3) {
        log_info("scard", "card protocol: ISO14443_PART3");
    } else if (cardProtocol == SCARD_ATR_PROTOCOL_ISO15693_PART3) {
        log_info("scard", "card protocol: ISO15693_PART3");
        shouldReverseUid = true;
    } else if (cardProtocol == SCARD_ATR_PROTOCOL_ISO15693_PART4) {
        log_info("scard", "card protocol: ISO15693_PART4");
        shouldReverseUid = true;
    } else if (cardProtocol == SCARD_ATR_PROTOCOL_FELICA_212K) {
        log_info("scard", "card protocol: FELICA_212K");
        is_felica = true;
    } else if (cardProtocol == SCARD_ATR_PROTOCOL_FELICA_424K) {
        log_info("scard", "card protocol: FELICA_424K");
        is_felica = true;
    } else {
        log_warning("scard", "Unknown NFC Protocol: 0x{:02x}", static_cast<unsigned>(cardProtocol));
        //return;
    }

    // Read UID (ACR122U + pcsc-lite may briefly reply 63 00 before a FeliCa ID is ready)
    for (unsigned attempt = 0;; ++attempt) {
        cbRecv = MAX_APDU_SIZE;
        lRet = winscard_api.Transmit(hCard, pci, UID_CMD, sizeof(UID_CMD), nullptr, pbRecv, &cbRecv);
        if (!wine || lRet != SCARD_S_SUCCESS || should_exit.load() ||
                !retry_felica_id(is_felica, attempt, pbRecv, cbRecv)) {
            break;
        }
        Sleep(25);
    }
    if (lRet != SCARD_S_SUCCESS) {
        log_warning("scard", "error querying card UID: 0x{:08x}", static_cast<unsigned>(lRet));
        return false;
    }

    // check response
    // 2 bytes minimum for response code
    // 3+ bytes for response code plus one byte card number
    if (cbRecv < 3) {
        if (cbRecv < 2) {
            log_warning("scard", "UID query failed - not enough bytes ({})", cbRecv);
        } else {
            log_warning("scard", "UID query failed - received {:x} {:x} ({} bytes)", pbRecv[0], pbRecv[1], cbRecv);
        }
        return false;
    }

    // according to ACS's spec the response format is
    //     UID(LSB)... UID(MSB) 90 00
    // 90 00 is the success code, but previously this code was using it as if it was part of the UID
    // fix this by decrementing cbRecv, but preserve the old behavior for compatibility if no flags are set
    // (this wouldn't have mattered for actual FeliCa cards since the 9000 would have been truncated)
    if (WINSCARD_CONFIG.add_padding_to_old_cards || WINSCARD_CONFIG.add_padding_to_felica) {
        cbRecv -= 2;
    }

    // release exclusive card connection before invoking game callbacks
    connection.disconnect();

    log_misc("scard", "reader unit no: {}, raw card number from reader: {}", unit_no, bin2hex(pbRecv, cbRecv));

    if (cbRecv < 8) {
        log_misc("scard", "padding card uid to 8 bytes by adding zeroes at the end");
        memset(&pbRecv[cbRecv], 0, 8 - cbRecv);
    } else if (cbRecv > 8) {
        log_misc("scard", "taking first 8 bytes of len(uid) = {}", cbRecv);
    }

    // Copy UID to struct, reversing if necessary
    card_info_t card_info;
    if (shouldReverseUid) {
        for (DWORD i = 0; i < 8; i++) {
            card_info.uid[i] = pbRecv[7 - i];
        }
    } else {
        memcpy(card_info.uid, pbRecv, 8);
    }

    // add prefix if the user wants to override card number for compatibility
    // don't do it if the card already begins with e00401
    bool add_prefix =
        (is_felica && WINSCARD_CONFIG.add_padding_to_felica) ||
        (!is_felica && WINSCARD_CONFIG.add_padding_to_old_cards);
    if (add_prefix &&
        !(card_info.uid[0] == 0xe0 && card_info.uid[1] == 0x04 && card_info.uid[2] == 0x01)) {
        // abcd ef12 3456 0000 => e004 01ab cdef 1234
        log_misc("scard", "adding E00401 prefix to card for compatibility (-scardfix)");

        uint8_t uid[8];
        uid[0] = 0xe0;
        uid[1] = 0x04;
        uid[2] = 0x01;
        for (DWORD i = 3; i < 8; i++) {
            uid[i] = card_info.uid[i - 3];
        }
        memcpy(card_info.uid, uid, 8);
    }

    log_info("scard", "reader unit no: {}, card number to be inserted into game: {}", unit_no, bin2hex(card_info.uid, 8));

    // set card type to 1
    card_info.card_type = 1;

    // update toggle
    bool flip_order = WINSCARD_CONFIG.flip_order;
    if (WINSCARD_CONFIG.flip_order) {
        log_info("scard", "Flip order of readers since -scardflip option is set");
    }
    if (WINSCARD_CONFIG.toggle_order && (GetKeyState(VK_NUMLOCK) & 1) > 0) {
        log_info("scard", "Flip order of readers since Num Lock is on");
        flip_order = !flip_order;
    }

    // callback
    if (WINSCARD_CONFIG.cardinfo_callback) {
        WINSCARD_CONFIG.cardinfo_callback(flip_order ? ~unit_no : unit_no, &card_info);
    }

    return true;
}

void scard_clear(uint8_t unitNo) {

    // reset
    card_info_t empty_cardinfo{};

    // callback
    if (WINSCARD_CONFIG.cardinfo_callback)
        WINSCARD_CONFIG.cardinfo_callback(WINSCARD_CONFIG.flip_order ? ~unitNo : unitNo, &empty_cardinfo);
}

static void scard_loop_wine(SCARDCONTEXT hContext, SCARD_READERSTATEA *readers, uint8_t count) {
    // Wine can rewrite dwCurrentState and pcsc-lite can momentarily report empty
    // while a FeliCa card is still held. Track physical presence separately.
    CardPresence cards[2];
    bool connected = true;
    while (connected && !should_exit.load()) {
        const LONG lRet = winscard_api.GetStatusChange(hContext, SCARD_POLL_INTERVAL_MS, readers, count);
        if (lRet != SCARD_S_SUCCESS && lRet != SCARD_E_TIMEOUT) {
            log_warning("scard", "reader connection lost: 0x{:08x}", static_cast<unsigned>(lRet));
            break;
        }
        for (uint8_t unit = 0; unit < count; ++unit) {
            // reading a card in the other reader can take a while
            const auto now = static_cast<std::uint64_t>(get_performance_milliseconds());
            if (cards[unit].removed(now, SCARD_WINE_ABSENCE_MS)) {
                scard_clear(unit);
            }
            auto &reader = readers[unit];
            if (lRet != SCARD_E_TIMEOUT && (reader.dwEventState & SCARD_STATE_CHANGED)) {
                const DWORD state = reader.dwEventState & ~SCARD_STATE_CHANGED;
                reader.dwCurrentState = state;
                if (state & (SCARD_STATE_UNKNOWN | SCARD_STATE_UNAVAILABLE)) {
                    connected = false;
                    break;
                }
                if (state & SCARD_STATE_EMPTY) {
                    cards[unit].empty(now);
                } else if (state & SCARD_STATE_PRESENT) {
                    cards[unit].insert();
                }
            }
            if (cards[unit].should_read(now)) {
                const bool handled = scard_update(hContext, reader.szReader, unit);
                cards[unit].read_done(
                        handled, static_cast<std::uint64_t>(get_performance_milliseconds()));
            }
        }
        // Some Wine versions return repeated empty notifications immediately.
        if (lRet == SCARD_S_SUCCESS) {
            Sleep(25);
        }
    }
    for (uint8_t unit = 0; unit < count; ++unit) {
        if (cards[unit].active()) {
            scard_clear(unit);
        }
    }
}

void scard_loop(SCARDCONTEXT hContext, LPCSTR slot0_reader_name, LPCSTR slot1_reader_name, uint8_t reader_count) {
    LONG lRet = 0;
    SCARD_READERSTATEA reader_states[2] = {
        {
            .szReader = slot0_reader_name,
            .pvUserData = nullptr,
            .dwCurrentState = SCARD_STATE_UNAWARE,
            .dwEventState = 0,
            .cbAtr = 0,
            .rgbAtr = { 0 },
        },
        {
            .szReader = slot1_reader_name,
            .pvUserData = nullptr,
            .dwCurrentState = SCARD_STATE_UNAWARE,
            .dwEventState = 0,
            .cbAtr = 0,
            .rgbAtr = { 0 },
        },
    };

    if (reader_count < 1) {
        return;
    }

    if (sysutils::is_wine()) {
        scard_loop_wine(hContext, reader_states, reader_count);
        return;
    }

    while (!should_exit.load()) {
        lRet = winscard_api.GetStatusChange(hContext, SCARD_POLL_INTERVAL_MS, reader_states, reader_count);
        if (lRet == SCARD_E_TIMEOUT) {
            continue;
        } else if (lRet != SCARD_S_SUCCESS) {
            log_warning("scard", "failed SCardGetStatusChange: 0x{:08x}", static_cast<unsigned>(lRet));

            // scard service disappeared, probably because the last reader was unplugged
            if (lRet == SCARD_E_SERVICE_STOPPED) {
                log_warning(
                    "scard",
                    "scard service stopped, polling will stop; "
                    "the smart card reader was likely unplugged");
                break;
            }

            // SCardGetStatusChange can return immediately on some error states;
            // wait a bit to prevent excessive polling
            Sleep(SCARD_POLL_INTERVAL_MS * 10);
            continue;
        }

        for (uint8_t unit_no = 0; unit_no < reader_count; unit_no++) {
            if (!(reader_states[unit_no].dwEventState & SCARD_STATE_CHANGED)) {
                continue;
            }

            DWORD newState = reader_states[unit_no].dwEventState ^ SCARD_STATE_CHANGED;
            bool wasCardPresent = (reader_states[unit_no].dwCurrentState & SCARD_STATE_PRESENT) > 0;
            if (newState & SCARD_STATE_UNAVAILABLE) {
                log_misc("scard", "new card state: unavailable");
                Sleep(SCARD_POLL_INTERVAL_MS);
            } else if (newState & SCARD_STATE_EMPTY) {
                log_misc("scard", "new card state: empty");
                scard_clear(unit_no);
            } else if (newState & SCARD_STATE_PRESENT && !wasCardPresent) {
                log_misc("scard", "new card state: present");
                scard_update(hContext, reader_states[unit_no].szReader, unit_no);
            }

            reader_states[unit_no].dwCurrentState = reader_states[unit_no].dwEventState;
        }
    }
}

static void scard_listen_once(SCARDCONTEXT hContext) {
    const bool wine = sysutils::is_wine();
    LPSTR reader_list = nullptr;
    DWORD pcchReaders = SCARD_AUTOALLOCATE;
    LONG lRet = winscard_api.ListReaders(hContext, nullptr, reinterpret_cast<LPSTR>(&reader_list), &pcchReaders);

    if (lRet != SCARD_S_SUCCESS) {
        if (lRet == SCARD_E_NO_READERS_AVAILABLE) {
            if (!wine) {
                log_info("scard", "no readers available, waiting 1000ms...");
            }
        } else {
            log_warning("scard", "failed SCardListReaders: 0x{:08x}", static_cast<unsigned>(lRet));
        }
        return;
    }

    std::vector<LPCSTR> available;
    for (LPCSTR reader = reader_list; *reader; reader += std::strlen(reader) + 1) {
        log_info("scard", "found reader: {}", reader);
        available.push_back(reader);
    }

    const auto count = static_cast<uint8_t>(std::min<size_t>(2, available.size()));
    const char *preferred[2] = { WINSCARD_CONFIG.slot0_reader_name, WINSCARD_CONFIG.slot1_reader_name };
    for (uint8_t i = 0; i < count; ++i) {
        if (!preferred[i] || !preferred[i][0]) {
            continue;
        }
        const auto it = std::find_if(available.begin(), available.end(),
                [&](LPCSTR name) { return std::strcmp(name, preferred[i]) == 0; });
        if (it != available.end()) {
            std::iter_swap(available.begin() + i, it);
        }
    }

    LPCSTR slot0 = count >= 1 ? available[0] : nullptr;
    LPCSTR slot1 = count >= 2 ? available[1] : nullptr;
    if (slot0) {
        log_info("scard", "using reader slot 0: {}", slot0);
    }
    if (slot1) {
        log_info("scard", "using reader slot 1: {}", slot1);
    }
    if (count > 0) {
        scard_loop(hContext, slot0, slot1, count);
    }

    winscard_api.FreeMemory(hContext, reader_list);
}

int scard_threadmain() {
    if (!winscard_api.load()) {
        return 0;
    }

    const bool wine = sysutils::is_wine();
    while (!should_exit.load()) {
        SCARDCONTEXT hContext = 0;
        const LONG lRet = winscard_api.EstablishContext(SCARD_SCOPE_USER, nullptr, nullptr, &hContext);
        if (lRet == SCARD_S_SUCCESS) {
            scard_listen_once(hContext);
            winscard_api.ReleaseContext(hContext);
        } else {
            log_warning("scard", "failed to establish SCard context: 0x{:08x}", static_cast<unsigned>(lRet));
            if (!wine) {
                return lRet;
            }
        }
        if (!should_exit.load()) {
            Sleep(1000);
        }
    }

    log_misc("scard", "exiting main thread");
    return 0;
}

void scard_threadstart() {
    std::thread t(scard_threadmain);
    t.detach();
}

void scard_fini() {
    should_exit.store(true);
}

#endif
