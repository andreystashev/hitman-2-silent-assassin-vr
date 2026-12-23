#include "game/player/h2_dialog_camera.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <vector>
namespace {
unsigned checks = 0, nativeCalls = 0;
void* volatile nativeEntry = nullptr;
void* volatile messageEntry = nullptr;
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
void __fastcall NativeUpdate(void*, void*) {
    ++nativeCalls;
}
unsigned __fastcall NativeMessage(void* self, void*, unsigned message, void* argument) {
    ++nativeCalls;
    Check(argument == reinterpret_cast<void*>(0x79), "native message receives exact payload");
    Put(reinterpret_cast<std::uintptr_t>(self) + 0x91, std::uint8_t(message == 1));
    return 0x96;
}
} // namespace
int main(int argc, char** argv) {
    using namespace H2DialogCamera;
    std::vector<unsigned char> memory(0x2b0000);
    image = reinterpret_cast<std::uintptr_t>(memory.data());
    if (argc == 2) {
        // The private read-only game-code capture starts at VA401000. Only
        // its vtable addresses are relocated into this isolated test memory.
        std::ifstream input(argv[1], std::ios::binary);
        std::vector<unsigned char> code{std::istreambuf_iterator<char>(input), {}};
        Check(code.size() >= 0x252000 && code.size() <= memory.size() - 0x1000,
              "complete private game-code capture read");
        std::memcpy(memory.data() + 0x1000, code.data(), code.size());
        Put(image + 0x2529c8 + 0x2c, image + 0xc9be0);
        Put(image + 0x2529c8 + 0x34, image + 0xc98d0);
        Check(Signatures(image), "actual dialog update/start/stop/parent-pose ABI signatures match");
        memory[0xc9997] ^= 1;
        Check(!Signatures(image), "changed native active-flag ABI refuses observer");
        memory[0xc9997] ^= 1;
    }
    const auto object = image + 0x280000, owner = image + 0x280400, other = image + 0x280800;
    const auto system = image + 0x281000, scene = image + 0x284000;
    Put(image + 0x2a8c64, system);
    Put(system + 0x170c, scene);
    Put(object, image + 0x2529c8);
    Put(object + 0x6e, owner);
    Put(owner, image + 0x2405b0);
    Put(object + 0x91, std::uint8_t(1));
    Put(object + 0x72, std::uint8_t(0));
    nativeEntry = reinterpret_cast<void*>(&NativeUpdate);
    installed = true;
    original = reinterpret_cast<Update>(nativeEntry);
    State state;
    UpdateHook(reinterpret_cast<void*>(object), nullptr);
    Check(nativeCalls == 1 && Active(GetTickCount(), &state) && state.routine == object &&
              state.owner == owner,
          "real observer calls native once and classifies fixed dialog camera without cut counter or motion "
          "flag");
    Put(object + 0x91, std::uint8_t(0));
    Put(object + 0x72, std::uint8_t(1));
    Check(Active(), "authored camera-motion ownership remains active between dialogue messages");
    const auto tick = observed.load();
    Check(!Active(tick + 251), "stale native update never captures unrelated future cameras");
    Put(other, image + 0x2529c8);
    Put(other + 0x6e, owner);
    UpdateHook(reinterpret_cast<void*>(other), nullptr);
    Check(Active(), "inactive second routine cannot revoke another active native dialog");
    Put(object + 0x72, std::uint8_t(0));
    Check(!Active(), "native stop flag releases ownership immediately before the next update");
    UpdateHook(reinterpret_cast<void*>(object), nullptr);
    Check(!routine.load() && !observed.load(), "finished routine revokes its observed lease");
    Put(object + 0x91, std::uint8_t(2));
    UpdateHook(reinterpret_cast<void*>(object), nullptr);
    Check(!Active(), "invalid flags cannot claim cinematic ownership");
    Put(object + 0x91, std::uint8_t(1));
    Put(owner, image + 0x258b60);
    UpdateHook(reinterpret_cast<void*>(object), nullptr);
    Check(!Active(), "a player/NPC geometry is not a native camera owner");
    Put(owner, image + 0x253fa8);
    UpdateHook(reinterpret_cast<void*>(object), nullptr);
    Check(Active(), "verified alternate HM2 camera owner supported");
    messageEntry = reinterpret_cast<void*>(&NativeMessage);
    originalMessage = reinterpret_cast<Message>(messageEntry);
    const auto callsBefore = nativeCalls;
    Check(MessageHook(reinterpret_cast<void*>(object), nullptr, 1, reinterpret_cast<void*>(0x79)) == 0x96 &&
              nativeCalls == callsBefore + 1,
          "native dialogue start runs once with its exact return value");
    Check(Active(observed.load() + 60000) && lifecycleOwned,
          "fixed dialog retains native active lifecycle without requiring motion ticks");
    Put(system + 0x170c, scene + 4);
    Check(!Active(), "scene transition invalidates an otherwise active old dialog object");
    Put(system + 0x170c, scene);
    Put(object + 0x6e, other);
    Put(other, image + 0x2405b0);
    Check(!Active(), "reused routine with a different camera owner cannot retain lifecycle");
    Put(object + 0x6e, owner);
    Check(MessageHook(reinterpret_cast<void*>(object), nullptr, 0, reinterpret_cast<void*>(0x79)) == 0x96 &&
              !Active(),
          "native dialogue stop releases a fixed view immediately");
    MessageHook(reinterpret_cast<void*>(object), nullptr, 1, reinterpret_cast<void*>(0x79));
    Put(object, image + 0x2529c9);
    Check(!Active(), "changed or reused routine vtable fails closed");
    std::printf("H2 native dialog-camera ownership: %u checks PASS\n", checks);
}
