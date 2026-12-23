# Stragglers on Linux

Extract the entire Windows ZIP. Open Steam and a terminal in the folder
containing the launcher EXE. Run these commands as your regular user.

```sh
bash Stragglers-Proton.sh --check
bash Stragglers-Proton.sh
```

The check runs without launching the game or creating a prefix. It looks for
the Windows client, native Steam, stable Proton and Steam Linux Runtime 4.
Python 3.8+ and Bash are required. The game needs Vulkan 1.3 or newer from
a hardware GPU. The optional vulkaninfo check lists detected hardware devices
regardless of vendor. It cannot determine which GPU the game will actually use.

The helper prefers stable Proton 11.x, including point updates. If only a later
stable series is available, it must declare Steam Runtime 4 (4183110) in
toolmanifest.vdf. This path is untested on real hardware and uses a separate
prefix per major version to protect existing settings. Experimental and
Hotfix builds are never auto-selected.

Open Steam before launching. Use --terminal for a text prompt or --install to
create an optional desktop menu entry. Wine needs an explicit --wine and is
experimental. Flatpak and Snap Steam installations need separate testing.

Choose the extracted game and update folders in the Windows launcher. The
Linux home directory is usually under Z:\home. Try this path first. On
systems where Proton cannot verify a local mount, you can use an existing
drive letter mapped directly to the folder containing the game and update.
Restart the prefix after changing drive mappings. The script leaves your
mappings alone. Unknown media type is a warning and allows play.

The helper uses a dedicated Proton prefix under the XDG data directory
in stragglers-proton/compatdata. You may need to sign in and select your
folders again if you previously launched via Steam or a different prefix.
Find launch logs under the XDG state directory in stragglers-proton.
Run bash Stragglers-Proton.sh --test to test the runtime without the game.
