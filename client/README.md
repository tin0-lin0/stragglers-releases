# Stragglers Online · 0.6.7-beta.4 for Windows x64

This snapshot contains the Stragglers launcher, native runtime and multiplayer client. The matching library sources, build recipes and notices are in the unchanged dependency archive linked below. See [CHANGES.md](CHANGES.md) for changes to [Raven's port](https://github.com/ravencaio/tlou-remastered-pc/tree/v0.2.4).

Building the client requires no game data or online account. To play, supply your own copy of The Last of Us Remastered for PS4 (CUSA00552) with the 1.11 update. Online play connects to the separately operated Stragglers service. This project is independent of Sony and Naughty Dog.

[Full dependency sources](https://github.com/tin0-lin0/stragglers-releases/releases/download/v0.6.6-beta.2/Stragglers-Client-0.6.6-beta.2-dependency-sources.zip) (unchanged since 0.6.6-beta.2).
SHA-256 `63fa632e38362e23716a66e5b17b9af94c5674af6b465ee99cfabd58f2b098d3`

## Rebuild the Windows client

Use a short writable path, Windows x64, Python 3.11 or newer and MSYS2 CLANG64. Keep file names and line endings intact. Run the following from the extracted directory in PowerShell.

1. Install the packages in [NATIVE-BUILD.md](NATIVE-BUILD.md). Run the native build command below. The vendored submodules and FSR patches are in place.
2. Supply the third-party redistributables. The simplest option uses the matching Windows ZIP as an input for the portable Python environment, iced-x86, MSYS2 DLLs, Orbis and license files. Only third-party paths in `vendor-inputs.json` are read. Neither the Stragglers launcher nor the game runtime is taken from that ZIP. See below for a directory-based build.
3. Use a new output directory. The packager compiles the starter and Windows resources, installs scripts and dependencies, checks the inventory and writes a ZIP and SHA-256 file.

```powershell
.\build-native.ps1 -MsysRoot C:\msys64 -BuildDir ..\native-build -Jobs 4
python -B tools\build_client_067.py --native ..\native-build\gow3-probe.exe --release ..\Stragglers-Client-0.6.7-beta.4-windows-x64.zip --output ..\client-build
```

The original Windows ZIP has SHA-256 `36cd3d6bad2b6df7c818238f7f8cf8f426bc5fb94e2d3cf24ce9df9a465789d5`. The source build includes dated modification notices, a corrected DLL inventory and the GPLv3 text. Compiler and linker versions, timestamps, file order and build IDs can also affect the result. Rebuilt ZIPs have their own digests.

## Supply or modify the third-party components

Instead of `--release`, pass `--dependencies ..\vendor`. Place third-party files under that directory using the relative paths in `vendor-inputs.json`. It doubles as a per-file SHA-256 manifest. The packager accepts replacements at those paths with `--modified-dependencies`. Adjust the manifest and notices if you change the layout or versions. Use `--msys` to override the MSYS2 root.

- See the companion archive under `msys2/` for packages, recipes, patches and matching DLL names. Its `static/` directory supplies additional native library sources. DLLs go under `gow3_pc/out/`. Windows system components and build tools come from your installation.
- Use a Windows x64 CPython 3.10.11 installation with Tk under `python/`. The Python packages are cffi 2.0.0, cryptography 46.0.7, Pillow 12.3.0 and pycparser 2.23. Put iced-x86 1.21.0 in `gow3_pc/out/pydeps/`. Their source distributions are under `portable/`.
- For Orbis, run `python tools/build_pkg_extractor.py` from the snapshot with Git and Rust installed. The script checks out acf5f5d64cd5095fd6227cafe995863c7750b833 and applies tools/patches/orbis-large-pkg.patch before compiling. To use a clean local Git checkout at this revision, add --source with its path. In directory mode copy the generated gow3_pc/out/orbis/ contents to tools/orbis/ under the dependency directory and use --modified-dependencies for a local build. Keep the notices.
- Use the original third-party license files under `licenses/`. The package inventory in this archive's `THIRD-PARTY.txt` supersedes the list in the original Windows ZIP. Keep the notices and license texts with the copies they cover.

## Installation and checks

Extract the newly built ZIP into an empty folder. Open `TLOU Stragglers Online Launcher.exe` in `TLOU-Community`. See [the player guide](launcher/README-community.txt) for setup. Keep a separate copy of any existing installation.

For local tests run these commands after the native build, with CLANG64 on PATH. No production connection is required.

```powershell
$env:PATH = "C:\msys64\clang64\bin;$env:PATH"
cmake --build ..\native-build --target net-test net-file-close-test http-test services-test
foreach ($test in 'net-test','net-file-close-test','http-test','services-test') {
    & "..\native-build\$test.exe"
    if ($LASTEXITCODE -ne 0) { throw "$test failed" }
}
```

## Credits and licenses

Stragglers Online builds on ravencaio's PC port. See [upstream credits](UPSTREAM-CREDITS.md), the [vendor record](gow3_pc/gpu/VENDOR.txt), [GPLv2](LICENSE), [GPLv3](COPYING-GPL-3.0.txt) and the accompanying third-party notices. The upstream port and Stragglers modifications to it are provided under GPL version 2 or later. The Windows runtime links a GPL version 3 or later build of FFmpeg. Use GPL version 3 for the combined runtime. Individual third-party components retain their respective licenses. See the license texts for terms and warranty exclusions.
