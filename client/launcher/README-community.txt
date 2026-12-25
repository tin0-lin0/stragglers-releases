Stragglers Client - Multiplayer Beta
See release.json for the product version and platform.

0.6.3 configures bundled multiplayer DLC choices on recognized update data.
No game assets are included. Ordinary progression and loadout costs are kept.
After downgrading, check your loadouts: older clients may substitute DLC choices.
Beach and Financial Plaza still require their separate map files; avoid them.
For troubleshooting, set STRAGGLERS_BUNDLED_DLC=0 in the environment before
starting the launcher to retain the previous DLC behavior. Close the game and
launcher first. Remove that environment override to enable it again.

UPDATING YOUR CLIENT
RecompLauncher manages updates when launched from its library. Settings, saves
and PKG installations stay in its recompdata folder during updates. Keep your
original packages separately. Uninstalling the game can remove extracted files.
The manual update instructions below apply to standalone installations.

0.5 MIGRATION: the main executable was renamed. Extract into a fresh folder and
recreate shortcuts/taskbar pins that point to the old TLOU Launcher.exe. The new
ZIP does not delete old installations. Its native runtime/protocol is unchanged
from 0.4.4, so compatible 0.4.x clients can still play together.
Close the launcher and game before updating. Extract this ZIP to a fresh, writable
folder and open TLOU Stragglers Online Launcher.exe. Multiplayer settings and protected sign-in
now live in %LOCALAPPDATA%\Stragglers\client and survive replacing the ZIP.
The main launcher's base-game and update selections use that same settings.json.
Existing multiplayer selections are reused automatically; legacy main-launcher
folder choices migrate when that installation is opened with the updated launcher.
Moving the ZIP does not move your game files, saves or shader cache.
Campaign saves and the main launcher's settings are in analysis\tlou-user inside the
client folder. Copy that folder into the new client before its first start.
The launcher checks the extracted base and update folders before launch. Local
SSDs (including external SSDs) pass; HDDs or unknown media show a warning.
Detected network folders cannot launch. Keep extracted game files on local
storage; the original PKG archives are not read during normal gameplay.
Existing extracted game/update folders are reused; no PKG reinstallation is
needed. Keep your previous working client ZIP as a fallback.
This release uses protocol 2, unchanged from 0.4.4.
Before your first multiplayer connection, tick the fair play checkbox and
choose I agree. Back cancels the connection. Read the full rules opens the
pinned Discord post. Acceptance is stored in your local client settings.
A new Windows profile or Proton prefix will prompt again.

Multiplayer setup > In-game overlay is on by default. Toggle it during play
to show or hide the strip. Choose Top left, Top center (default) or Top right
beside the checkbox. Changes apply during play and persist across launches.
Online counts everyone connected to the game service, including you. It
refreshes every 25 to 30 seconds. Relay measures round-trip time to the
relay in milliseconds about every 3 seconds. Loss estimates missing packets
since connecting, with download first and upload second. Zero stays white,
nonzero loss below 1% is yellow and 1% or more is red. A dash means the
measurement is unavailable. The strip hides if all measurements are missing.

Open Multiplayer > Live connection. Reconnect after a server
update. The view shows relay status, relay RTT, upload/download rates, packet
counts, and directional sequence-gap estimates. Values refresh once a second;
server observations arrive with the five-second discovery heartbeat.
Rates include encrypted UDP payload and keepalives, excluding IP/UDP headers.
Sequence gaps are estimates, not proven gameplay loss: reordered packets may
fill gaps later, and missing tail packets are invisible until later traffic.
Ping is client-to-relay; direct LAN transport has no live measurements yet.
The local %LOCALAPPDATA%\Stragglers\client\factions-telemetry.json contains no account keys.

Extract the entire ZIP into a writable folder, then open TLOU Stragglers Online Launcher.exe.
Python, the modified runtime and the Orbis PKG extractor are included. No separate
extractor installation is needed. No game, update or DLC files are supplied.

GETTING STARTED
https://stragglers.online/guide/getting-started
The illustrated guide covers the campaign and Factions. If the homepage opens,
sign in with Discord and select Getting started. Campaign play needs no sign-in.

INSTALL FROM PKG
With RecompLauncher, Easy Setup does this for you. Choose both packages there and
press Set Up. It checks and unpacks them and shows the progress. Unpacking can take 30
minutes or more. On a slow drive or memory card, RecompLauncher may stop it after an hour.
Use a faster drive or choose extracted game folders then. Afterwards, Free Up Space in
RecompLauncher can remove the packages. Keep them if it is not offered. The steps below are
for standalone installations and for adding a package later.

Choose Install from PKG, select your package, then choose its installation parent
folder. Standalone installs default to the folder above the launcher.
RecompLauncher installs use its persistent data folder. The installer creates:
  CUSA00552        - base game 1.00
  CUSA00552-patch  - update 1.11
