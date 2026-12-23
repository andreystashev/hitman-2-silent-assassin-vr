# Third-party notices

The [MIT license](LICENSE) covers the original Hitman 2 VR code and
documentation. Third-party components retain their own licenses.
Hitman 2: Silent Assassin is by IO Interactive. A separately installed copy
is required. The project ships no original game executable, assets or headset
runtime.

| Component | Use | License and provenance |
| --- | --- | --- |
| MinHook and Hacker Disassembler Engine | Native hooks in the game DLL | [BSD-2-Clause notices](licenses/MinHook-LICENSE.txt), [vendored source](vendor/minhook) |
| d3d8to9 | Modified translator for the D3D9On12 renderer | [BSD-2-Clause license](licenses/d3d8to9-LICENSE.txt), [source and modifications](vendor/d3d8to9/provenance.json) |
| DXVK 3.1.1 | x86 D3D8 and D3D9 Vulkan wrappers retrieved at build time | [zlib license](licenses/DXVK-LICENSE.txt), [upstream release](https://github.com/doitsujin/dxvk/releases/tag/v3.1.1) |
| Vulkan-Headers 1.2.198 | Vulkan declarations for renderer interop | [Apache-2.0 license](licenses/Vulkan-Headers-LICENSE.txt), [pinned inputs](vendor/vulkan/source.json) |
| OpenXR SDK 1.1.65 | Khronos headers and x64 OpenXR loader | [Apache-2.0 license](licenses/OpenXR-LICENSE.txt), [loader build and provenance](vendor/openxr/README.md) |
| JsonCpp | OpenXR loader's JSON parser | [JsonCpp public domain/MIT terms](licenses/JsonCpp-LICENSE.txt) |
| LLVM-MinGW | Compiler and statically linked Windows/C++ support | [LLVM](licenses/LLVM-LICENSE.txt), [libc++](licenses/libcxx-LICENSE.txt), [libc++abi](licenses/libcxxabi-LICENSE.txt), [libunwind](licenses/libunwind-LICENSE.txt), [compiler-rt](licenses/compiler-rt-LICENSE.txt), [MinGW-w64 runtime](licenses/MinGW-w64-runtime-LICENSE.txt), [winpthreads](licenses/winpthreads-LICENSE.txt) |
| Meta PC SDK 1.10 | Builder-provided API headers for the VR hosts | [Oculus SDK terms](licenses/Oculus-SDK-LICENSE.txt), [Meta PC SDK download](https://developers.meta.com/vr/downloads/package/oculus-sdk-for-windows/1.10.0/) |
| Windows audio policy | System audio interfaces, with EarTrumpet reference attribution | [Audio reference sources and terms](licenses/THIRD-PARTY-AUDIO.txt) |

SDK headers for LibOVR and its runtime binaries are obtained separately.
The Meta host loads the installed Meta PC runtime. The OpenXR host uses the
Khronos loader with the chosen OpenXR runtime. The launcher retains the
Meta, Virtual Desktop, SteamVR, OpenXR and Automatic connection profiles.

D3D9On12 and D3DX9_43 are Windows/DirectX prerequisites. The optional recorder
uses a separate installation of Python and FFmpeg. See the
[build and recorder prerequisites](docs/BUILD.md).
