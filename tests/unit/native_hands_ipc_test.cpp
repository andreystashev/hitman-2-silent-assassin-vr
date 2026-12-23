// Compile the actual consumer implementation into this isolated fixture. No
// game is opened and no engine hook can be installed: NativeRig is stubbed out.
#include "game/player/native_hands.cpp"
#include <array>
#include <cstdlib>
#include <cstring>
#include <cstdio>

namespace NativeRig {
bool Install(bool, Log, bool) {
    return false;
}
void Suspend() {
}
bool VisualSnapshot(VisualFrame&) {
    return false;
}
Stats Snapshot() {
    return {};
}
} // namespace NativeRig
namespace NativeGrip {
void Suspend() {
}
void Configure(bool, float) {
}
} // namespace NativeGrip

namespace {
void EventName(wchar_t* name, DWORD gamePid, const wchar_t* suffix) {
    swprintf(name, 100, L"Local\\Hitman2HandsTest-%lu-%ls", gamePid, suffix);
}
// Reopening from the original live PID does not exercise dead-writer recovery.
int RunWriter(DWORD gamePid, bool release) {
    wchar_t name[100];
    EventName(name, gamePid, L"ready");
    HANDLE ready = OpenEventW(EVENT_MODIFY_STATE, FALSE, name);
    EventName(name, gamePid, L"stop");
    HANDLE stop = OpenEventW(SYNCHRONIZE, FALSE, name);
    auto* channel = HandsIPC::CreateProducer(gamePid);
    if (!ready || !stop || !channel)
        return 2;
    Hands::TrackingFrame frame{};
    frame.present = frame.mounted = true;
    frame.tick = frame.head.tick = GetTickCount();
    frame.head.orientationValid = frame.head.positionValid = true;
    frame.hands[1].inputValid = true;
    frame.hands[1].trigger = .9f;
    HandsIPC::PublishFrame(channel, frame);
    SetEvent(ready);
    if (WaitForSingleObject(stop, 5000) != WAIT_OBJECT_0)
        return 3;
    // Leave both explicit-stop and interrupted-publish state for the claimant.
    InterlockedExchange(&channel->sequence, 3);
    InterlockedExchange(&channel->shutdown, 1);
    if (release)
        InterlockedExchange(&channel->hostPid, 0);
    UnmapViewOfFile(channel);
    CloseHandle(ready);
    CloseHandle(stop);
    return 0;
}
template <class Check> void RetainedChannel(bool release, const Check& check) {
    const DWORD gamePid = 0x40000000u + GetCurrentProcessId() * 2u + (release ? 1u : 0u);
    wchar_t name[100];
    EventName(name, gamePid, L"ready");
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, name);
    EventName(name, gamePid, L"stop");
    HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, name);
    wchar_t executable[MAX_PATH], command[MAX_PATH + 100];
    GetModuleFileNameW(nullptr, executable, MAX_PATH);
    swprintf(command, MAX_PATH + 100, L"\"%ls\" --writer-%ls %lu", executable,
             release ? L"release" : L"crash", gamePid);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    const bool started = ready && stop &&
                         CreateProcessW(executable, command, nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                                        nullptr, nullptr, &startup, &process);
    check(started, "retained channel: isolated writer starts");
    if (!started) {
        if (ready)
            CloseHandle(ready);
        if (stop)
            CloseHandle(stop);
        return;
    }
    CloseHandle(process.hThread);
    const bool published = WaitForSingleObject(ready, 5000) == WAIT_OBJECT_0;
    check(published, "retained channel: isolated writer publishes first frame");
    wchar_t mappingName[64];
    HandsIPC::MappingName(gamePid, mappingName, 64);
    HANDLE retained = published ? OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, mappingName) : nullptr;
    auto* consumer = retained ? static_cast<HandsIPC::SharedTracking*>(MapViewOfFile(
                                    retained, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(HandsIPC::SharedTracking)))
                              : nullptr;
    check(consumer != nullptr, "retained channel: diagnostic retains the named mapping");
    if (consumer) {
        Hands::TrackingFrame old;
        check(HandsIPC::ReadFrame(consumer, old) && old.hands[1].trigger == .9f,
              "retained channel: original writer's real frame is readable");
        const LONG sequence = consumer->sequence;
        DWORD handlesBefore = 0, handlesAfter = 0;
        GetProcessHandleCount(GetCurrentProcess(), &handlesBefore);
        for (unsigned attempt = 0; attempt < 3; ++attempt) {
            auto* duplicate = HandsIPC::CreateProducer(gamePid);
            check(!duplicate, "retained channel: another live writer cannot be displaced");
            if (duplicate)
                UnmapViewOfFile(duplicate);
        }
        GetProcessHandleCount(GetCurrentProcess(), &handlesAfter);
        check(handlesBefore == handlesAfter, "retained channel: rejected claims close their mapping handles");
        check(consumer->sequence == sequence && consumer->hostPid == static_cast<LONG>(process.dwProcessId),
              "retained channel: rejected claims preserve the running writer's state");
    }
    SetEvent(stop);
    const bool exited = WaitForSingleObject(process.hProcess, 5000) == WAIT_OBJECT_0;
    check(exited, "retained channel: original writer exits");
    if (consumer && exited) {
        DWORD exitCode = 1;
        GetExitCodeProcess(process.hProcess, &exitCode);
        check(exitCode == 0, "retained channel: original writer completed its scenario");
        HANDLE exitedProcess = OpenProcess(SYNCHRONIZE, FALSE, process.dwProcessId);
        check(exitedProcess && WaitForSingleObject(exitedProcess, 0) == WAIT_OBJECT_0,
              "retained channel: exited PID remains openable through retained process handle");
        if (exitedProcess)
            CloseHandle(exitedProcess);
        consumer->frame.head.tick = GetTickCount(); // old tracking would otherwise still be fresh
        InterlockedExchange(&consumer->heartbeatTick, static_cast<LONG>(GetTickCount()));
        InterlockedExchange(&consumer->consumerHeartbeatTick, 123);
        InterlockedExchange(&consumer->connected, 1);
        InterlockedExchange(&consumer->error, 77);
        consumer->errorText[0] = 'x';
        auto* replacement = HandsIPC::CreateProducer(gamePid);
        check(replacement != nullptr, "retained channel: stopped writer can be replaced");
        if (replacement) {
            check(HandsIPC::Compatible(*replacement, gamePid) &&
                      replacement->hostPid == static_cast<LONG>(GetCurrentProcessId()),
                  "retained channel: replacement publishes the correct header and owner");
            check(!replacement->shutdown && !replacement->sequence && !replacement->connected &&
                      !replacement->consumerHeartbeatTick && !replacement->error &&
                      !replacement->errorText[0],
                  "retained channel: replacement clears previous session state");
            Hands::TrackingFrame unread;
            unread.tick = 42;
            check(!HandsIPC::ReadFrame(consumer, unread) && unread.tick == 42,
                  "retained channel: old payload is unreadable before replacement's first frame");
            check(!replacement->frame.head.orientationValid && !replacement->frame.hands[1].trigger,
                  "retained channel: old tracking and trigger payload are cleared");
            Hands::TrackingFrame fresh{};
            fresh.present = fresh.mounted = true;
            fresh.tick = fresh.head.tick = GetTickCount();
            fresh.head.orientationValid = fresh.head.positionValid = true;
            fresh.hands[1].trigger = .2f;
            HandsIPC::PublishFrame(replacement, fresh);
            Hands::TrackingFrame accepted;
            check(HandsIPC::ReadFrame(consumer, accepted) && accepted.present &&
                      accepted.hands[1].trigger == .2f,
                  "retained channel: first replacement frame is readable without timeout");
            InterlockedExchange(&replacement->hostPid, -static_cast<LONG>(GetCurrentProcessId()));
            accepted.tick = 42;
            check(!HandsIPC::ReadFrame(consumer, accepted) && accepted.tick == 42,
                  "retained channel: an initializing writer cannot expose any old completed payload");
            InterlockedExchange(&replacement->hostPid, static_cast<LONG>(GetCurrentProcessId()));
            const LONG sequence = replacement->sequence;
            auto* duplicate = HandsIPC::CreateProducer(gamePid);
            check(!duplicate && replacement->sequence == sequence,
                  "retained channel: duplicate current-process producer cannot reset active transport");
            if (duplicate)
                UnmapViewOfFile(duplicate);
            UnmapViewOfFile(replacement);
        }
    }
    if (consumer)
        UnmapViewOfFile(consumer);
    if (retained)
        CloseHandle(retained);
    CloseHandle(process.hProcess);
    CloseHandle(ready);
    CloseHandle(stop);
}
} // namespace

