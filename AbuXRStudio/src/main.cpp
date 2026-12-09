#include "abuxr/studio_app.h"
#include "abuxr/version.h"

#include <cstring>
#include <iostream>

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--headless-selftest") == 0) {
            return abuxr::StudioApp::runHeadlessSelftest();
        }
        if (std::strcmp(argv[i], "--version") == 0) {
            std::cout << "Abu XR Studio v" << ABUXR_STUDIO_VERSION_STR
                      << " (Build #" << ABUXR_STUDIO_BUILD_NUMBER << ")\n";
            return 0;
        }
    }

    abuxr::StudioApp app;
    return app.runInteractive();
}
