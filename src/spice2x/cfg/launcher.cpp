#include <windows.h>
#include <shlwapi.h>
#include <strsafe.h>

static int fail(const wchar_t *message) {
    MessageBoxW(nullptr, message, L"spicecfg", MB_OK | MB_ICONERROR);
    return 1;
}

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    // always run the adjacent executable, even when launched from a different directory
    wchar_t path[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (!length || length >= MAX_PATH || !PathRemoveFileSpecW(path) ||
            !PathAppendW(path, L"spice.exe")) {
        return fail(L"Could not determine the path to spice.exe.");
    }

    // forward the original arguments without reinterpreting quotes or backslashes
    static wchar_t command[32768];
    if (FAILED(StringCchPrintfW(command, ARRAYSIZE(command), L"\"%ls\" -cfg %ls",
            path, PathGetArgsW(GetCommandLineW())))) {
        return fail(L"The spicecfg command line is too long.");
    }

    STARTUPINFOW startup {};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process {};
    if (!CreateProcessW(path, command, nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
            nullptr, nullptr, &startup, &process)) {
        const DWORD error = GetLastError();
        wchar_t message[256];
        StringCchPrintfW(message, ARRAYSIZE(message),
                L"Could not start spice.exe (error %lu).\n"
                L"Place spicecfg.exe and spice.exe in the same folder.", error);
        return fail(message);
    }

    CloseHandle(process.hThread);
    DWORD code = 0;
    const bool ok = WaitForSingleObject(process.hProcess, INFINITE) == WAIT_OBJECT_0 &&
            GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hProcess);
    return ok ? static_cast<int>(code) : fail(L"Could not get the exit code of spice.exe.");
}
