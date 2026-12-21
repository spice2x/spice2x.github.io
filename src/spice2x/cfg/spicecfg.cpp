#include "spicecfg.h"

#include <memory>

#include "launcher/launcher.h"
#include "rawinput/rawinput.h"

#include "configurator.h"

int spicecfg_run(const std::vector<std::string> &sextet_devices) {

    // initialize input
    RI_MGR = std::make_unique<rawinput::RawInputManager>();
    RI_MGR->devices_print();
    for (const auto &device : sextet_devices) {
        RI_MGR->sextet_register(device);
    }

    // run configurator
    cfg::Configurator configurator;
    configurator.run();

    // success
    return 0;
}
