#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmreg.h>
#include <xaudio2.h>
#include "native_reload_audio.hpp"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace {
using NativeReloadAudio::Cue;
using Bytes = std::vector<unsigned char>;
struct Clip {
    unsigned rate = 0;
    std::vector<std::int16_t> pcm;
};
enum Phase { Out, In, Chamber };
struct Family {
    const char* type;
    const char* names[3];
};
// Names from the game's animation sound bank. Related variants (SD, paired
// pistols and the Custom Rifle) use the same clips as their base template.
constexpr Family families[] = {
    {"GunHardballer", {"GunHardballer_ClipOut", "GunHardballer_ClipIn", "GunHardballer_Chamber"}},
    {"RifleM4", {"RifleM4A1_ClipOut", "RifleM4A1_ClipIn", "RifleM4A1_Chamber"}},
    {"GunBeretta", {"GunBeretta_ClipOut", "GunBeretta_ClipIn", "GunBeretta_Chamber"}},
    {"GunDesertEagle", {"Gun_DesertEagle_ClipOut", "Gun_DesertEagle_ClipIn", "Gun_DesertEagle_Chamber"}},
    {"GunPSM", {"GunPSM_Clip_Out", "GunPSM_Clip_In", "GunPSM_Chamber"}},
    {"GunRuger", {"GunRuger22SD_Clip_Out", "GunRuger22SD_Clip_In", "GunRuger22SD_Chamber"}},
    {"GunColt", {"GunColtPython_Open", "GunColtPython_Load1", "GunColtPython_Close"}},
    {"SmgUzi", {"GunUZI_ClipOut", "GunUZI_Clipin", "GunUZI_Chamber"}},
    {"SmgMP5", {"GunMP5_ClipOut", "GunMP5_ClipIn", "GunMP5_Chamber"}},
    {"RifleAK", {"RifleAKSU_ClipOut", "RifleAKSU_ClipIn", "RifleAKSU_Chamber"}},
    {"RifleM16", {"GunM16_ClipOut", "GunM16_ClipIn", "RifleM4A1_Chamber"}},
    {"RifleM60", {"RifleM4A1_ClipOut", "RifleM4A1_ClipIn", "GunM60_Chamber"}},
    {"Barrett", {"RiffleBarrettM95_ClipOut", "RiffleBarrettM95_ClipIn", "RiffleBarrettM95_Chamber"}},
    {"Dragunov", {"Dragunov_Clip_Out", "Dragunov_Clip_In", "Dragunov_Chamber"}},
    {"WA2000", {"Dragunov_Clip_Out", "Dragunov_Clip_In", "Dragunov_Chamber"}},
    {"Custom", {"Dragunov_Clip_Out", "Dragunov_Clip_In", "Dragunov_Chamber"}},
    {"R93", {"GunPersuader_Load2", "GunR93_Load", "GunR93_Chamber"}},
    {"Spas12", {"GunPersuader_Load2", "GunPersuader_Load", "GunPersuader_Chamber"}},
    {"Shotgun", {"GunPersuader_Load2", "GunPersuader_Load", "GunPersuader_Chamber"}},
    {"GunSawnOff", {"GunPersuader_Load2", "GunPersuader_Load", "GunPersuader_Chamber"}},
    {"Crossbow", {"CrossBow_Load2", "CrossBow_Load1", "CrossBow_Chamber"}},
};
constexpr unsigned cueCount = static_cast<unsigned>(Cue::Count);
constexpr unsigned voiceRate = 22050;
std::map<std::string, Clip> clips;
const Clip* weaponClips[std::size(families)][3]{};
const Clip* handling[cueCount]{};
const Clip* bluntHits[2]{};
HMODULE library = nullptr;
IXAudio2* engine = nullptr;
IXAudio2MasteringVoice* output = nullptr;
IXAudio2SourceVoice* voices[8]{};
unsigned channels = 0;
std::atomic<std::uint64_t> played[2][cueCount]{};
SRWLOCK lock = SRWLOCK_INIT;