Install both packages. Each completed install updates the launcher's folder setting.
You can also select existing extracted base/update folders through Use extracted
game folders. Their parent uroot folders are accepted too.

Before extraction the launcher checks PS4 PKG magic, declared size, CUSA00552 title
and content IDs, base/update version, file paths and target-disk free space.
Required space includes extracted files, temporary file space, and headroom.
The PKG itself is retained. Existing installation folders are never overwritten.

If you have a trusted SHA-256 checksum, paste all 64 hexadecimal characters.
Otherwise leave it blank to skip the full-file scan. The installer always
verifies stored package digests and supported filesystem HMACs. Incomplete
integrity checks, missing decryption keys and unreadable files fail the install.
The one permitted omission is sce_sys/license.info metadata when its slot-2 key
is unavailable. This file is not used by the PC runtime. All stored integrity
checks must still pass and every other file must be readable. The omission is
logged and recorded in install-receipt.json; the installer does not create a substitute.
Arbitrary encrypted retail packages cannot be unpacked by this tool. Unsupported
packages receive an error; metadata-only output is never marked as installed.

Extraction uses a temporary folder on the destination drive. After all expected
files pass size checks, the folder is published and an install-receipt.json records
the verification result and package hash (null if skipped). Cancel stops this installation and
removes its staging files; it leaves existing installations alone. A power failure
or forced process kill can leave a .CUSA00552*.install-* directory; it is incomplete
and is never automatically selected as your game. Errors: analysis/pkg-install.log.
The scrolling Installation log displays extractor output, stage timings, hash
progress and verification results. Quiet stages show elapsed time, not an invented
completion percentage. The same activity is saved in analysis/pkg-install.log.

EVEN FRAME DELIVERY
This main launcher option reduces micro-stutter, mostly in multiplayer. Automatic
turns it on for NVIDIA cards only. Controls may respond about 2 ms later. Choose
Off if they feel slower or you see new graphics errors, then restart the game.
The game log (boot.log) shows "Early submit" with the state that was used.

SINGLE PLAYER
Choose Play Single Player for the campaign. No Discord or Stragglers sign-in
is required. Multiplayer access restrictions do not affect this mode.

