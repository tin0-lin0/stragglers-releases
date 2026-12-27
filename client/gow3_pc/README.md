# Runtime

The runtime that runs The Last of Us Remastered on Windows (see the [main README](../README.md)).
It started from the gow3_pc project, whose names it keeps internally (`gow3-probe.exe`, `GOW3_*`
settings, `gow3_*` files).

| Path | Contents |
|---|---|
| `src/` | The C runtime: loader (`probe.c`) and the PS4 system libraries the games use: memory, threads, files, save data, audio (ATRAC9, MP3), pad, video decoding, services. |
| `gpu/` | The GPU library: the shadPS4 video core (command processor, shader recompiler, Vulkan renderer, buffer and texture caches) and `gpu/shim/` (window, settings, in-game menu, fibers, Videodec2, movie scaling). |
| `scripts/` | Preparation of a game executable (`prepare.py`, `link_modules.py`, `content_profile.py`) and the update view (`game_update.py`). |
| `tests/` | Unit tests of runtime and GPU parts (CMake targets, built on demand). |

Build: `./build.sh` from an MSYS2 CLANG64 shell (packages: [packaging/windows/README.md](packaging/windows/README.md)).
The result is `out/gow3-probe.exe`; `tools/probe_tlou.py` starts it with a prepared game.

Useful settings (environment, for diagnostics; `tools/probe_tlou.py` sets the usual ones):

