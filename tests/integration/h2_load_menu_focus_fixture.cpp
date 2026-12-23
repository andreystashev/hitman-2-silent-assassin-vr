// Executes the real GOG/Steam SaveMenu::HandleKey Tab branches in private
// memory. No game process, input injection, renderer, or headset is involved.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "shared/controller_input.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>
namespace {
unsigned checks = 0, focusCalls = 0;
std::uintptr_t managerAddress = 0, listAddress = 0, cancelAddress = 0, currentFocus = 0, databaseAddress = 0;
void Check(bool okay, const char* why) {
    ++checks;
    if (!okay) {
        std::fprintf(stderr, "FAIL: %s\n", why);
        std::exit(1);
    }
}
template <class T> void Put(std::uintptr_t at, const T& value) {
    std::memcpy(reinterpret_cast<void*>(at), &value, sizeof value);
}
std::uintptr_t __attribute__((thiscall)) Resolve(void* database, unsigned reference) {
    Check(reinterpret_cast<std::uintptr_t>(database) == databaseAddress,
          "native resolver receives the engine database");
    Check(reference == 11 || reference == 12,
          "native Tab resolves only the saved row or auxiliary Cancel control");
    return reference == 11 ? listAddress : cancelAddress;
}
std::uintptr_t __attribute__((thiscall)) Manager(void*) {
    return managerAddress;
}
void __attribute__((thiscall)) Focus(void* self, std::uintptr_t target) {
    Check(reinterpret_cast<std::uintptr_t>(self) == managerAddress,
          "native focus setter receives the owning windows manager");
    currentFocus = target;
    ++focusCalls;
}
// GOG RVA156610 and Steam RVA154E30, through their first ret4. The sole
// differences are the engine global VA and relative ResolveRef displacement.
constexpr unsigned char nativeTab[] = {
    0x8b, 0x44, 0x24, 0x04, 0x83, 0xf8, 0x09, 0x56, 0x8b, 0xf1, 0x75, 0x60, 0x8a, 0x96, 0x3a, 0x02,
    0x00, 0x00, 0x84, 0xd2, 0x0f, 0x94, 0xc0, 0x84, 0xc0, 0x57, 0x88, 0x86, 0x3a, 0x02, 0x00, 0x00,
    0x74, 0x15, 0x8b, 0x86, 0x0c, 0x02, 0x00, 0x00, 0x8b, 0x0d, 0x64, 0x8c, 0x6a, 0x00, 0x8b, 0x89,
    0x98, 0x00, 0x00, 0x00, 0x50, 0xeb, 0x12, 0x8b, 0x96, 0x10, 0x02, 0x00, 0x00, 0xa1, 0x64, 0x8c,
    0x6a, 0x00, 0x8b, 0x88, 0x98, 0x00, 0x00, 0x00, 0x52, 0xe8, 0xd2, 0xdc, 0xec, 0xff, 0x8b, 0x16,
    0x8b, 0xce, 0x8b, 0xf8, 0xff, 0x92, 0x84, 0x00, 0x00, 0x00, 0x8b, 0x10, 0x57, 0x8b, 0xc8, 0xff,
    0x92, 0xd0, 0x02, 0x00, 0x00, 0x5f, 0x32, 0xc0, 0x5e, 0xc2, 0x04, 0x00};
void Run(bool steam, const char* actualImage) {
    std::array<unsigned char, sizeof nativeTab> authored{};
    std::memcpy(authored.data(), nativeTab, sizeof nativeTab);
    const std::uint32_t systemVA = steam ? 0x6a6c5cu : 0x6a8c64u;
    std::memcpy(authored.data() + 0x2a, &systemVA, 4);
    std::memcpy(authored.data() + 0x3e, &systemVA, 4);
    if (steam)
        authored[0x4a] = 0x82;
    if (actualImage) {
        std::ifstream file(actualImage, std::ios::binary);
        std::vector<unsigned char> image{std::istreambuf_iterator<char>(file), {}};
        const std::size_t rva = steam ? 0x154e30u : 0x156610u;
        Check(image.size() >= rva + authored.size(),
              "actual mapped image contains the full native Tab branch");
        Check(!std::memcmp(image.data() + rva, authored.data(), authored.size()),
              "executed native bytes match the actual supported executable");
    }
    auto* code = static_cast<unsigned char*>(
        VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    Check(code != nullptr, "private native-code allocation");
    std::memcpy(code, authored.data(), authored.size());
    std::array<unsigned char, 0x250> menu{}, system{}, database{}, manager{};
    std::array<std::uintptr_t, 0x90 / 4> menuTable{};
    std::array<std::uintptr_t, 0x2d4 / 4> managerTable{};
    databaseAddress = reinterpret_cast<std::uintptr_t>(database.data());
    managerAddress = reinterpret_cast<std::uintptr_t>(manager.data());
    listAddress = reinterpret_cast<std::uintptr_t>(menu.data()) + 0x23c;
    cancelAddress = listAddress + 4;
    menuTable[0x84 / 4] = reinterpret_cast<std::uintptr_t>(&Manager);
    managerTable[0x2d0 / 4] = reinterpret_cast<std::uintptr_t>(&Focus);
    Put(reinterpret_cast<std::uintptr_t>(menu.data()), menuTable.data());
    Put(managerAddress, managerTable.data());
    Put(reinterpret_cast<std::uintptr_t>(system.data()) + 0x98, databaseAddress);
    std::uintptr_t systemPointer = reinterpret_cast<std::uintptr_t>(system.data());
    Put(reinterpret_cast<std::uintptr_t>(code) + 0x2a, reinterpret_cast<std::uintptr_t>(&systemPointer));
    Put(reinterpret_cast<std::uintptr_t>(code) + 0x3e, reinterpret_cast<std::uintptr_t>(&systemPointer));
    Put(reinterpret_cast<std::uintptr_t>(code) + 0x4a,
        static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&Resolve) -
                                   reinterpret_cast<std::uintptr_t>(code) - 0x4e));
    FlushInstructionCache(GetCurrentProcess(), code, authored.size());
    using KeyHandler = bool(__attribute__((thiscall))*)(void*, unsigned);
    const auto key = reinterpret_cast<KeyHandler>(code);
    const auto object = reinterpret_cast<std::uintptr_t>(menu.data());
    Put(object + 0x20c, 11u);
    Put(object + 0x210, 12u);
    for (unsigned scroll : {0u, 10u, 300u}) {
        Put(object + 0xa0, scroll);
        Put(object + 0x23a, std::uint8_t(1));
        currentFocus = listAddress;
        focusCalls = 0;
        ControllerInput::Mapper mapper;
        ControllerInput::Settings settings;
        settings.menuWasd = false;
        settings.menuMouse = true;
        ControllerInput::Input input;
        mapper.Step(input, settings, ControllerInput::Context::Menu, 100);
        input.buttons = ControllerInput::Y;
        auto output = mapper.Step(input, settings, ControllerInput::Context::Menu, 117);
        Check(output.keys[ControllerInput::Tab] && !output.keys[ControllerInput::Right],
              "Y emits native Tab without changing equipment X/Right");
        Check(!key(menu.data(), ControllerInput::Tab) && currentFocus == cancelAddress && focusCalls == 1,
              "real native Tab moves list focus to the auxiliary Cancel control");
        Check(!mapper.Step(input, settings, ControllerInput::Context::Menu, 178).keys[ControllerInput::Tab],
              "Y releases the injected Tab key after one pulse");
        Check(!mapper.Step(input, settings, ControllerInput::Context::Menu, 500).keys[ControllerInput::Tab] &&
                  focusCalls == 1,
              "held Y cannot toggle native focus repeatedly");
        input.buttons = 0;
        mapper.Step(input, settings, ControllerInput::Context::Menu, 517);
        input.buttons = ControllerInput::Y;
        output = mapper.Step(input, settings, ControllerInput::Context::Menu, 534);
        Check(output.keys[ControllerInput::Tab], "a second Y press emits a fresh Tab down");
        key(menu.data(), ControllerInput::Tab);
        Check(currentFocus == listAddress && focusCalls == 2,
              "real native Tab returns to the saved list selection");
        unsigned after = 0;
        std::memcpy(&after, menu.data() + 0xa0, 4);
        Check(after == scroll, "native focus switch preserves every save-list scroll offset");
    }
    VirtualFree(code, 0, MEM_RELEASE);
}
} // namespace
int main(int argc, char** argv) {
    static_assert(sizeof(void*) == 4, "real native menu ABI is x86");
    Run(false, argc > 1 ? argv[1] : nullptr);
    Run(true, argc > 2 ? argv[2] : nullptr);
    std::printf("GOG/Steam native Load menu focus: %u checks passed.\n", checks);
}
