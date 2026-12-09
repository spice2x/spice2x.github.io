#include "eventlog.h"

#include <mutex>
#include <set>

#include "util/detour.h"
#include "util/logging.h"

namespace hooks::eventlog {
    static decltype(OpenEventLogA) *OpenEventLogA_orig = nullptr;
    static decltype(OpenEventLogW) *OpenEventLogW_orig = nullptr;
    static decltype(CloseEventLog) *CloseEventLog_orig = nullptr;
    static decltype(GetNumberOfEventLogRecords) *GetNumberOfEventLogRecords_orig = nullptr;
    static decltype(ReadEventLogA) *ReadEventLogA_orig = nullptr;
    static decltype(ReadEventLogW) *ReadEventLogW_orig = nullptr;

    // count and read calls only receive a handle, not the server name used at open
    static std::mutex handles_mutex;
    static std::set<HANDLE> local_log_handles;

    static HANDLE record_open(HANDLE handle, bool local) {
        // bookkeeping must not change the last error left by OpenEventLog
        auto error = GetLastError();
        {
            std::lock_guard lock(handles_mutex);
            if (local) {
                local_log_handles.insert(handle);
            } else {
                // another DLL may have closed a local handle without going through our hook
                local_log_handles.erase(handle);
            }
        }
        SetLastError(error);
        return handle;
    }

    static bool is_local_log(HANDLE handle) {
        std::lock_guard lock(handles_mutex);
        return local_log_handles.count(handle) != 0;
    }

    static HANDLE WINAPI OpenEventLogA_hook(LPCSTR server, LPCSTR source) {
        auto handle = OpenEventLogA_orig(server, source);
        return handle ? record_open(handle, !server || !*server) : nullptr;
    }

    static HANDLE WINAPI OpenEventLogW_hook(LPCWSTR server, LPCWSTR source) {
        auto handle = OpenEventLogW_orig(server, source);
        return handle ? record_open(handle, !server || !*server) : nullptr;
    }

    static BOOL WINAPI CloseEventLog_hook(HANDLE handle) {
        // finish removing this handle before another open can register its reused value
        std::unique_lock lock(handles_mutex);
        auto result = CloseEventLog_orig(handle);
        auto error = GetLastError();
        if (result) {
            local_log_handles.erase(handle);
        }
        lock.unlock();

        SetLastError(error);
        return result;
    }

    static BOOL WINAPI GetNumberOfEventLogRecords_hook(HANDLE handle, PDWORD count) {
        // let Windows validate the request; only replace a successful local count
        auto result = GetNumberOfEventLogRecords_orig(handle, count);
        auto error = GetLastError();

        if (result && is_local_log(handle)) {
            *count = 0;
        }
        SetLastError(error);
        return result;
    }

    static bool valid_read_flags(DWORD flags) {
        // exactly one positioning mode and one direction; pass unknown bits through to Windows
        switch (flags) {
            case EVENTLOG_SEQUENTIAL_READ | EVENTLOG_FORWARDS_READ:
            case EVENTLOG_SEQUENTIAL_READ | EVENTLOG_BACKWARDS_READ:
            case EVENTLOG_SEEK_READ | EVENTLOG_FORWARDS_READ:
            case EVENTLOG_SEEK_READ | EVENTLOG_BACKWARDS_READ:
                return true;
            default:
                return false;
        }
    }

    static BOOL read_event_log(decltype(ReadEventLogA) *original, HANDLE handle, DWORD flags,
            DWORD offset, LPVOID buffer, DWORD size, DWORD *bytes_read, DWORD *needed) {
        if (!valid_read_flags(flags) || !is_local_log(handle)) {
            return original(handle, flags, offset, buffer, size, bytes_read, needed);
        }

        if (!buffer || !bytes_read || !needed) {
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }

        // callers that read without checking the count should also see an empty log
        *bytes_read = 0;
        *needed = 0;
        SetLastError(ERROR_HANDLE_EOF);
        return FALSE;
    }

    static BOOL WINAPI ReadEventLogA_hook(HANDLE handle, DWORD flags, DWORD offset, LPVOID buffer,
            DWORD size, DWORD *bytes_read, DWORD *needed) {
        return read_event_log(ReadEventLogA_orig, handle, flags, offset, buffer, size, bytes_read, needed);
    }

    static BOOL WINAPI ReadEventLogW_hook(HANDLE handle, DWORD flags, DWORD offset, LPVOID buffer,
            DWORD size, DWORD *bytes_read, DWORD *needed) {
        return read_event_log(ReadEventLogW_orig, handle, flags, offset, buffer, size, bytes_read, needed);
    }

    void init(HMODULE module) {
        // some games like SDVX read the Application event log, one record at a time, looking for
        // Windows activation timestamps; present local logs as empty to avoid these scans.
        if (!module) {
            return;
        }

        constexpr auto dll = "advapi32.dll";
        if (!detour::iat_find("OpenEventLogA", module, dll) &&
            !detour::iat_find("OpenEventLogW", module, dll)) {
            return;
        }

        CloseEventLog_orig = detour::iat_try("CloseEventLog", CloseEventLog_hook, module, dll);
        if (!CloseEventLog_orig) {
            log_misc("eventlog", "no CloseEventLog import; leaving event log access unchanged");
            return;
        }

        GetNumberOfEventLogRecords_orig = detour::iat_try(
                "GetNumberOfEventLogRecords", GetNumberOfEventLogRecords_hook, module, dll);
        ReadEventLogA_orig = detour::iat_try("ReadEventLogA", ReadEventLogA_hook, module, dll);
        ReadEventLogW_orig = detour::iat_try("ReadEventLogW", ReadEventLogW_hook, module, dll);
        if (!GetNumberOfEventLogRecords_orig && !ReadEventLogA_orig && !ReadEventLogW_orig) {
            return;
        }

        // start tracking opens only after we can intercept reads or counts and observe closes
        OpenEventLogA_orig = detour::iat_try("OpenEventLogA", OpenEventLogA_hook, module, dll);
        OpenEventLogW_orig = detour::iat_try("OpenEventLogW", OpenEventLogW_hook, module, dll);
        if (OpenEventLogA_orig || OpenEventLogW_orig) {
            log_info("eventlog", "hooks installed");
        }
    }
}
