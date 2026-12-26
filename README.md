# Stragglers Online

**The Last of Us Remastered on PC** · Play the campaign without signing in, or join a Factions match with the same game files.

[![Download Windows x64](https://raw.githubusercontent.com/tin0-lin0/stragglers-releases/main/badges/windows.svg)](https://stragglers.online/download/latest-client) [![Join Discord](https://raw.githubusercontent.com/tin0-lin0/stragglers-releases/main/badges/discord.svg)](https://stragglers.online/discord) [![Factions multiplayer beta](https://raw.githubusercontent.com/tin0-lin0/stragglers-releases/main/badges/factions.svg)](#factions-on-pc)

| **Single player** | **Factions multiplayer** |
| :--- | :--- |
| [![Opening scene of the campaign on PC](https://raw.githubusercontent.com/tin0-lin0/stragglers-releases/main/screenshots/campaign.png)](https://github.com/tin0-lin0/stragglers-releases/blob/main/screenshots/campaign.png) | [![A Molotov explodes in an alley during a Factions playtest](https://raw.githubusercontent.com/tin0-lin0/stragglers-releases/main/screenshots/factions.png)](https://github.com/tin0-lin0/stragglers-releases/blob/main/screenshots/factions.png) |
| **Play Single Player** · No account required | **Multiplayer** · Sign in with Discord |

## Factions on PC

| Feature | What to expect |
| :--- | :--- |
| **Playlists** | Supply Raid · Survivors · Interrogation |
| **Matchmaking** | Pick a playlist and search. No invites or assigned slots needed. |
| **Gameplay** | Original weapon balance, loadouts and progression |
| **Performance** | **120 FPS** with little to no stutter in our multiplayer tests. Results depend on hardware and settings. |
| **Linux** | Standalone Windows build tested on **openSUSE with Proton 11**. See `LINUX.txt`. |
| **Known limits** | No host migration yet. If the host leaves, you may need to search again. |

**Looking for a match?** We're a small community. Check [Looking for Players](https://discord.com/channels/1572236973781942345/1572238926461014147) and agree on a playlist before you queue.

## Get started

[**Getting Started guide ↗**](https://stragglers.online/guide/getting-started) · Screenshots for campaign setup and Factions. If the homepage opens, sign in with Discord and choose **Getting started**. You can play the campaign without signing in.

> **Bring your own copy.** You'll need the US PS4 edition of The Last of Us Remastered (`CUSA00552`), update `1.11`, and a Windows x64 PC with Vulkan graphics. No game, update or DLC files are included.

1. [Download the client](https://stragglers.online/download/latest-client), extract the ZIP into a writable folder and run `TLOU Stragglers Online Launcher.exe`.
2. **Already have extracted files?** Select your base game and update folders. **Have supported PKGs?** Use **Install from PKG** once for each package. An SSD is recommended.
3. Choose **Play Single Player** for the campaign. For online play, start with **Multiplayer** in the launcher.

<details>
<summary><strong>Connect to Factions for the first time</strong></summary>

1. [Join Discord](https://stragglers.online/discord) and accept the rules. Use the same Discord account in the launcher to keep your progress.
2. Enable multiplayer and select **Sign in with Discord**. Create your player profile if prompted, match the browser code to the launcher and choose **Connect launcher**.
3. Select **Connect and launch**, accept the fair play agreement if prompted and enter **Factions MP** in the game. Keep the launcher open.

</details>

**Play fair.** Friendly trash talk is fine. Cheating, griefing and deliberate glitch abuse, including crab walking and wall shooting, will get you banned from multiplayer. Accidents happen. Your campaign stays playable.

## Client source

[Browse the client and runtime](client/) for the [0.6.7-beta.2 RecompLauncher release](https://github.com/tin0-lin0/stragglers-releases/releases/tag/v0.6.7-beta.2). See [build instructions](client/README.md) for the matching dependency sources. The [previous RecompLauncher release](https://github.com/tin0-lin0/stragglers-releases/releases/tag/v0.6.6-beta.2) has its [own source snapshot](https://github.com/tin0-lin0/stragglers-releases/tree/8abd0350ddf046bc9f887036d4c4262c2e7ef5f2/client).

On Windows, use a short checkout path or clone with `git clone -c core.longpaths=true https://github.com/tin0-lin0/stragglers-releases.git` for the longer shader filenames.

Each RecompLauncher release gets a snapshot in the same directory so you can [compare versions](https://github.com/tin0-lin0/stragglers-releases/commits/main/client/). The launcher profile in `client/launcher/` matches the shipped build. The root profile can include changes for the next release.

---

[Website](https://stragglers.online/) · [Client releases](https://github.com/tin0-lin0/stragglers-releases/releases) · [Report a problem](https://github.com/tin0-lin0/stragglers-releases/issues/new/choose)

Include your version, OS and steps to reproduce. Issues are public. Remove personal information and never upload game files, keys or sign-in codes.

Built on [ravencaio's PC port](https://github.com/ravencaio/tlou-remastered-pc). Stragglers Online is an independent community project unaffiliated with Sony Interactive Entertainment or Naughty Dog.
