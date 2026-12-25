// Run beside the official OBS binaries, without starting a frontend or
// opening a profile. Exercise the same loader and ABI checks as OBS.
#include <obs.h>
#include <cstdio>
#include <cstring>

int main(int argc, char **argv) {
    if (argc != 3 || !obs_startup("en-US", nullptr, nullptr))
        return 1;
    obs_module_t *module = nullptr;
    std::printf("libobs %s\n", obs_get_version_string());
    const bool opened = obs_open_module(&module, argv[1], ".") == MODULE_SUCCESS;
    const bool loaded = opened && obs_init_module(module);
    const bool ok = opened && loaded == (std::strcmp(argv[2], "load") == 0);
    obs_shutdown();
    return ok ? 0 : 1;
}
