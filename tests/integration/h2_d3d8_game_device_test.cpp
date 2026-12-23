#include "render/h2_d3d8_game_device.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
namespace {
unsigned checks = 0;
void Check(bool v, const char* why) {
    ++checks;
    if (!v) {
        std::fprintf(stderr, "FAIL: %s\n", why);
        std::exit(1);
    }
}
template <class T> void Put(std::uintptr_t at, T value) {
    std::memcpy(reinterpret_cast<void*>(at), &value, sizeof value);
}
} // namespace
int main() {
    using namespace H2D3D8GameDevice;
    std::vector<unsigned char> memory(0x2b0000);
    const auto image = reinterpret_cast<std::uintptr_t>(memory.data());
    const auto system = image + 0x280000, renderer = image + 0x282000, rendererTable = image + 0x284000,
               device = image + 0x285000, table = image + 0x286000;
    const auto child = image + 0x287000, childTable = image + 0x288000;
    const auto rendererModule = image + 0x500000;
    for (const bool steam : {false, true}) {
        H2ExeProfile::selectedBuild = steam ? H2ExeProfile::Build::Steam : H2ExeProfile::Build::Legacy;
        const auto build = steam ? H2RendererProfile::Build::SteamD3D : H2RendererProfile::Build::GogD3D;
        Put(image + H2ExeProfile::Rva(0x2a8c64), system);
        Put(system + 0x170c, renderer);
        Put(renderer, rendererTable);
        Put(renderer + 8, std::uintptr_t(0));
        Put(system + 0x18a0, std::uintptr_t(0x71)); // resource DB must never be mistaken for this renderer
        Put(rendererTable + 0x17c, rendererModule + H2RendererProfile::Rva(build, 0x13720));
        Put(rendererTable + 0x24, rendererModule + H2RendererProfile::Rva(build, 0x3970));
        Put(renderer + 0x1366, device);
        Put(device, table);
        for (unsigned slot : {1u, 2u, 14u, 15u, 37u, 39u, 79u})
            Put(table + slot * 4, image + 0x1000 + slot * 16);
        unsigned deviceReads = 0;
        bool swap = false, code = true;
        const auto read = [&](std::uintptr_t at, auto& value) {
            if (at < image || at + sizeof value < at || at + sizeof value > image + memory.size())
                return false;
            if (at == renderer + 0x1366 && ++deviceReads == 2 && swap) {
                value = 0;
                return true;
            }
            std::memcpy(&value, reinterpret_cast<void*>(at), sizeof value);
            return true;
        };
        const auto exec = [&](std::uintptr_t at) {
            return code && at >= image + 0x1000 && at < image + 0x2000;
        };
        std::uintptr_t output = 91;
        Witness witness;
        Check(Resolve(image, rendererModule, build, read, exec, output, &witness) && output == device &&
                  witness.reason == Reason::Ready,
              "profile-mapped engine and native renderer expose the existing device without COM calls");
        Put(child, childTable);
        Put(child + 8, renderer);
        Put(system + 0x170c, child);
        deviceReads = 0;
        Check(Resolve(image, rendererModule, build, read, exec, output, &witness) && output == device &&
                  witness.depth == 1 && witness.scene == child,
              "native child scene resolves its concrete parent while resource DB is unrelated");
        Put(system + 0x170c, renderer);
        const auto reject = [&](Reason reason) {
            output = 91;
            deviceReads = 0;
            Check(!Resolve(image, rendererModule, build, read, exec, output, &witness) && output == 91 &&
                      witness.reason == reason,
                  "unproven or racing device is rejected atomically");
        };
        Put(rendererTable + 0x17c, rendererModule + 1);
        reject(Reason::ForeignRenderer);
        Put(rendererTable + 0x17c, rendererModule + H2RendererProfile::Rva(build, 0x13720));
        Put(rendererTable + 0x24, rendererModule + 1);
        reject(Reason::ForeignRenderer);
        Check(deviceReads == 0, "inherited draw alone cannot authorize reading a D3D device field");
        Put(rendererTable + 0x24, rendererModule + H2RendererProfile::Rva(build, 0x3970));
        Put(renderer + 0x1366, std::uintptr_t(0));
        reject(Reason::MissingDevice);
        Put(renderer + 0x1366, device);
        Put(device, std::uintptr_t(0));
        reject(Reason::BadDeviceTable);
        Put(device, table);
        code = false;
        reject(Reason::NotExecutable);
        code = true;
        swap = true;
        reject(Reason::DeviceChanged);
        swap = false;
        Put(system + 0x170c, std::uintptr_t(0));
        reject(Reason::MissingRenderer);
        Put(system + 0x170c, renderer);
        Put(system + 0x170c, child);
        Put(child + 8, child);
        reject(Reason::ForeignRenderer);
        Put(child + 8, renderer);
        Put(system + 0x170c, renderer);
        Put(image + H2ExeProfile::Rva(0x2a8c64), std::uintptr_t(0));
        reject(Reason::MissingSystem);
        Put(image + H2ExeProfile::Rva(0x2a8c64), system);
        Check(!Resolve(image, rendererModule, H2RendererProfile::Build::Unknown, read, exec, output,
                       &witness) &&
                  witness.reason == Reason::UnknownProfile,
              "unknown renderer cannot supply a guessed game device");
        Check(!Resolve(image, rendererModule, H2RendererProfile::Build::GogOpenGL, read, exec, output,
                       &witness),
              "OpenGL object cannot be interpreted as a D3D8 renderer");
    }
    H2ExeProfile::selectedBuild = H2ExeProfile::Build::Legacy;
    std::printf("H2 existing D3D8 game-device provenance: %u checks PASS\n", checks);
}