Bytes ReadFile(const std::filesystem::path& path, std::size_t limit) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const auto length = file.tellg();
    if (length <= 0 || static_cast<std::uint64_t>(length) > limit)
        return {};
    Bytes bytes(static_cast<std::size_t>(length));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(bytes.data()), length))
        return {};
    return bytes;
}
unsigned U32(const unsigned char* at) {
    unsigned value = 0;
    std::memcpy(&value, at, sizeof value);
    return value;
}
Clip Decode(const unsigned char* data, unsigned size, unsigned block, unsigned samples, unsigned rate) {
    constexpr int steps[] = {
        7,    8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,   28,
        31,   34,    37,    41,    45,    50,    55,    60,    66,    73,    80,    88,    97,    107,  118,
        130,  143,   157,   173,   190,   209,   230,   253,   279,   307,   337,   371,   408,   449,  494,
        544,  598,   658,   724,   796,   876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878, 2066,
        2272, 2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845, 8630,
        9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
    constexpr int delta[] = {-1, -1, -1, -1, 2, 4, 6, 8};
    Clip clip;
    clip.rate = rate;
    clip.pcm.reserve(samples);
    for (unsigned start = 0; start < size && clip.pcm.size() < samples; start += block) {
        const auto* chunk = data + start;
        std::int16_t first = 0;
        std::memcpy(&first, chunk, sizeof first);
        int predictor = first, step = chunk[2];
        if (step > 88 || chunk[3])
            return {};
        clip.pcm.push_back(first);
        for (unsigned nibble = 0; nibble < (block - 4) * 2 && clip.pcm.size() < samples; ++nibble) {
            const unsigned code = (chunk[4 + nibble / 2] >> (4 * (nibble % 2))) & 15u;
            const int v = steps[step];
            const int difference =
                (v >> 3) + ((code & 1) ? v >> 2 : 0) + ((code & 2) ? v >> 1 : 0) + ((code & 4) ? v : 0);
            predictor = std::clamp(predictor + ((code & 8) ? -difference : difference), -32768, 32767);
            step = std::clamp(step + delta[code & 7], 0, 88);
            clip.pcm.push_back(static_cast<std::int16_t>(predictor));
        }
    }
    return clip;
}
Clip Load(const Bytes& header, const Bytes& wave, const std::string& name) {
    for (const char* directory : {"", "SoundFX\\Weapons\\Guns\\", "SoundFX\\Weapons\\_Guns\\"}) {
        const auto path = directory + name + ".wav";
        const auto found =
            std::search(header.begin(), header.end(), path.c_str(), path.c_str() + path.size() + 1);
        if (found == header.end())
            continue;
        const auto index = static_cast<std::size_t>(found - header.begin());
        const auto end = index + path.size() + 1;
        // InventoryMenu.WHD stores an offset into InventoryMenu.WAV and the
        // mono IMA WAV format after each 0-terminated sample path.
        for (auto at = end + 4; at + 40 <= header.size() && at < end + 20; ++at) {
            const auto* entry = header.data() + at;
            if (U32(entry - 4) != index || U32(entry) != 0x11 || U32(entry + 8) != 4 || U32(entry + 20) != 1)
                continue;
            const unsigned rate = U32(entry + 4), size = U32(entry + 16), offset = U32(entry + 24),
                           samples = U32(entry + 28);
            const unsigned block = U32(entry + 32), stride = U32(entry + 36);
            if (rate < 8000 || rate > 48000 || (block != 512 && block != 1024) ||
                stride != (block - 4) * 2 + 1 || !size || size % block || !samples || samples > rate * 4 ||
                U32(entry + 12) != samples * 2 || samples > std::uint64_t(size / block) * stride ||
                samples <= std::uint64_t(size / block - 1) * stride || offset > wave.size() ||
                size > wave.size() - offset)
                continue;
            auto clip = Decode(wave.data() + offset, size, block, samples, rate);
            if (!clip.pcm.empty())
                return clip;
        }
    }
    return {};
}
unsigned WeaponFamily(const char* type) {
    if (!type)
        return 0;
    for (unsigned i = 0; i < std::size(families); ++i) {
        const auto* prefix = families[i].type;
        if (std::strstr(type, prefix))
            return i;
    }
    return !std::strncmp(type, "Gun", 3) ? 0 : 1;
}
const Clip* ClipFor(const char* type, Cue event, unsigned side) {
    const auto next = played[side][static_cast<unsigned>(event)].load(std::memory_order_relaxed);
    if (event == Cue::Swing)
        return nullptr;
    if (event == Cue::BluntHit) {
        const auto* clip = bluntHits[next % std::size(bluntHits)];
        return clip ? clip : handling[static_cast<unsigned>(Cue::FistHit)];
    }
    if (event == Cue::Take || event == Cue::Holster || event == Cue::Draw || event == Cue::HolsterReady ||
        event == Cue::FistHit)
        return handling[static_cast<unsigned>(event)];
    if (event == Cue::BladeHit || event == Cue::DryFire)
        return handling[static_cast<unsigned>(event)];
    const auto phase = event == Cue::Eject ? Out : event == Cue::Seat ? In : Chamber;
    return weaponClips[WeaponFamily(type)][phase];
}
} // namespace

