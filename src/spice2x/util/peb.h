#pragma once

#include <windows.h>
#include <winternl.h>
#include <string>
#include <vector>

namespace peb {

    // Keeps other threads from loading or unloading modules while the list is walked.
    // Don't log or wait for another thread while holding it.
    class LoaderLock {
        using LdrUnlockLoaderLock_t = NTSTATUS (NTAPI *)(ULONG, ULONG_PTR);

    public:
        LoaderLock();
        ~LoaderLock();

        LoaderLock(const LoaderLock &) = delete;
        LoaderLock &operator=(const LoaderLock &) = delete;

    private:
        ULONG_PTR cookie = 0;
        LdrUnlockLoaderLock_t unlock = nullptr;
    };

    const LDR_DATA_TABLE_ENTRY* entry_first();
    const LDR_DATA_TABLE_ENTRY* entry_next(const LDR_DATA_TABLE_ENTRY* entry);
    std::string entry_name(const LDR_DATA_TABLE_ENTRY* entry);
    const PEB* peb_get();
    void peb_print();
    void obtain_modules(std::vector<std::pair<std::string, HMODULE>> *modules);
}