MULTIPLAYER BETA
Join https://stragglers.online/discord and accept the rules with the same Discord
account you use for Stragglers. Returning players should keep their original
account to retain progress. If prompted, return to the browser tab after
joining and sign in again. If the code expires, start a new launcher sign-in.
Open Multiplayer, select "Enable multiplayer" and enter the
server URL (for this service: https://mp.stragglers.online). Choose Sign in with
Discord. In the browser, sign in/create your website profile if needed, check
the displayed code matches your launcher, and approve this device. The launcher
uses your chosen website player name. No separate game invite key is needed.

Sharing your launcher version is optional and off by default. If enabled,
signed-in multiplayer activity checks include the launcher release number.
The server operator can see the latest report for your account for 24 hours.
This adds no device ID, OS details, overlay usage or single-player reports.
Uncheck the option to stop sending it. Your last report will expire.

Multiplayer > Trophies lists the 18 Factions trophies. The game saves the ones
you earn on this PC. When you are signed in, the launcher sends their numbers and
dates to stragglers.online, where other members can see your list. Sharing is on
by default. Untick "Show my trophies to other members" to stop it. That removes
your list from the website, also for your other PCs.

The server assigns a connection slot automatically. The game starts even when
you are alone. Enter Factions to search; peers can arrive after you launch.
The transport supports multiple peers and rooms with capacity eight. The normal
start minimum is six; an explicitly configured test server can use two or four.
Client 0.4 supports all three settings. A server change requires a game relaunch,
not another download. Client 0.3 cannot join a server configured for four.
Six/eight-player voting, loading and gameplay still require human acceptance.
Allow higher-ping matches is ON by default from 0.6.0. It widens the generated
search criteria sooner, with a final strict ceiling of 400 ms peer RTT through
the relay. Turn it off before launch to restore the original policy. It can help
ping-based candidate rejection, but cannot fix missing replies or guarantee a join.
Use Troubleshooting to open logs, save a local support ZIP, or clear recognized
shader caches with the game closed. The support ZIP contains selected recent logs,
not credentials, saves or game content. Review before sharing; nothing is uploaded.
If you lose your Factions connection, note the time and save a support ZIP from
Troubleshooting. The existing client.log records brief tunnel errors and session
closures, including normal exits. Each entry shows the first observed side,
operation, error code when available and time since the last read from each side.
The first observed side alone cannot tell you who caused a disconnect. These
entries contain no packet contents or addresses and stop after eight per service
per run. They require no manual tracing.
An optional one-run helper diagnostic trace is available in Troubleshooting.
It is off by default, uses bounded local storage, and records timing and aggregate
packet counters rather than packet contents or player identities. Enable it before
launch when investigating a hitch, then create a support ZIP to share manually.
It helps diagnosis; it does not itself increase FPS or fix a slow connection.
New run logs are in %LOCALAPPDATA%\Stragglers\client\runs; large exported logs
include their start and end with omitted content marked. Clearing shaders sends
recognized cache entries to the Recycle Bin and causes recompilation next launch.
Launcher credentials expire after 30 days and are encrypted using Windows DPAPI
for your Windows account. Never copy credential files to another user or PC:
sign in through Discord there instead to keep the same server-side progression.
Sign out this launcher revokes its credential. Website /account/launchers lets
you revoke devices remotely. Revocation closes active game connections.
Legacy test saves are not automatically linked by matching a player name.
Installed game/update folders are remembered in your Windows profile. Start the game, then choose
Factions > Supply Raid > No Parties. Keep the launcher open during multiplayer.

CONNECTION CHECKS
The Connection checks tab runs once when the multiplayer window opens. Enter a
server DNS name (defaults to HTTPS) or a full URL, then choose Run checks to rerun.
It shows green PASS, amber CHECK / unverified, or red FAIL for DNS, TCP/TLS,
server health, player sign-in, an encrypted UDP round trip, and UPnP router status.
Results have a last-checked timestamp and become stale when connection settings
change. The last completed report is saved in
%LOCALAPPDATA%\Stragglers\client\factions-health.json; it contains no account keys.
Network checks and browser sign-in do not block the launcher UI.

The matching server exposes authenticated diagnostics and an expiring echo-only
UDP probe. Checks do not create accounts, reserve player slots or launch a game.
UDP tests include maximum-size packets and report client-to-relay RTT; a pass does
not prove that a full peer match will work. Old servers and LAN-only servers
report UDP as untested, not passed. The whole diagnostic job is capped at 30 seconds.
UPnP discovery and GetStatusInfo are read-only: no router port mappings are added.
No discovery response means unknown/unavailable, not proof UPnP is disabled.
UPnP is optional for relay play. There is no universal "outbound UDP enabled" flag.

The existing LAN prototype supports two PCs on a trusted private IPv4 network.
Profiles now upload/download through the helper and persist on a matching updated
server. Open log shows loaded/saved revisions. Game profile bytes remain opaque;
rank/clan restoration needs an in-game save/relaunch test. Old unsaved progression
is not imported automatically. No server means no confirmed save.
An updated relay-enabled server selects encrypted Internet UDP transport
automatically. Use its HTTPS URL. The helper checks UDP reachability before launch
and shows client-to-relay RTT in Open log. This mode needs no client router port
forwarding or VPN. If the network blocks outbound UDP, the check fails; TCP
gameplay fallback and automatic hole punching/UPnP are not implemented.
The 0.2 sign-in build passed a two-player Internet playtest. This 0.3 dynamic
transport needs a new end-to-end gameplay check. Use one client per PC; running
multiple clients on the same PC is not supported by this helper's local ports.
The old cloud deployment does not gain relay support merely by updating clients.
The multiplayer beta has no one-hour launcher limit. The game's own
inactivity rules still apply.
Beach / Financial Plaza map files remain absent from the
audited installation; avoid them. The installer does not supply missing DLC.

On Private Windows networks, run the included Allow Factions LAN.ps1 from an
Administrator PowerShell only if you need LAN play. This permits the runtime's
UDP 3658/49000 from the local subnet. Internet relay play needs no such rule.
For example, from this folder:
  powershell -ExecutionPolicy Bypass -File ".\Allow Factions LAN.ps1"
Move the folder before creating the rule, not afterwards. Add -Remove to undo it.

Upstream automatic updates are disabled for this community build so they cannot
replace the modified runtime. Keep the whole folder together when copying it.

EXTRACTOR AND SOURCE
Orbis: https://github.com/Antti/orbis
Revision: acf5f5d64cd5095fd6227cafe995863c7750b833
MIT OR Apache-2.0. Licenses and dependency notices are in tools/orbis.
Build recipe in the source checkout: tools/build_pkg_extractor.py
Bundle recipe: tools/build_client_066.py
Runtime/launcher license: LICENSE.txt. This is a community development build.

Discord activity (0.5.1)
----------------------
Show my game in Discord is optional in Multiplayer setup. It shares only
Stragglers Online and the logo while the game runs. Discord can start later or
restart; the helper retries quietly. Your Discord activity-sharing settings apply.
The checkbox applies on the next launch. No additional login is required.
If Discord also detects God of War, disable that incorrect Registered Games entry.

RECOMPLAUNCHER
Start through RecompLauncher each time. It handles updates and supplies a separate
data folder (RECOMPLAUNCHER_DATA) for settings, game profiles, caches and logs.
Select your game and update folders and sign in on first use. Keep the data
folder private. It can contain protected sign-in data. Standalone installs
continue to use their existing locations.
