#pragma once
#include "shared/h2_exe_profile.hpp"
#include "shared/h2_renderer_profile.hpp"
#include <array>

namespace H2D3D8GameDevice {
enum class Reason : unsigned {
    Ready,
    UnknownProfile,
    MissingSystem,
    MissingRenderer,
    ForeignRenderer,
    MissingDevice,
    BadDeviceTable,
    NotExecutable,
    DeviceChanged
};
struct Witness {
    Reason reason = Reason::UnknownProfile;
    std::uintptr_t system = 0, scene = 0, renderer = 0, rendererTable = 0, draw = 0, present = 0, device = 0,
                   deviceTable = 0;
    unsigned depth = 0;
};
// RenderD3D's scene constructor (+11BB0) stores the current scene at
// system+170C and its prior/parent scene at +8. The primary D3D renderer in
// that chain owns device+1366; system+18A0 is a separate resource database.
// Prove BOTH native Present and sprite-draw entries before reading that D3D
// device field. Never invoke an unverified object's COM methods.
template <class Read, class Executable>
bool Resolve(std::uintptr_t image, std::uintptr_t rendererModule, H2RendererProfile::Build build, Read read,
             Executable executable, std::uintptr_t& output, Witness* report = nullptr) {
    Witness witness;
    const auto fail = [&](Reason why) {
        witness.reason = why;
        if (report)
            *report = witness;
        return false;
    };
    const auto systemRva = H2ExeProfile::Rva(0x2a8c64), drawRva = H2RendererProfile::Rva(build, 0x13720),
               presentRva = H2RendererProfile::Rva(build, 0x3970);
    if (!image || !rendererModule || !systemRva || !drawRva || !presentRva ||
        (build != H2RendererProfile::Build::GogD3D && build != H2RendererProfile::Build::SteamD3D))
        return fail(Reason::UnknownProfile);
    if (!read(image + systemRva, witness.system) || !witness.system)
        return fail(Reason::MissingSystem);
    if (!read(witness.system + 0x170c, witness.scene) || !witness.scene)
        return fail(Reason::MissingRenderer);
    auto candidate = witness.scene;
    std::array<std::uintptr_t, 16> visited{};
    bool found = false;
    for (unsigned depth = 0; candidate && depth < visited.size(); ++depth) {
        for (unsigned i = 0; i < depth; ++i)
            if (visited[i] == candidate)
                return fail(Reason::ForeignRenderer);
        visited[depth] = candidate;
        witness.depth = depth;
        witness.renderer = candidate;
        witness.draw = witness.present = 0;
        if (!read(candidate, witness.rendererTable) || !witness.rendererTable)
            return fail(Reason::ForeignRenderer);
        if (read(witness.rendererTable + 0x17c, witness.draw) && witness.draw == rendererModule + drawRva &&
            read(witness.rendererTable + 0x24, witness.present) &&
            witness.present == rendererModule + presentRva) {
            found = true;
            break;
        }
        if (!read(candidate + 8, candidate))
            return fail(Reason::ForeignRenderer);
    }
    if (!found)
        return fail(Reason::ForeignRenderer);
    if (!read(witness.renderer + 0x1366, witness.device) || !witness.device)
        return fail(Reason::MissingDevice);
    if (!read(witness.device, witness.deviceTable) || !witness.deviceTable)
        return fail(Reason::BadDeviceTable);
    const unsigned slots[] = {1, 2, 14, 15, 37, 39, 79};
    for (const auto slot : slots) {
        std::uintptr_t method = 0;
        if (!read(witness.deviceTable + slot * sizeof(std::uint32_t), method) || !method ||
            !executable(method))
            return fail(Reason::NotExecutable);
    }
    std::uintptr_t current = 0;
    if (!read(witness.renderer + 0x1366, current) || current != witness.device)
        return fail(Reason::DeviceChanged);
    witness.reason = Reason::Ready;
    output = witness.device;
    if (report)
        *report = witness;
    return true;
}
} // namespace H2D3D8GameDevice
