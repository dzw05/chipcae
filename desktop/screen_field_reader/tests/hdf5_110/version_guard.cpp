// HDF5 1.10 variant only: prove at compile time and at run time that exactly one
// HDF5, version 1.10.x, is compiled against and mapped into this process, and no VTK.
#include <H5public.h>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <set>
#include <string>

static_assert(H5_VERS_MAJOR == 1 && H5_VERS_MINOR == 10, "HDF5 1.10 headers required");

namespace {
void fail(const std::string& why) {
    std::fprintf(stderr, "HDF5_110_GUARD FAILED: %s\n", why.c_str());
    std::fflush(stderr);
    std::_Exit(3);
}
void scanMaps(const char* phase) {
    std::ifstream maps("/proc/self/maps");
    if (!maps)
        fail("/proc/self/maps unreadable");
    std::set<std::string> hdf5;
    std::string line;
    while (std::getline(maps, line)) {
        const auto slash = line.find('/');
        if (slash == std::string::npos)
            continue;
        const auto path = line.substr(slash);
        const auto base = path.substr(path.rfind('/') + 1);
        if (base.rfind("libvtk", 0) == 0)
            fail(std::string(phase) + ": VTK library mapped: " + path);
        if (base.rfind("libhdf5", 0) == 0)
            hdf5.insert(path);
    }
    if (hdf5.size() != 1)
        fail(std::string(phase) + ": expected exactly one HDF5 library mapped, found " +
             std::to_string(hdf5.size()));
    const auto& only = *hdf5.begin();
    if (only.find("libhdf5_serial.so.103") == std::string::npos)
        fail(std::string(phase) + ": mapped HDF5 is not the 1.10 serial library: " + only);
    std::printf("HDF5_110_GUARD %s mapped=%s\n", phase, only.c_str());
}
struct Guard {
    Guard() {
        // The variant links with --allow-shlib-undefined; only eager binding proves every
        // symbol (including later dlopen'd plugins) resolves, so require it.
        const char* bindNow = std::getenv("LD_BIND_NOW");
        if (bindNow == nullptr || std::string(bindNow) != "1")
            fail("LD_BIND_NOW=1 is required in the test environment");
        unsigned maj = 0, min = 0, rel = 0;
        if (H5get_libversion(&maj, &min, &rel) < 0 || maj != 1 || min != 10)
            fail("runtime HDF5 is " + std::to_string(maj) + "." + std::to_string(min) + "." +
                 std::to_string(rel));
        std::printf("HDF5_110_GUARD runtime=%u.%u.%u headers=%d.%d.%d\n",
                    maj,
                    min,
                    rel,
                    H5_VERS_MAJOR,
                    H5_VERS_MINOR,
                    H5_VERS_RELEASE);
        scanMaps("startup");
        std::atexit([] { scanMaps("exit"); });
    }
} guard;
} // namespace
