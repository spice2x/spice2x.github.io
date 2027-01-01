#pragma once

#include <windows.h>

namespace games::iidx::tdjtenkey {
    void attach(HMODULE module);
    void stop_polling();
}