int main(int argc, char** argv) {
    if (argc == 3 && (!std::strcmp(argv[1], "--writer-release") || !std::strcmp(argv[1], "--writer-crash")))
        return RunWriter(static_cast<DWORD>(std::strtoul(argv[2], nullptr, 10)),
                         !std::strcmp(argv[1], "--writer-release"));
    int failures = 0;
    const auto check = [&](bool value, const char* text) {
        if (!value) {
            ++failures;
            std::printf("FAIL: %s\n", text);
        }
    };
    auto* producer = HandsIPC::CreateProducer(GetCurrentProcessId());
    if (!producer) {
        std::printf("FAIL: could not create isolated IPC fixture\n");
        return 1;
    }
    Hands::TrackingFrame unpublished;
    unpublished.tick = 42;
    check(!HandsIPC::ReadFrame(producer, unpublished) && unpublished.tick == 42,
          "fresh channel exposes no tracking before its first producer sample");
    Hands::TrackingFrame frame;
    frame.present = true;
    frame.mounted = true;
    frame.tick = GetTickCount();
    frame.head.orientationValid = true;
    frame.head.positionValid = true;
    frame.head.tick = frame.tick;
    HandsIPC::PublishFrame(producer, frame);
    InterlockedExchange(&producer->connected, 0);
    InterlockedExchange(&producer->consumerHeartbeatTick, 0);
    Hands::TrackingFrame received;
    check(Sample(received), "consumer reads initial sample before producer acknowledges connection");
    check(InterlockedCompareExchange(&producer->consumerHeartbeatTick, 0, 0) != 0,
          "initial consumer announces heartbeat");
    check(received.present && received.mounted, "consumer receives actual published payload");
    const auto race = [&](auto&& test) {
        const LONG sequence = InterlockedCompareExchange(&producer->sequence, 0, 0);
        InterlockedExchange(&producer->sequence, sequence | 1);
        test();
        InterlockedExchange(&producer->sequence, sequence);
    };
    race([&] {
        check(Sample(received), "transient producer seqlock write retains last fresh accepted head");
        check(received.head.tick == frame.head.tick, "cached payload preserves original sensor tick");
        Sleep(110);
        check(!Sample(received), "cached frame expires during continued producer write");
    });
    frame.head.tick = GetTickCount();
    HandsIPC::PublishFrame(producer, frame);
    check(Sample(received), "fresh producer frame resumes after expired cache");
    frame.mounted = false;
    HandsIPC::PublishFrame(producer, frame);
    check(!Sample(received), "explicit unmounted payload immediately revokes accepted pose");
    race([&] { check(!Sample(received), "seqlock race cannot resurrect pose after explicit unmount"); });
    frame.mounted = true;
    frame.head.tick = GetTickCount();
    HandsIPC::PublishFrame(producer, frame);
    check(Sample(received), "valid remounted frame resumes tracking");
    const LONG host = InterlockedCompareExchange(&producer->hostPid, 0, 0);
    race([&] {
        InterlockedExchange(&producer->hostPid, host + 1);
        check(!Sample(received), "another host cannot inherit previous writer cached pose");
        InterlockedExchange(&producer->hostPid, host);
    });
    frame.head.tick = GetTickCount();
    HandsIPC::PublishFrame(producer, frame);
    check(Sample(received), "original writer resumes with an actual complete frame");
    // Body heading uses raw input, independently of whether a controller has
    // a tracked 6DOF pose. It must still obey the producer/frame lifecycle.
    installed = true;
    frame.tick = frame.head.tick = GetTickCount();
    frame.hands[1].inputValid = true;
    frame.hands[1].stick[0] = .65f;
    HandsIPC::PublishFrame(producer, frame);
    float rightStick = 0;
    check(NativeHands::ReadRightStick(rightStick) && std::fabs(rightStick - .65f) < .001f,
          "fresh manual right stick is available without a controller pose");
    installed = false;
    check(NativeHands::ReadRightStick(rightStick) && std::fabs(rightStick - .65f) < .001f,
          "manual turning priority survives disabled visible hands");
    installed = true;
    frame.hands[1].inputValid = false;
    HandsIPC::PublishFrame(producer, frame);
    check(!NativeHands::ReadRightStick(rightStick) && rightStick == 0,
          "invalid input cannot keep manual turning latched");
    frame.hands[1].inputValid = true;
    frame.tick = GetTickCount() - 101;
    HandsIPC::PublishFrame(producer, frame);
    check(!NativeHands::ReadRightStick(rightStick) && rightStick == 0,
          "old input frame cannot suspend body follow indefinitely");
    frame.tick = frame.head.tick = GetTickCount();
    HandsIPC::PublishFrame(producer, frame);
    check(NativeHands::ReadRightStick(rightStick), "fresh input resumes after stale input");
    // Exercise Apply itself against a local player fixture, never game memory.
    // Both eyes share a camera pair while the host can publish between them.
    std::array<unsigned char, 0x1200> playerMemory{};
    image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const auto playerVtable = image + kPlayerVtableRva;
    const unsigned firstPerson = 1;
    std::memcpy(playerMemory.data(), &playerVtable, sizeof(playerVtable));
    std::memcpy(playerMemory.data() + kPlayerModeOffset, &firstPerson, sizeof(firstPerson));
    const auto player = reinterpret_cast<std::uintptr_t>(playerMemory.data());
    const NativeCameraMath::CameraPose base{};
    const NativeCameraMath::Vec3 cameraHead{};
    const auto publishVisual = [&] {
        frame.tick = frame.head.tick = GetTickCount();
        for (unsigned side = 0; side < 2; ++side)
            frame.hands[side].pose.tick = frame.tick;
        HandsIPC::PublishFrame(producer, frame);
    };
    const float identityQuat[4] = {0, 0, 0, 1};
    Hands::RotationFromQuat(identityQuat, frame.head.rotation);
    for (unsigned side = 0; side < 2; ++side) {
        auto& hand = frame.hands[side];
        Hands::RotationFromQuat(identityQuat, hand.pose.rotation);
        hand.pose.orientationValid = hand.pose.positionValid = true;
        hand.pose.position[0] = side ? .2f : -.2f;
        hand.pose.position[1] = -.3f;
        hand.pose.position[2] = -.4f;
        hand.grip = .2f;
        hand.trigger = .1f;
    }
    publishVisual();
    NativeHands::Apply(player, base, base, {}, 0, &cameraHead, 100);
    NativeHands::VisualTargets firstEye, secondEye;
    Hands::TrackingFrame firstInput, secondInput;
    check(NativeHands::GetVisualTargets(firstEye, firstInput) && firstEye.active[0] && firstEye.active[1],
          "first eye accepts both tracked hands through the actual Apply path");
    check(NativeHands::Snapshot().fresh[0] && NativeHands::Snapshot().fresh[1],
          "status reports both currently valid visual hand samples");
    frame.hands[1].pose.position[0] += .12f;
    frame.hands[1].grip = .9f;
    frame.hands[1].trigger = .8f;
    frame.hands[1].stick[0] = -.7f;
    publishVisual();
    NativeHands::Apply(player, base, base, {}, 0, &cameraHead, 100);
    check(NativeHands::GetVisualTargets(secondEye, secondInput) && secondEye.stereoPair == 100 &&
              std::memcmp(&firstEye.pose[1], &secondEye.pose[1], sizeof(firstEye.pose[1])) == 0 &&
              secondEye.grip[1] == firstEye.grip[1] && secondEye.trigger[1] == firstEye.trigger[1] &&
              secondEye.sampleTick[1] == firstEye.sampleTick[1],
          "a host update between eyes cannot change one eye's hand position, curl or sensor age");
    check(secondInput.hands[1].pose.position[0] == firstInput.hands[1].pose.position[0] &&
              secondInput.hands[1].pose.tick == secondEye.sampleTick[1] &&
              secondInput.hands[1].grip == secondEye.grip[1],
          "gesture processing receives the physical sample that produced the visual pose");
    check(NativeHands::ReadRightStick(rightStick) && std::fabs(rightStick + .7f) < .001f,
          "raw turning input remains current while visual hand poses are frozen");
    NativeHands::Apply(player, base, base, {}, 0, &cameraHead, 101);
    check(NativeHands::GetVisualTargets(secondEye) &&
              std::fabs(secondEye.pose[1].position.z - firstEye.pose[1].position.z) > 10.f &&
              secondEye.grip[1] == .9f,
          "the next stereo pair accepts the updated hand sample");
    frame.hands[0].pose.orientationValid = false;
    publishVisual();
    NativeHands::Apply(player, base, base, {}, 0, &cameraHead, 101);
    check(NativeHands::GetVisualTargets(secondEye) && !secondEye.active[0] && secondEye.active[1],
          "tracking loss revokes the affected frozen hand without hiding the other hand");
    frame.hands[0].pose.orientationValid = true;
    publishVisual();
    NativeHands::Apply(player, base, base, {}, 0, &cameraHead, 101);
    check(NativeHands::GetVisualTargets(secondEye) && !secondEye.active[0],
          "a lost hand cannot reappear in just the second eye of a pair");
    NativeHands::Apply(player, base, base, {}, 0, &cameraHead, 102);
    check(NativeHands::GetVisualTargets(secondEye) && secondEye.active[0] && secondEye.active[1],
          "a new pair restores valid controller tracking");
    Sleep(110);
    check(!NativeHands::GetVisualTargets(secondEye),
          "unrendered frozen hand samples expire at their original sensor age");
    check(!NativeHands::Snapshot().fresh[0] && !NativeHands::Snapshot().fresh[1],
          "status cannot keep reporting fresh hands after rendering stops");
    publishVisual();
    NativeHands::Apply(player, base, base, {}, 0, &cameraHead, 103);
    check(NativeHands::GetVisualTargets(secondEye), "fresh tracking resumes visual hands after expiry");
    InterlockedExchange(&producer->shutdown, 1);
    check(!Sample(received), "producer shutdown suppresses controller input immediately");
    check(!shared && !connected.load() && !hostAlive.load(),
          "shutdown detaches orphanable consumer view and clears connection status");
    NativeHands::Apply(player, base, base, {}, 0, &cameraHead, 103);
    check(!NativeHands::GetVisualTargets(secondEye) && !havePairFrame,
          "shutdown clears the frozen pair before a second eye can render it");
    check(!NativeHands::ReadRightStick(rightStick) && rightStick == 0,
          "producer shutdown clears manual turn input");
    InterlockedExchange(&producer->shutdown, 0);
    openAttempt = GetTickCount() - 1000; // isolated clock advance, no sleep needed
    race([&] { check(!Sample(received), "post-shutdown torn frame cannot reuse pre-shutdown cache"); });
    InterlockedExchange(&producer->heartbeatTick,
                        static_cast<LONG>(GetTickCount() - HandsIPC::ConsumerTimeoutMs - 1));
    check(!Sample(received), "silent producer is rejected");
    check(!shared && !connected.load(), "five-second silent producer releases the old mapped view");
    openAttempt = GetTickCount() - 1000;
    frame.head.tick = GetTickCount() - 101;
    HandsIPC::PublishFrame(producer, frame);
    check(!Sample(received), "stale head sample is rejected despite producer heartbeat");
    frame.head.tick = GetTickCount();
    frame.mounted = false;
    HandsIPC::PublishFrame(producer, frame);
    check(!Sample(received), "unmounted headset suppresses hands");
    UnmapViewOfFile(producer);
    DetachChannel(GetTickCount());
    RetainedChannel(false, check);
    RetainedChannel(true, check);
    std::printf("Native hands IPC: %s\n", failures ? "FAILED" : "passed");
    return failures ? 1 : 0;
}
