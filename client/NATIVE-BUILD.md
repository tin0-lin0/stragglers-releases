# Stragglers 0.6.7-beta.1 Windows runtime

This guide covers the native runtime in the Windows x64 package. Use the separate client packaging instructions for the launcher and remaining dependencies.

## Build

1. Extract the source to a short writable path on Windows x64. Keep the directory layout intact.
2. Install MSYS2 and the CLANG64 packages below. Run this in the MSYS2 CLANG64 shell. Package names follow the Raven build instructions.
3. Open PowerShell in the directory containing `build-native.ps1` and run the command below. Use an empty build directory outside the source tree. Increase `-Jobs` if your CPU and RAM allow it.

```bash
pacman -S --needed \
  mingw-w64-clang-x86_64-{toolchain,cmake,ninja,pkgconf,python,llvm-tools} \
  mingw-w64-clang-x86_64-{vulkan-headers,vulkan-loader,vulkan-memory-allocator,glslang} \
  mingw-w64-clang-x86_64-{sdl3,fmt,boost,robin-map,xxhash,ffmpeg,opus,zydis} \
  mingw-w64-clang-x86_64-{spirv-tools,spirv-headers,spirv-cross}
```

```powershell
.\build-native.ps1 -MsysRoot C:\msys64 -BuildDir ..\native-build -Jobs 4
```

The result is `..\native-build\gow3-probe.exe`. In the client package it goes in `gow3_pc/out/` alongside the matching runtime DLLs. The script configures CMake/Ninja in RelWithDebInfo mode with Clang, disables PGO and LTO, builds the gow3-probe target and runs llvm-strip. It needs no game data, earlier client releases or server credentials. The bundled upstream `gow3_pc/build.sh` also targets unrelated upstream executables. Use the PowerShell entry point for this release.

## Source inputs

The six source dependencies below are expanded in the archive. No submodule checkout is needed. FSR-Vulkan already contains the three patches preserved under `gow3_pc/gpu/patches/fsr-vulkan`. Do not apply them again. No external FSR4 model bundle is needed.

| Dependency | Source revision |
|---|---|
| [FSR-Vulkan](https://github.com/FireBurn/FSR-Vulkan) | c64f093404125e960813f95f1996c14780f0dd69 |
| [ImGui](https://github.com/ocornut/imgui) | f1cc2ae15e53a861a874c3034aae6798fde194ab |
| [magic_enum](https://github.com/Neargye/magic_enum) | e046b69a3736d314fad813e159b1c192eaef92cd |
| [miniz](https://github.com/richgel999/miniz) | 2948eebafc5b9f1c69bebed80333e403a09bd62d |
| [Xbyak](https://github.com/herumi/xbyak) | cd6bad3cad2e07a3e277c23d2b1f065320024717 |
| [LibAtrac9](https://github.com/Thealexbarney/LibAtrac9) | efca2e3af35562a09a9bb6deed90e45b4b824dc4 |

The video core and other vendored inputs retain their provenance in `gow3_pc/gpu/VENDOR.txt` and upstream license files. Some test targets excluded from the default build still require their source files when CMake configures the project.

## Toolchain reference

The review build used MSYS2 CLANG64 with Clang/LLD/LLVM 23.1.4-2, CMake 4.4.5-1, Ninja 1.13.2-1, glslang 16.6.0-1, Vulkan headers and loader 1.4.363.0-1, Vulkan Memory Allocator 3.5.0-1, Boost 1.92.0-4, fmt 12.2.0-1, SDL3 3.4.18-1, FFmpeg 9.0.2-2, robin-map 1.4.1-1, xxhash 0.8.4-1 and Zydis 4.1.1-1. MSYS2 is rolling, so a fresh package installation may have other versions. Build timestamps and tool versions can change the executable hash.

