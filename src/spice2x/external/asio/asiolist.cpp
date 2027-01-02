#include "asiolist.h"

#include <string>
#include <windows.h>

#include "util/logging.h"

#include "iasiodrv.h"

#define ASIODRV_DESC "description"
#define INPROC_SERVER "InprocServer32"
#define ASIO_PATH "software\\asio"
#define COM_CLSID "clsid"

static bool find_driver_path(const char *clsid, AsioDriver &driver) {
    // registry keys are case-insensitive, so no scan or case folding is needed.
    const auto key = std::string(COM_CLSID "\\") + clsid + "\\" INPROC_SERVER;
    HKEY server;
    if (RegOpenKeyExA(HKEY_CLASSES_ROOT, key.c_str(), 0, KEY_QUERY_VALUE, &server)
            != ERROR_SUCCESS) {
        return false;
    }

    DWORD type;
    DWORD size = sizeof(driver.dll_path);
    auto result = RegQueryValueExA(server, nullptr, nullptr, &type,
            reinterpret_cast<LPBYTE>(driver.dll_path), &size);
    RegCloseKey(server);

    // the path is for logging only. let COM load by CLSID so missing DLLs don't
    // renumber later drivers and lossy ANSI paths don't exclude valid drivers.
    return result == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ)
            && size > 0 && driver.dll_path[size - 1] == '\0';
}

static bool new_driver_struct(HKEY hkey, char *key_name, size_t id, AsioDriver &driver) {
    HKEY hksub;
    char data_buffer[256];
    wchar_t clsid[100];
    DWORD data_type, data_size;
    LONG cr;

    if ((cr = RegOpenKeyExA(hkey, (LPCTSTR)key_name, 0, KEY_READ, &hksub)) == ERROR_SUCCESS) {
        data_type = REG_SZ;
        data_size = 256;
        cr = RegQueryValueExA(hksub, COM_CLSID, nullptr, &data_type, (LPBYTE)data_buffer, &data_size);
        if (cr == ERROR_SUCCESS && data_type == REG_SZ && data_size > 0
                && data_buffer[data_size - 1] == '\0' && data_buffer[0] == '{') {
            if (MultiByteToWideChar(CP_ACP, 0, data_buffer, -1, clsid, ARRAYSIZE(clsid))
                    && CLSIDFromString(clsid, &driver.clsid) == S_OK
                    && find_driver_path(data_buffer, driver)) {
                driver.id = id;

                data_type = REG_SZ;
                data_size = sizeof(driver.name);
                cr = RegQueryValueExA(hksub, ASIODRV_DESC, nullptr, &data_type,
                        reinterpret_cast<LPBYTE>(driver.name), &data_size);
                if (cr != ERROR_SUCCESS || data_type != REG_SZ || !data_size
                        || driver.name[data_size - 1] != '\0') {
                    strcpy(driver.name, key_name);
                }

                RegCloseKey(hksub);
                return true;
            }
        }
        RegCloseKey(hksub);
    }

    return false;
}

static void delete_driver_struct(AsioDriver &driver) {
    IAsio *iasio;

    if (driver.instance) {
        iasio = reinterpret_cast<IAsio *>(driver.instance);
        iasio->Release();
        driver.instance = nullptr;
    }
}

AsioDriverList::AsioDriverList() {
    HKEY hkEnum = nullptr;
    char key_name[MAXDRVNAMELEN];
    LONG cr;
    DWORD index = 0;

    cr = RegOpenKeyA(HKEY_LOCAL_MACHINE,ASIO_PATH, &hkEnum);
    while (cr == ERROR_SUCCESS) {
        if ((cr = RegEnumKeyA(hkEnum, index++, (LPTSTR) key_name, MAXDRVNAMELEN)) == ERROR_SUCCESS) {
            auto id = this->driver_list.size();
            if (!new_driver_struct(hkEnum, key_name, id, this->driver_list.emplace_back())) {
                this->driver_list.pop_back();
            }
        }
    }
    if (hkEnum) {
        RegCloseKey(hkEnum);
    }

    this->driver_list.shrink_to_fit();

    if (!this->driver_list.empty()) {

        // initialize COM
        HRESULT hr = CoInitialize(nullptr);
        if (FAILED(hr)) {
            log_warning("asio::driver_list", "CoInitialize failed, hr={}", FMT_HRESULT(hr));
        }
    }
}

AsioDriverList::~AsioDriverList() {
    if (!this->driver_list.empty()) {
        for (auto &driver : this->driver_list) {
            delete_driver_struct(driver);
        }
    }

    if (this->co_initialized) {
        CoUninitialize();
    }
}

LONG AsioDriverList::open_driver(size_t driver_id, void **asio_driver) {
    long rc;

    if (!asio_driver) {
        return DRVERR_INVALID_PARAM;
    }

    if (driver_id < this->driver_list.size()) {
        auto &driver = this->driver_list[driver_id];

        if (!driver.instance) {
            rc = CoCreateInstance(driver.clsid, nullptr, CLSCTX_INPROC_SERVER, driver.clsid, asio_driver);
            if (rc == S_OK) {
                driver.instance = *asio_driver;
                return 0;
            }
            // else if (rc == REGDB_E_CLASSNOTREG)
            //  strcpy (info->messageText, "Driver not registered in the Registration Database!");
        } else {
            rc = DRVERR_DEVICE_ALREADY_OPEN;
        }
    } else {
        rc = DRVERR_DEVICE_NOT_FOUND;
    }

    return rc;
}

LONG AsioDriverList::close_driver(size_t driver_id) {
    IAsio *iasio;

    if (driver_id < this->driver_list.size()) {
        auto &driver = this->driver_list[driver_id];

        if (driver.instance) {
            iasio = reinterpret_cast<IAsio *>(driver.instance);
            iasio->Release();
            driver.instance = nullptr;
        }
    }

    return 0;
}