namespace NativeReloadAudio {
bool Initialize(void (*log)(const char*)) {
    wchar_t exe[32768]{};
    const auto size = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
    if (!size || size >= std::size(exe))
        return false;
    const auto root = std::filesystem::path(exe).parent_path() / L"Scenes";
    const auto header = ReadFile(root / L"InventoryMenu.WHD", 2 * 1024 * 1024);
    const auto wave = ReadFile(root / L"InventoryMenu.WAV", 8 * 1024 * 1024);
    if (header.empty() || wave.empty())
        return false;
    const auto loadSample = [&](const Bytes& bank, const Bytes& samples, const char* name) -> const Clip* {
        auto [entry, inserted] = clips.try_emplace(name);
        if (inserted)
            entry->second = Load(bank, samples, name);
        return entry->second.pcm.empty() ? nullptr : &entry->second;
    };
    const auto load = [&](const char* name) { return loadSample(header, wave, name); };
    for (unsigned i = 0; i < std::size(families); ++i)
        for (unsigned phase = 0; phase < 3; ++phase) {
            auto*& clip = weaponClips[i][phase];
            clip = load(families[i].names[phase]);
            if (!clip)
                clip = weaponClips[i == 0 ? 1 : 0][phase];
            if (log && !clip)
                log(families[i].names[phase]);
        }
    if (!weaponClips[0][Out] || !weaponClips[0][In] || !weaponClips[0][Chamber])
        return false;
    handling[static_cast<unsigned>(Cue::Take)] = load("GunColtPython_Load2");
    handling[static_cast<unsigned>(Cue::Holster)] = load("Gun_Back_2");
    handling[static_cast<unsigned>(Cue::Draw)] = load("Gun_Out_2");
    handling[static_cast<unsigned>(Cue::HolsterReady)] = load("GunMP5_ChamberClick");
    handling[static_cast<unsigned>(Cue::DryFire)] = load("Gun_Empty");
    {
        // The original training mission carries the common close-combat bank.
        const auto bank = ReadFile(root / L"C0-1" / L"C0-1__MAIN.WHD", 2 * 1024 * 1024);
        const auto samples = ReadFile(root / L"C0-1" / L"C0-1__MAIN.WAV", 8 * 1024 * 1024);
        const auto melee = [&](const char* name) { return loadSample(bank, samples, name); };
        bluntHits[0] = melee("SoundFX\\Weapons\\Punch_Body_Weapon1");
        bluntHits[1] = melee("SoundFX\\Weapons\\Punch_Face_Weapon2");
        handling[static_cast<unsigned>(Cue::BladeHit)] = melee("SoundFX\\Weapons\\_Guns\\Knife_Stab");
        handling[static_cast<unsigned>(Cue::FistHit)] = melee("SoundFX\\Weapons\\Punch_Body2");
        if (log && (!bluntHits[0] || !bluntHits[1] || !handling[static_cast<unsigned>(Cue::BladeHit)] ||
                    !handling[static_cast<unsigned>(Cue::FistHit)]))
            log("H2 stock close-combat sound bank is incomplete.");
        const auto fill = [](auto& variants) {
            const auto found =
                std::find_if(std::begin(variants), std::end(variants), [](const auto* clip) { return clip; });
            if (found != std::end(variants))
                for (auto*& clip : variants)
                    if (!clip)
                        clip = *found;
        };
        fill(bluntHits);
    }
    library = LoadLibraryExW(L"xaudio2_9.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!library)
        return false;
    using Create = HRESULT(WINAPI*)(IXAudio2**, UINT32, XAUDIO2_PROCESSOR);
    const auto create = reinterpret_cast<Create>(GetProcAddress(library, "XAudio2Create"));
    if (!create || FAILED(create(&engine, 0, XAUDIO2_DEFAULT_PROCESSOR)) ||
        FAILED(engine->CreateMasteringVoice(&output, XAUDIO2_DEFAULT_CHANNELS, XAUDIO2_DEFAULT_SAMPLERATE, 0,
                                            nullptr, nullptr, AudioCategory_GameEffects))) {
        Shutdown();
        return false;
    }
    XAUDIO2_VOICE_DETAILS details{};
    output->GetVoiceDetails(&details);
    channels = details.InputChannels;
    const WAVEFORMATEX format{WAVE_FORMAT_PCM, 1, voiceRate, voiceRate * 2, 2, 16, 0};
    for (auto& voice : voices) {
        if (FAILED(engine->CreateSourceVoice(&voice, &format, 0, 3.f)))
            continue;
        voice->Start();
    }
    const bool ready = std::any_of(std::begin(voices), std::end(voices), [](auto* voice) { return voice; });
    if (ready && log)
        log("H2 stock animation audio ready for reloads and shoulder holsters.");
    if (!ready)
        Shutdown();
    return ready;
}
void Play(const char* type, Cue event, unsigned side) {
    const auto cue = static_cast<unsigned>(event);
    if (cue >= cueCount || side > 1)
        return;
    AcquireSRWLockExclusive(&lock);
    const auto* clip = ClipFor(type, event, side);
    if (clip) {
        for (auto* voice : voices) {
            if (!voice)
                continue;
            XAUDIO2_VOICE_STATE state{};
            voice->GetState(&state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
            if (state.BuffersQueued ||
                FAILED(voice->SetFrequencyRatio(static_cast<float>(clip->rate) / voiceRate)))
                continue;
            if (channels == 2) {
                const float pan[2] = {side ? .58f : .85f, side ? .85f : .58f};
                voice->SetOutputMatrix(output, 1, 2, pan);
            }
            voice->SetVolume(event == Cue::HolsterReady ? .26f : .82f);
            XAUDIO2_BUFFER buffer{};
            buffer.AudioBytes = static_cast<UINT32>(clip->pcm.size() * sizeof(clip->pcm[0]));
            buffer.pAudioData = reinterpret_cast<const BYTE*>(clip->pcm.data());
            buffer.Flags = XAUDIO2_END_OF_STREAM;
            if (SUCCEEDED(voice->SubmitSourceBuffer(&buffer)))
                ++played[side][cue];
            break;
        }
    }
    ReleaseSRWLockExclusive(&lock);
}
Counts Snapshot() {
    Counts result{};
    for (unsigned side = 0; side < 2; ++side)
        for (unsigned cue = 0; cue < cueCount; ++cue)
            result[side][cue] = played[side][cue].load(std::memory_order_relaxed);
    return result;
}
void Shutdown() {
    AcquireSRWLockExclusive(&lock);
    for (auto& voice : voices)
        if (voice) {
            voice->DestroyVoice();
            voice = nullptr;
        }
    if (output) {
        output->DestroyVoice();
        output = nullptr;
    }
    if (engine) {
        engine->Release();
        engine = nullptr;
    }
    if (library) {
        FreeLibrary(library);
        library = nullptr;
    }
    for (auto& family : weaponClips)
        for (auto& clip : family)
            clip = nullptr;
    for (auto& clip : handling)
        clip = nullptr;
    for (auto& clip : bluntHits)
        clip = nullptr;
    clips.clear();
    ReleaseSRWLockExclusive(&lock);
}
} // namespace NativeReloadAudio