| Variable | Effect |
|---|---|
| `GOW3_GPU_ID=<n>` | Vulkan device to use (index in the log's GPU list). |
| `GOW3_ASYNC_READBACK=1` | GPU readbacks without waiting for the frame. |
| `GOW3_AUTO_EOP_READBACK=1` | Small compute outputs (256 B-8 KiB) of any shader read back at the end-of-pipe event, beside the known physics results (the Android fork's rule; off by default). The log lists them every 5 s as `hash:slot:bytes` ("Automatic EOP readbacks"), the form `GOW3_EOP_READBACK_SHADERS` takes. On PC it reads back 12-17 times as many results as the known ones alone. |
| `GOW3_TLOU_MEMCPY_READBACK=0`, `GOW3_CLOTH_ALL_SIZES=0` | Turn off the end-of-pipe readbacks of `Cs_MemCpy` (82c46b8b) copies of up to 64 KiB, and of the cloth joint results of the 64-, 256- and 512-vertex solvers (then only the 128-vertex ones, as before). The first fixed NPCs moving in jumps. The copies of the mesh ray casts' results (`Cs_RayTraceGatherHits` c360dc8b, bullet impacts and foot probes) are read back either way. |
| `GOW3_OCCLUSION_QUERIES=0` | The made-up occlusion query results of before (every query sees pixels) instead of Vulkan occlusion queries. The Last of Us then thinks a character is always under the crosshair, and the player's pistol and rifle bullets go through scenery. The log counts the queries every 5 s ("Occlusion queries"). |
| `GOW3_RAYCAST_DIAG=1` | The Last of Us 1.11, diagnostics: a hook at the mesh ray caster's `HandleResults` (eboot 0xb5b1e0) logs, every 5 s, the rays and hits the game read by requester (callback `0x6b8390` = a bullet's impact effect, `0x7bc800` = characters' foot probes) and how many hits do not lie on their ray (read before the GPU wrote them); the GPU side counts the hits written (waiting for the GPU at each event: slower). |
| `GOW3_RESULT_WATCH=<hash>:<slot>,...` | With `GOW3_EXEC_WATCH=r:0` and `GOW3_WATCH_HOST=1`: CPU data watches on these compute outputs in turn, logging the game code that touches them (diagnostics; sampled, so no hits proves nothing). |
| `GOW3_FRAME_STATS=1`, `GOW3_FAULT_STATS=1`, `GOW3_PERF_DIAG=1` | Frame, fault and wait statistics every 5 s in the log. |
| `GOW3_RING_SKIP_STATIC=0` | Copies read-only buffers into the constant ring that the draw recording thread already keeps in video memory. By default they are left there. `GOW3_RING_STATS=1` prints every 5 s what was copied, refused and left out, and what the ring waits for. |
| `GOW3_CONSTANT_RING=0` | The draw recording thread serves all constants, as it did in most matches up to 0.6.7-beta.4, where the ring got stuck. The way back if a picture looks wrong (`Constants through the ring` in the launcher's debug window). |
| `GOW3_FRAME_DUMP_TRIGGER=<file>`, `GOW3_DUMP_DIR=<folder>` | Creating the file writes the shown picture as raw pixels. A number in it (up to 900) writes that many frames in a row, to find a single wrong one. |
| `GOW3_GPU_PROFILE=1` | GPU time per render pass (slows rendering). |
| `GOW3_FAULT_TRACE=1` | The first 64 access violations, written straight to the log. |
| `GOW3_DUMP_SHADERS=1` | Shader binaries, IR and SPIR-V to the shader dump folder. |
| `GOW3_GPU_CHECKPOINTS=4` | NVIDIA checkpoints around every GPU operation; a lost device prints the last ones reached (the marker of an operation is recorded before it). `=1`/`=2` add the device fault report, which loses the device on GTX 10 series cards. |
| `GOW3_TRACE_DISPATCH=<hex>,...` | The last 64 dispatches of these compute shaders (groups, LDS size, bound buffers), printed when the device is lost. |
| `GOW3_PIPELINE_STATS=1` | The driver's statistics (registers, stack, shared memory) of each compute pipeline above 256 threads. |
| `GOW3_NET_ENABLE=1` | Opt-in IPv4 TCP sockets and synchronous hostname resolution through the host OS. Sends real traffic to the configured destination; not restricted to localhost. Default: offline. Does not enable PSN or network HTTP. See the transport test below. |
| `GOW3_NET_TRACE=1` | Multiplayer research: every PSN (NP), network, HTTP, voice and add-on call the game makes, with its arguments (URLs and host names as text) and result, as `NetTrace:` lines in the log. |
| `GOW3_NP_SIGNED_IN=1` | Multiplayer research: a connected cable (`GOW3_NET_IP`, default 10.0.0.2, NAT type 2) and a PSN sign-in as `GOW3_NP_ONLINE_ID` (default the user name) with PS Plus and a placeholder authorization code. This switch alone makes no network transfers. Without a local HTTP configuration Factions stops at "Error downloading the configuration file". TCP/DNS require `GOW3_NET_ENABLE=1` separately. |
| `GOW3_NET_TRACE_FILES=1` | With `GOW3_NET_TRACE=1`: the file calls in `/download0` too (open, stat, rename, unlink, utimes, mkdir there, and write and close of what such an open returned), where the online code keeps its downloads. |
| `GOW3_HTTP_FILES=<folder>` | HTTP GET requests answered from files: `http://<host>/<path>` is `<folder>/<host>/<path>` (200 with Content-Length and Last-Modified); any other URL still fails, nothing goes to the network. `tools/tlou_net_config.py build --host <ip>` writes the online configuration Factions downloads (`net10.bin.psarc.crypt`, from the update's own `net-10.bin` with its server hosts replaced) into `analysis/tlou-user/http`. With it Factions loads that configuration and stops at "Error: authentication failed" (no ticket server yet). |
| `GOW3_ADDCONT=<label>,...` | These entitlement labels (e.g. `THELASTOFUSDLC01`) are listed as owned add-ons without data of their own (unlock keys), for content already in the game's archives. Factions asks for "free map content" without them. |
| `GOW3_LANGUAGE=<id>` | The PS4 system language the game sees (default 1, English US; 0 Japanese, 9 Korean, 10 Chinese traditional, 17 Brazilian Portuguese, ...). The launcher's Game language sets it. |
| `GOW3_PLAYGO_ALL_LOCAL=1` | Every PlayGo chunk reported as installed. By default a dub chunk (`<language>-sp`/`-mp`) whose `sound1/streams/speech/<chunk>.psarc` is missing is reported as not downloaded, so the game speaks English instead of opening a file that is not there. |
| `GOW3_VK_VALIDATION=1` | Vulkan validation layer (with `VK_ADD_LAYER_PATH` pointing at it); `GOW3_VK_VALIDATION_CORE=0` keeps only its thread-safety checks, fast enough to play. |
| `GOW3_PASCAL_CLOTH512=1` | The largest cloth solver as it is on NVIDIA cards before Turing too (it loses the device there; by default it runs as 256 threads with 2 vertices each). `=skip`: not run on those cards; `=0`: not run anywhere; `=2`: 2 vertices per thread everywhere. |
| `GOW3_LANE_COARSEN=<hash>[:2\|:4],...` | These compute shaders run 2 (or 4) guest invocations per thread, their workgroups that much smaller (diagnostics; the log names any shader that cannot). `lane-traversal-test` writes a small example. |
| `GOW3_HUD_BARS=0` | On a display wider than 16:9 (`GOW3_DISPLAY_ASPECT`), the interface's full-screen layers stop at the 16:9 edges again (`src/runtime_hud.c`). `GOW3_HUD_DIAG=1` (or `=2`, more often) logs the interface's quads. |
| `GOW3_VERTEX_INPUT_DYNAMIC=1` / `=0` | `VK_EXT_vertex_input_dynamic_state` on or off. Default: off on Intel's Windows driver (black or blue 3D on the HD 630 in the God of War III and Uncharted ports), on elsewhere; when off, pipelines carry their vertex formats and the shader cache of the other mode is not reused. |
| `GOW3_LDS_BARRIERS=1` / `=0` | LDS barriers in compute shaders written for one 64-lane wave. Default: on for every GPU that cannot run 64-lane subgroups (NVIDIA, Intel, Apple), off on AMD. |
| `GOW3_MANUAL_INTERP=0` / `=1` | How fragment shaders get their inputs on NVIDIA. Default: computed in the shader from the three vertices on cards with fragment shader barycentrics (RTX 20 and newer), by the hardware with exact integers kept by a shader pass on older cards. `=0` gives an RTX card the older cards' path (test for #58, stripes on walls reported only on RTX); the log says which one ran. Part of the cache's profile: the other setting's shaders are kept aside and come back with it. |
| `GOW3_RTZ=1` / `=0` | Float rounding toward zero, which the game's shaders ask for. Default: left out on Intel's Windows driver (the menu scene came out white or with magenta textures on a UHD 630), used elsewhere. Cached shaders follow it (it is part of the cache's profile). |
| `GOW3_CACHE_PACK=0` | The shader cache and pipeline binaries read file by file again. By default the warm-up's reads of those tens of thousands of small files are also written into `shaders.pack` and `pipeline-binaries/binaries.pack` (when there is none, or enough files came after it), used from the next start: the GTX 1050 Ti laptop's warm-up went from 94-98 s to 19-22 s. A packed copy is used only while its file has the same size and write time and its hash matches. |
| `GOW3_VK_PIPELINE_CACHE=1` / `=0` | The driver's pipeline cache kept on disk (`vulkan-pipelines.bin` in the cache folder, for this GPU and driver only). Default: every pipeline on GPUs without pipeline binaries (Intel's Windows drivers, AMD's APU drivers), where the compile workers then share one cache; the compute pipelines only elsewhere (NVIDIA, AMD's discrete GPUs), since the pipeline binaries hold the graphics ones and none of the compute ones (an RX 7600 compiled those in 26-204 ms each on the GPU thread). `=1` keeps every pipeline everywhere, `=0` none. |
| `GOW3_FLOAT_CONTROLS=<letters>` | Diagnostics: keep only these float modes in translated shaders, `d` denormals, `r` rounding, `n` signed zero/inf/NaN (`0`: none). Use an empty cache folder (`GOW3_GPU_CACHE_DIR`) when changing it. |
| `GOW3_SAMPLE_SHADING_1X=1` / `=0` | Sample shading on draws with one sample (it changes nothing there). Default: left out on Intel's Windows driver, whose shadow passes lost the device with it. |
| `GOW3_WATERFALL_LANES=0` | Loops that serve a wave's lanes one relative register index at a time (`v_readfirstlane` + `v_cmpx_eq` + `m0` + `v_movrels`/`v_movreld`) as the PS4 runs them, through subgroup operations. Default: each lane uses its own index (same result, one pass); on NVIDIA's 32-lane subgroups the subgroup version left the last lanes of a group unserved in the volumetric lights' line set-up (cs `462b5273`, `05866787`, `bb1d430e`): wedges through the light (#55). Compute shaders cached before compile again once. |
| `GOW3_UNIFORM_BARRIERS=1` / `=0` | Workgroup barriers inside an `if` that differs between threads run for every thread (the if's LDS writes still follow it), as a PS4 wave runs `s_barrier`. Default: on Intel's Windows driver, which lost the device on the prefix sum cs `cf1b98a8` (CS_RadialAccumulate, the sun's radial light shafts) otherwise, and on NVIDIA, where RTX cards (Turing and newer) raced in it and drew hard-edged shafts pointing at the sun (#55; Pascal got it right by luck). Compute shaders cached the other way compile again once. |
| `GOW3_VK_DISABLE_EXT=<names,...>` | Treat these Vulkan extensions as unavailable, to run a GPU down another GPU's path (for example Intel's: `VK_KHR_maintenance8,VK_EXT_attachment_feedback_loop_layout,...`). |
| `GOW3_TEST_MAX_GROUPS_X=<n>` | A lower compute work group limit for the texture detiler, to test its splitting (Intel's limit is 65536) on GPUs without one. |
| `GOW3_SUBGROUP_PIN=0` | Leave the subgroup size to the driver on GPUs with a range of sizes (Intel: 8 or 16 to 32). By default shaders are required to use the size the recompiler lowered the PS4's 64-lane code for. |
| `GOW3_RENDER_SIZE_CACHE=0` | Diagnostics: cached shaders load whatever render size they were translated for, as before 12 Nov 2026. The Last of Us rewrites four literals of its shaders for its render size when it loads them (the ambient shadows' quarter-size grid, 480, 270, 1/480 and 1/270 at 1080p; eboot 1.11 0xC3BA30, constants 0.25 and 4.0 at 0x1192CC8), so a shader cached at another size draws those shadows off the objects with a light or dark band along their edges (#5, #66). By default such shaders compile again (`shader_recompiler/render_size_literals.h`). |
| `GOW3_QUARTER_DEPTH=0` | The Last of Us' quarter-size depth as the game writes it: the farthest of each 4x4 block (`Cs_DownsampleQuarterDepth`, cs `42cb16a5`). By default it is the depth of the block's top-left pixel, where the ambient shadows it is used to upsample are computed, which removes most of the light or dark outline along characters (#5, #66; `shader_recompiler/ir/passes/quarter_depth_pass.cpp`). |
| `TLOU_AMBIENT_SHADOWS=quarter` | (tools/probe_tlou.py) The ambient shadows and their depth at the game's quarter of the render size. By default they are drawn at half of it (`AMBIENT_SHADOWS_HALF`: render targets 0x18, 0x3F and 0x40), which halves the light ring where feet and wheels touch the ground (#66). |
| `GOW3_QUARTER_GRID=0` | The materials' grid for the ambient shadows as the game writes it (a quarter of its render size). By default it is the size of the texture they sample, read from its descriptor (`shader_recompiler/ir/passes/quarter_grid_pass.cpp`), as `TLOU_AMBIENT_SHADOWS` needs. |
| `GOW3_LOW_VRAM=auto\|1\|0` | Low video memory mode, for cards of 2-3 GB (`gpu/shadps4/video_core/renderer_vulkan/vk_low_vram.h`; the launcher's **Video memory**). Default auto: on for discrete cards with 3 GiB or less. VMA blocks of 32 MiB instead of 256 and VMA follows the driver's budget; no 64 MiB spare image block; image recycler 128 MiB; no pinned 128 MiB staging buffer (`GOW3_STAGING_LARGE_MB` still sets one), depth/color copies stage their own size, idle VRAM staging goes after 240 frames; buffer arena memory in 16 MiB chunks with one ahead, arenas give back memory unused for 20 s above max(384 MiB, a quarter of the card); under memory pressure the texture collector evicts images idle for 16/8/4 frames (2 right after an allocation went over the budget) instead of 16/80/160. In every mode an image or buffer that does not fit the budget is retried outside it, and a device-local buffer then goes to system memory, instead of an assertion. The 5 s log line `Video memory:` shows VMA's blocks against what is allocated in them and those over-budget allocations. |
| `GOW3_TRACE_SAMPLERS=<hex>,...` | Diagnostics: each distinct S# and T# these shaders bind, once (filters, mip filter, LOD range; image type, size, depth, levels, tiling). |
| `GOW3_WORKGROUP_SPLIT=0`, `GOW3_LDS_BOUNDS=0`, `GOW3_LDS_SIZE_KEY=0` | Compute shaders as before: large workgroups not split (NVIDIA), LDS accesses not bounds-checked like the PS4, one permutation for every LDS size. |

## Multiplayer transport test

`src/runtime_net.c` supplies `sceNetResolverStartNtoa`, TCP/UDP socket creation, bind, connect,
send/receive, sendto/recvfrom, socket/peer address queries, shutdown and close. It translates the PS4 IPv4 address layout, uses guest IDs
instead of native handles, and returns `0x80410100 | errno` with thread-local `sceNetErrnoLoc`.
`SO_NBIO` (0x1200), `SO_ERROR` (0x1007, read-only), `SO_SNDTIMEO` (0x1105), and
`SO_RCVTIMEO` (0x1106) at `SOL_SOCKET` (0xffff) are supported, as is `TCP_NODELAY`
(level 6, option 1). Both the sceNet and POSIX `setsockopt`/`getsockopt` exports use the
same guest socket IDs. POSIX errors return -1 and update both libc errno and sceNet errno.
Timeouts are 32-bit signed microseconds: a nonpositive value disables the timeout. Blocking
send/receive enforce a monotonic deadline and return EWOULDBLOCK if no bytes can transfer;
nonblocking calls return immediately. Successful transfers can still be partial. Other option
layouts, including BSD timeval options (0x1005/0x1006), remain unsupported;
receive also supports `MSG_PEEK`. Send/receive accept PS4 `MSG_DONTWAIT` (0x80),
including receive with PEEK: this skips waiting for that call without changing `SO_NBIO`
or the configured timeouts. Partial transfers and EOF are returned to the caller.
UDP preserves datagram boundaries, including empty datagrams; short receives discard the
remainder unless peeking. Address outputs honor the supplied buffer length. `SO_REUSEADDR`,
`SO_BROADCAST`, `SO_SNDBUF`, `SO_RCVBUF` and read-only `SO_TYPE` are also translated.
Native sockets stay nonblocking; guest blocking calls wait in interruptible 50 ms polls so
close/termination can cancel them without recycling a handle still in use by another thread.
`sceNetEpoll*` supports level-triggered IN/OUT/ERR/HUP events, ADD/MOD/DEL, microsecond
timeouts, abort (including a preserved abort), and destruction while waiting. Guest event
identifiers and 64-bit user data are preserved. Readiness uses host poll/WSAPoll in bounded
10 ms intervals; close/control/abort wake waiters immediately.

From this directory, after CMake configuration, in an MSYS2 CLANG64 shell:

```sh
cmake --build out/gpu --target net-test
./out/gpu/net-test.exe
```

The test starts a native TCP server on an ephemeral loopback port and uses the guest ABI to
resolve localhost and exchange 32 KiB of binary data. It also checks offline defaults, failed
resolution, invalid handles and addresses, refused connections, nonblocking I/O, half-close,
EOF, thread-local errors, and closing/terminating during a receive. Epoll tests cover connection
readiness, level triggering, timeout, control, error preservation, fairness, local/remote close,
abort and destruction during a wait. No game files are needed.
The POSIX option tests resolve the actual libkernel import NIDs, verify TCP_NODELAY on the
native socket, exercise receive deadlines and send backpressure against a local server, and
check output boundaries, validation, error isolation, and close cancellation with no timeout.
Per-call nonblocking tests cover receive/peek, send backpressure, unchanged socket mode,
and a subsequent ordinary receive that still waits for its deadline.
To compile just this test without configuring the renderer:

```sh
clang -std=c11 -O2 -Wall -Wextra -Werror -pthread -I. -Isrc tests/test_net.c -lws2_32 -o out/net-test.exe
```

On Linux, use `cc` and omit `-lws2_32` (the test is also in `build.sh --test`). Run tests with
a process timeout when automating them, so a transport regression cannot hang the test runner.

For game research, first generate the redirected configuration with
`python tools/tlou_net_config.py build --host 127.0.0.1` from the repository root, then set
`GOW3_HTTP_FILES` to its output folder, `GOW3_NP_SIGNED_IN=1`, `GOW3_NET_ENABLE=1` and
`GOW3_NET_TRACE=1`. The configured server port is preserved; a local test listener is not a
Factions ticket server. The latest in-game capture accepted the 8-byte hello reply and sent
a 64-byte `0x33` frame using `MSG_DONTWAIT`. The reference PS3 cipher and static key decrypt
that frame with a matching authentication tag: 42 bytes of plaintext containing the runtime's
simulated authorization code, plus two padding bytes. This confirms compatibility of this
client-to-server encryption path. The next in-game run accepted the encrypted server reply,
completed the session-manager `0x12d`/`0x12e` hello and sent `0x146` (ClientHello2).
Initialization then stopped at the old `sceNpSignalingCreateContext` signed-out stub.
`NetTrace: epoll-ready` logs returned readiness bits, descriptor and data
when they change (and on periodic samples), so an OUT-only poll loop is distinguishable
from incoming data, errors or hangup. Tests cover IN delivery with OUT still registered.

`runtime_services.c` now implements local `sceNpSignalingInitialize/CreateContext/DeleteContext/Terminate`
lifecycle for the simulated signed-in profile. Contexts retain the 36-byte NP ID, callback and
argument, return a four-byte handle, and reject stale handles. Termination clears registrations;
IDs are not reused across initialization cycles. Outside the explicit two-client mode below, no peer connection or ESTABLISHED callback is
fabricated: activation reports PEER_UNREACHABLE, and connection/net-info queries report their
specific unavailable errors. Internet signaling/NAT traversal remains unimplemented.
The services test checks actual import-NID routing, output boundaries, initialization errors,
offline behavior, capacity, deletion, reinitialization and absent peer connectivity.

The following in-game attempt passed context creation and failed at `sceNetSocket` type 6
(`SOCK_DGRAM_P2P`). The default implementation provides **P2P endpoint setup only**: type 6 handles,
virtual-port reservation on bind, local address queries, buffer sizes and stored
`SO_USECRYPTO` / `SO_USESIGNATURE` requirements. Duplicate virtual ports are rejected, while
distinct virtual ports can share the same physical port number. These endpoints do not bind
a native UDP socket or masquerade as ordinary UDP: peer signaling, packet framing, encryption
and authentication are not implemented. Sends return EOPNOTSUPP with an explicit diagnostic;
receives wait on an empty queue (or return EWOULDBLOCK), and close interrupts waits. No
ESTABLISHED connection or plaintext fallback is synthesized. Empty native UDP packets no
longer risk being interpreted as TCP EOF by epoll. Tests exercise UDP binary round trips,
peek/truncation, empty packets, timeouts, address boundaries, P2P options, duplicate binds,
no payload emission, and close/rebind lifecycle on Windows and Linux.

On Windows, `Factions Local Test.cmd` in the repository root runs
`tools/tlou_factions_test.py` with extracted folders `../CUSA00552/uroot` and
`../CUSA00552-patch/uroot` (override with `--game` and `--update`). It regenerates the
localhost configuration, uses a separate `analysis/factions-profile`, enables network traces,
and records both TCP directions on ports 7420 and 7412–7414. Wireshark's `dumpcap` records
only those loopback ports; `--no-pcap` keeps payload recording without Wireshark. The launcher
disables pipeline binaries by default to avoid the NVIDIA startup crash seen on the test host.
By default `tools/tlou_reference_backend.py` starts the actual ticket, location, voice and
session servers from [Comradesean's PS3 backend](https://github.com/comradesean/tlou-factions-server),
using PS4 ports 7420, 7412, 7413 and 7414. Install its checkout once from the repository root:

```sh
git clone https://github.com/comradesean/tlou-factions-server.git analysis/tlou-factions-server-reference
```

Override its location with `--reference-repo`. Tested upstream revision:
`0204949d764f6abd63f76918e6940f332f01d373`. Each test session snapshots the four scripts and
their libraries unchanged, records revision/file hashes in `backend-source.json`, creates
isolated database/log directories, and runs them as owned child processes. A socket adapter
restricts binding to **127.0.0.1** and records actual successful sends and receives. Upstream
startup text still says 0.0.0.0; the adapter prints the actual loopback binding separately.
The backend replies to the ticket frame with the upstream encrypted 16-zero-byte plaintext
response (36 wire bytes). A live PS4 test proceeded through the session-manager hello
and P2P socket setup after this reply; this does not establish full backend compatibility. Other backend
handlers are available immediately, so a successful handshake can continue to matchmaking
and sibling services in the same test. HTTP content remains provided by the existing local
runtime fixtures; the upstream HTTP gateway is not started. Backend databases are per-session.

The launcher also prepares the official PS4 `build/ps4/main/pak32/level-1.psarc.crypt`
download, requested after socket setup. `tools/tlou_factions_downloads.py` fetches only
that fixed public asset over verified HTTPS, caches it in `analysis/factions-downloads`,
checks its HMAC using the user's update executable, and stages it under each session's
HTTP root. The observed file is 5,853,184 bytes with 47 PS4 package entries. Its SHA-256
and archive listing are recorded in `http/official-downloads.json`. The initial fetch
requires internet; subsequent runs use the validated local cache. Missing this file
produced the generic "disconnected from the game servers" dialog in the live test.
This multiplayer patch does not establish that the full free-map DLC is installed.

The following live test loaded that patch, then failed during repeated HTTP reads of
`profiles/<synthetic-account-id>/profile.21`. The launcher now also caches and verifies
the official PS4 `text1/2.networking.crypt`, supplies an encrypted empty userdata
configuration, and stages an empty HTTP 200 profile response for the isolated test
account. A live PS4 test accepted this new-player setup and entered the Factions menu.
Campaign telemetry is disabled in the local campaign
configuration. Empty HTTP responses signal readiness until EOF is read. These fixtures
do not implement profile upload/persistence; existing profile files are not overwritten.

Live milestone (2026-11-15): the user entered Factions, searched for a public match,
cancelled the search, and played a solo private match on The Dam. The corresponding
session-manager trace records repeated `0x135` searches with `0x136` empty room-list
replies, room creation, party data and room-flag exchanges. This demonstrates useful
PS3 backend compatibility through solo match setup. A second player's join and actual
P2P gameplay synchronization remain unverified. Profile persistence also remains unimplemented. Local captures
for this milestone are under session `1794762398611166700` (gitignored).

`Factions Two Players.cmd` now launches two clients at 1280x720 with identities
`Factions1` / `Factions2`, loopback IPs `127.0.0.2` / `127.0.0.3`, and one shared
reference backend. Saves, prepared images, logs, shader caches and input-control
files are separate under `analysis/factions-two-player/<session>`. No game archives
are duplicated. Close either game to stop the whole owned session; its default limit
is 30 minutes. Start Factions > Supply Raid on both clients for the first join test;
private invitations/friend discovery are not implemented. Keyboard/mouse uses the
focused window. Two controllers have not been assigned independently.
For this launcher only, the generated net configuration lowers the PS4 playlist
start minimum from six to two, retaining eight-slot capacity and team sizes. The
eleven-record PS4 layout and expected values are checked before changing the nine
public playlist minimums; extracted game files and the single-client configuration
are untouched. The default time limit is printed explicitly at startup and timeout
is identified in the exit message.

This launcher explicitly enables a **plaintext loopback test transport**, not Sony
P2P encryption or PS3/RPCN wire compatibility. `GOW3_LOCAL_PEER_SELF` and
`GOW3_LOCAL_PEER_REMOTE` hold `name@127.0.0.x`; a per-run 16-byte hex
`GOW3_LOCAL_PEER_TOKEN` separates sessions. All three must validate, and only the
configured loopback peer is accepted. The token is not protection against local
processes. Stored console crypto/signature flags are not implemented by this adapter.
Guest physical/virtual ports map to native UDP ports `physical + virtual - 1`,
with a bounded virtual-port range 1–1024. Framing carries destination/source virtual
ports and supports binary payloads, truncation, peek, empty datagrams and epoll.

Signaling uses UDP port 49000 per loopback IP. Activate creates a pending connection;
an actual peer ACK makes it active. A native worker pumps packets even while the
game loads a map; `sceNpCheckCallback` delivers queued callbacks on the calling
guest thread outside the signaling mutex. Connection status,
peer NP ID/address, lookup, deactivation and a five-second peer-loss timeout are
implemented for one configured peer per context. No LAN/NAT traversal is attempted.
Active connections also expose the average of the last eight measured ACK round-trip
times in microseconds (info code 1), and zero for unmeasured bandwidth (code 2,
matching shadPS4's convention). Each probe has a distinct sequence; stale and duplicate
ACKs do not contribute samples. Both queries write exactly four native-endian bytes
and preserve output while the peer is pending or inactive.
The reference adapter also frames lobby TCP records so split/coalesced sends reach
upstream as separate complete messages. Unknown opcodes stop that connection and
remain visible in its raw capture instead of silently dropping bytes.

Validation: two native processes exchanged datagrams, rejected wrong token/virtual
port packets, established mutual signaling and detected a killed peer. A two-member
reference-server test verifies identity, per-client handles and opaque 40-byte PS4
cards, including fragmented room-create/join messages. The two-game lobby and gameplay
test has reached real peer signaling and RoomJoin with both names in the lobby.
Capture `1794764391465148900` showed the missing RTT/bandwidth queries; after that
fix, `1794764982472239200` joined successfully at 18:52:08. The host disconnected
at 18:52:34 because the adapter lacked framing for the 144-byte `0x143` room-data
update. The adapter now forwards it to the existing reference handler; regression
tests verify the `0x144` acknowledgement and a subsequent request on that same
connection. The schema audit also corrected `0x13e` to 16 bytes and `0x142` to a
16-byte header plus two bytes per entry. Subsequent two-instance playtesting on
the development PC reached synchronized gameplay, including a reported execution.
Capture `1794765350768101400` reached map voting, loadout selection and host spawn,
then both peers received signaling timeout `0x80552710` during loading (including
a 6.1-second frame stall). Moving transport to the worker removes its dependency
on guest callback frequency. TerminateConnection now releases the peer instead of
queuing DEAD again from the game's DEAD handler, which previously caused thousands
of repeated termination calls and prevented recovery. Two-process tests cover a
seven-second callback pause, fresh reconnection, actual peer loss, reentrant cleanup,
callback thread identity and worker shutdown/reinitialization. The subsequent
two-instance retest survived loading and reached gameplay; an inactivity kick was
also observed during idle testing.
The two-window boot check on the development PC (32 GB RAM, RTX 3080) reached
the menu in both clients concurrently at about 60 FPS at 720p, approximately
4.7 GB private RAM per client. Match performance has not yet been measured.

Close the game after the result; the default 15-minute limit also stops it. All four server
processes are terminated and reaped on exit or startup failure, and an exited server stops
the test. Reference connections use upstream timeouts rather than the old capture's 30-second
limit. Runtime logs, `backend-*.log`, `protocol-*.log`, `connections-*.jsonl`, `client-*.bin`
(complete client streams), `server-*.bin` (actual transmitted bytes), `after-hello-*.bin`
(ticket-port bytes following the hello), and `traffic.pcapng` are saved under
`analysis/factions-captures/<session>`. The unchanged upstream sources and extra logs live
in that session's `backend/` folder.

`--check` replays the captured PS4 frame, verifies the encrypted reply's authentication tag,
checks the session-manager hello, location reply, voice listener, and both-direction recording
without game files. `--hello-only` restores the earlier hello acknowledgement/capture mode;
`--passive` disables all replies. Those older modes retain the 30-second/1 MiB connection
limits. Run `python -m unittest discover -s tools -p "test_tlou*.py" -v` from the repository
root for stream handling, reference integration, loopback binding, and child cleanup tests.
None of the local captures, game data, or reference checkout belongs in a contribution.

The capture launcher reads update 1.11's `player-inventory.bin` to identify the free-map
requirement: DC entry `0x835e1915` requires inventory bit 7, whose label in `0xd2a75673`
is `THELASTOFUSDLC04` (also multiplayer entitlement 85 in `net.bin`). The old example
`THELASTOFUSDLC01` does not satisfy that gate. `tools/tlou_factions_content.py` checks the
archive manifests and loose files for the `coop-sewer-camp` and `coop-hun-plaza` level
packages and writes `content.json` into the capture folder. In the tested CUSA00552 base
plus 1.11 update, all four checked level package entries are absent; settings/audio alone
are not playable maps. This launcher explicitly simulates the required unlock key only
for network research. It neither installs those maps nor makes them playable, and does
not change the game's entitlement-check instructions or the normal launcher's profile.

The experimental two-PC LAN helper and portable server are documented in
[server/README.md](../server/README.md). `Factions Multiplayer.exe` accepts a server
URL, invitation and player slot; authenticated gateway tunnels carry the reference
backend TCP streams while the opt-in `GOW3_LOCAL_PEER_LAN=1` transport allows RFC1918
peer addresses. A physical two-machine match is still pending. The native gateway,
container startup/tunnel, packaged launcher/runtime loading and local two-process
transport tests have been exercised. Cross-interface UDP between this Windows
host's Ethernet and WSL addresses timed out even in a plain Python socket probe;
that does not validate LAN connectivity or establish a runtime defect.

Remaining work: Internet-compatible P2P transport/protection, listen/accept, socket options beyond those listed above,
reverse/asynchronous DNS, POSIX socket exports other than setsockopt/getsockopt, and the
production ticket/authentication protocol.
Unsupported transport operations report errors rather than successful transfers. DNS timeout
and retry arguments are validated but timing/retries currently follow the host resolver.
Blocking connect has no guest-configurable timeout yet. `GOW3_NET_ENABLE` is independent of the
simulated PSN sign-in; it does not imply authentication or working matchmaking.

ABI references: [OpenOrbis Net.h](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/blob/master/include/orbis/Net.h),
[OpenOrbis address types](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/blob/master/include/orbis/_types/net.h),
and shadPS4's [network constants](https://github.com/shadps4-emu/shadPS4/blob/main/src/core/libraries/net/net_types.h)
and [error codes](https://github.com/shadps4-emu/shadPS4/blob/main/src/core/libraries/net/net_error.h).
