# Client changes relative to Raven v0.2.4

On 2026-12-29 beta 9 makes the game's own friends menu work: who is playing, invitations and parties, through files between the game and the launcher's helper. On 2026-12-30 a host in a public match waits for up to 30 instead of 17 unconfirmed packets before the match ends, and the log says why the game left a match. On 2027-01-01 the helper goes on saving after an answer of the server got lost, the in-game overlay shows the loss of the last 30 seconds, a party guest no longer follows old rooms of the leader, and a round also starts when somebody in the room has no player yet. The third-party dependency sources are unchanged.

On 2026-12-29 beta 8 takes settings and campaign saves over from an earlier client folder, says when the host left and before the inactivity limit ends a match and carries over three fixes from Raven upstream (lost window surface, switchable graphics layer, missing playgo-chunk.dat). The third-party dependency sources are unchanged.

On 2026-12-28 beta 7 shortens the way out of Factions, scales the depth of field blur with the resolution, counts mouse look as input for the inactivity timer and translates the main launcher page. The third-party dependency sources are unchanged.

On 2026-12-28 beta 6 shortens loading times, reduces input delay at a fixed frame rate, improves window resizing and removes a legacy analytics request. The third-party dependency sources are unchanged.

On 2026-12-27 beta 5 makes multiplayer faster and steadier, adds experimental FSR 3 and TAA, keeps characters sharp in fast camera turns with motion blur off, fixes rare crashes when entering Factions and while a map loads, checks at the start that the game was loaded correctly and corrects launcher translations. The third-party dependency sources are unchanged.

On 2026-12-26 beta 4 adds in-game voice with an opt-in microphone using the bundled Opus library, orders connection events and corrects timing errors in the game runtime. It updates setup, launcher layout, Linux drive checks and Russian booster names. The third-party dependency sources are unchanged.

Stragglers Online adds the Factions client, networking and signaling, profile bridge, multiplayer launcher and setup, managed-launch behavior, local diagnostics, localization and native in-game overlay. The service runs separately.

On 2026-12-23 this snapshot added game and update checks, RecompLauncher inputs and Discord status handling, a setup video, multiplayer onboarding, opt-in launcher version reporting and local disconnect diagnostics. Native runtime and dependency sources are unchanged from 0.6.6-beta.2.

On 2026-12-25 this snapshot added the NVIDIA frame delivery option, the nested read lock fix and test, the Factions trophy panel and sharing controls, account ID handling and updated installation notes. The standalone packaging entry point is now tools/build_client_067.py. Beta 2 adds package extraction during Easy Setup, a memory fallback for large packages and window close buttons. The Orbis changes are in tools/patches/orbis-large-pkg.patch. The upstream dependency sources are unchanged.

The following dates are from the recorded development changes. The source packaging adaptation on 2026-12-22 adds a standalone build path, extracts the starter and version routines from historical builders, replaces the old binary input and separates game-dependent acceptance tests. Native submodule patches and attribution are described in NATIVE-BUILD.md.

| Client file | Dates |
|---|---|
| gow3_pc/build.sh | 2026-11-16, 2026-11-17, 2026-12-26 |
| gow3_pc/gpu/CMakeLists.txt | 2026-11-16, 2026-11-17, 2026-12-25, 2026-12-26, 2026-12-27, 2026-12-28, 2026-12-29, 2026-12-30 |
| gow3_pc/gpu/shadps4/video_core/renderer_vulkan/vk_instance.cpp | 2026-11-16 |
| gow3_pc/gpu/shim/gow3_overlay.cpp | 2026-12-19, 2026-12-20, 2026-12-27, 2026-12-29, 2027-01-01 |
| gow3_pc/gpu/shim/stragglers_overlay.h | 2026-12-19, 2026-12-20, 2027-01-01 |
| gow3_pc/src/local_peer.h | 2026-11-16 |
| gow3_pc/src/runtime.c | 2026-11-16, 2026-12-26 |
| gow3_pc/src/runtime.h | 2026-11-16, 2026-11-17, 2026-12-26 |
| gow3_pc/src/runtime_file.c | 2026-11-17, 2026-12-28 |
| gow3_pc/src/runtime_http.c | 2026-11-16 |
| gow3_pc/src/runtime_net.c | 2026-11-16, 2026-11-17, 2026-12-28, 2026-12-29 |
| gow3_pc/src/runtime_nettrace.c | 2026-11-16, 2026-11-17 |
| gow3_pc/src/runtime_services.c | 2026-11-16, 2026-11-17, 2026-12-26, 2026-12-29, 2027-01-01 |
| gow3_pc/tests/dynamic_peer_fixture.h | 2026-11-16 |
| gow3_pc/tests/test_gpu_runtime_stubs.cpp | 2026-11-16 |
| gow3_pc/tests/test_http.c | 2026-11-16 |
| gow3_pc/tests/test_net.c | 2026-11-16, 2026-12-28 |
| gow3_pc/tests/test_net_file_close.c | 2026-11-17 |
| gow3_pc/tests/test_pipeline_binary_initialization.cpp | 2026-11-16 |
| gow3_pc/tests/test_services.c | 2026-11-16, 2026-11-17, 2026-12-26, 2026-12-29, 2027-01-01 |
| launcher/README-community.txt | 2026-11-16, 2026-11-18, 2026-11-20, 2026-11-22, 2026-12-19, 2026-12-20, 2026-12-21, 2026-12-23, 2026-12-25, 2026-12-28, 2026-12-29, 2027-01-01 |
| launcher/RELEASE-NOTES.txt | 2026-11-17, 2026-11-18, 2026-11-20, 2026-11-21, 2026-11-22, 2026-12-15, 2026-12-19, 2026-12-20, 2026-12-21, 2026-12-23, 2026-12-25, 2026-12-26, 2026-12-27, 2026-12-28, 2026-12-29, 2026-12-30, 2027-01-01 |
| launcher/branding/stragglers-64.png | 2026-11-17 |
| launcher/branding/stragglers.ico | 2026-11-17 |
| launcher/factions_health_panel.py | 2026-11-16, 2026-11-17, 2026-11-18, 2026-11-22, 2026-12-20, 2026-12-21, 2026-12-26 |
| launcher/factions_launcher.pyw | 2026-11-16, 2026-11-17, 2026-11-18, 2026-11-20, 2026-11-21, 2026-11-22, 2026-12-15, 2026-12-19, 2026-12-20, 2026-12-21, 2026-12-23, 2026-12-25, 2026-12-26, 2026-12-27, 2026-12-28, 2026-12-29, 2027-01-01 |
| launcher/factions_overlay.py | 2026-12-19, 2026-12-20, 2027-01-01 |
| launcher/factions_presence_panel.py | 2026-12-15, 2026-12-20, 2026-12-21, 2026-12-23 |
| launcher/factions_support_panel.py | 2026-11-20, 2026-11-22, 2026-12-20 |
| launcher/factions_telemetry_panel.py | 2026-11-16, 2026-12-19, 2026-12-20, 2027-01-01 |
| launcher/locales/diagnostics.json | 2026-12-20, 2026-12-21, 2026-12-23, 2026-12-25, 2026-12-26, 2026-12-27 |
| launcher/locales/multiplayer.json | 2026-12-20, 2026-12-21, 2026-12-23, 2026-12-25, 2026-12-26, 2026-12-27, 2026-12-28, 2026-12-29 |
| launcher/locales/panels.json | 2026-12-20, 2026-12-21, 2026-12-25, 2026-12-27, 2027-01-01 |
| launcher/locales/signin.json | 2026-12-20, 2026-12-21, 2026-12-23, 2026-12-25, 2026-12-27, 2026-12-29 |
| launcher/locales/updates.json | 2026-12-20, 2026-12-21, 2026-12-23, 2026-12-25, 2026-12-27 |
| launcher/pkg_installer.py | 2026-11-16, 2026-12-20, 2026-12-21, 2026-12-23 |
| launcher/recomplauncher.json | 2026-12-20, 2026-12-21, 2026-12-23, 2026-12-25, 2026-12-26 |
| launcher/stragglers_i18n.py | 2026-12-20, 2026-12-25, 2026-12-26, 2026-12-29, 2027-01-01 |
| launcher/stragglers_ui.py | 2026-11-17, 2026-11-18, 2026-11-22, 2026-12-20, 2026-12-21, 2026-12-23, 2026-12-25, 2026-12-26, 2026-12-27, 2026-12-28 |
| launcher/tlou-launcher.c | 2026-11-16, 2026-12-20 |
| launcher/tlou-starter.rc | 2026-11-16, 2026-11-17, 2026-11-18 |
| launcher/tlou_launcher.pyw | 2026-11-16, 2026-11-17, 2026-11-18, 2026-11-20, 2026-11-22, 2026-12-20, 2026-12-21, 2026-12-23, 2026-12-25, 2026-12-26, 2026-12-27, 2026-12-28, 2026-12-29 |
| tools/build_client_064.py | 2026-12-15, 2026-12-19, 2026-12-21, 2026-12-22, 2026-12-23, 2026-12-25, 2026-12-26, 2026-12-27, 2026-12-28, 2026-12-29, 2027-01-01 |
| tools/build_client_067.py | 2026-12-20, 2026-12-21, 2026-12-22, 2026-12-23, 2026-12-25, 2026-12-26, 2026-12-27, 2026-12-28, 2026-12-29, 2027-01-01 |
| tools/build_pkg_extractor.py | 2026-11-16, 2026-12-25 |
| tools/client_inventory.py | 2026-12-20, 2026-12-25, 2026-12-26, 2026-12-27, 2026-12-29, 2027-01-01 |
| tools/factions_bridge.py | 2026-12-20, 2026-12-23 |
| tools/factions_client.py | 2026-11-16, 2026-11-17, 2026-11-18, 2026-11-20, 2026-11-22, 2026-12-20, 2026-12-21, 2026-12-23, 2026-12-26, 2026-12-27, 2026-12-28, 2026-12-29 |
| tools/factions_client_firewall.ps1 | 2026-12-20 |
| tools/factions_client_log.py | 2026-11-21 |
| tools/factions_client_login.py | 2026-11-16 |
| tools/factions_client_profile.py | 2026-12-20 |
| tools/factions_client_settings.py | 2026-11-16, 2026-11-20, 2026-11-22, 2026-12-20, 2026-12-21, 2026-12-23, 2026-12-25 |
| tools/factions_community_presence.py | 2026-12-15, 2026-12-20, 2026-12-21, 2026-12-23 |
| tools/factions_dlc.py | 2026-11-22 |
| tools/factions_dlc_catalog.json | 2026-11-22 |
| tools/factions_health.py | 2026-11-16, 2026-11-18, 2026-12-20, 2026-12-21 |
| tools/factions_instance.py | 2026-11-17, 2026-11-18, 2026-12-20 |
| tools/factions_perf_trace.py | 2026-11-22 |
| tools/factions_presence.py | 2026-11-18 |
| tools/factions_profile_bridge.py | 2026-11-16, 2026-12-20, 2026-12-25, 2027-01-01 |
| tools/factions_relay_client.py | 2026-12-20 |
| tools/factions_storage.py | 2026-11-22, 2026-12-15, 2026-12-23, 2026-12-26 |
| tools/factions_support.py | 2026-11-20, 2026-11-21, 2026-11-22, 2026-12-20 |
| tools/factions_telemetry.py | 2026-11-16 |
| tools/factions_vpn.py | 2026-11-18 |
| tools/linux/README.md | 2026-12-15, 2026-12-26 |
| tools/linux/Stragglers-Proton.sh | 2026-12-15 |
| tools/package_check.py | 2026-11-16, 2026-11-17, 2026-11-18, 2026-12-20 |
| tools/package_factions.py | 2026-11-16, 2026-11-17, 2026-11-18, 2026-12-19, 2026-12-21, 2026-12-22 |
| tools/pkg_install.py | 2026-11-16, 2026-12-21, 2026-12-25 |
| tools/probe_tlou.py | 2026-11-16, 2026-11-18, 2026-11-22, 2026-12-20, 2026-12-21, 2026-12-26, 2026-12-27, 2026-12-28, 2026-12-29 |
| tools/run_game.py | 2026-12-20, 2026-12-27 |
| tools/stragglers_paths.py | 2026-12-20 |
| tools/tlou_factions_content.py | 2026-11-16 |
| tools/tlou_factions_downloads.py | 2026-11-16, 2026-12-15, 2026-12-20 |
| tools/tlou_factions_run.py | 2026-12-20 |
| tools/tlou_net_config.py | 2026-11-16, 2026-11-20, 2026-11-22, 2026-12-15, 2026-12-20, 2026-12-21 |
| server/client-release.json | 2026-12-23, 2026-12-25, 2026-12-26, 2026-12-27, 2026-12-28, 2026-12-29, 2027-01-01 |
| launcher/branding/trophies.png | 2026-12-25 |
| launcher/factions_trophy_panel.py | 2026-12-25 |
| launcher/locales/trophies.json | 2026-12-25, 2026-12-27 |
| tools/factions_trophies.py | 2026-12-25 |
| tools/factions_trophy_sync.py | 2026-12-25 |
| gow3_pc/gpu/shadps4/video_core/renderer_vulkan/vk_rasterizer.cpp | 2026-12-25, 2026-12-27, 2026-12-28 |
| gow3_pc/gpu/shadps4/video_core/renderer_vulkan/vk_rasterizer.h | 2026-12-25, 2026-12-27 |
| gow3_pc/src/runtime_rwlock.c | 2026-12-25 |
| gow3_pc/tests/test_rwlock_nested.c | 2026-12-25 |
| tools/pkg_setup.py | 2026-12-25, 2026-12-26 |
| tools/patches/orbis-large-pkg.patch | 2026-12-25 |
| launcher/factions_voice_panel.py | 2026-12-26 |
| launcher/factions_welcome.py | 2026-12-26 |
| launcher/locales/voice.json | 2026-12-26, 2026-12-27 |
| launcher/locales/welcome.json | 2026-12-26, 2026-12-27 |
| tools/factions_voice.py | 2026-12-26 |
| gow3_pc/packaging/windows/README.md | 2026-12-26 |
| gow3_pc/shell.nix | 2026-12-26 |
| gow3_pc/src/probe.c | 2026-12-26, 2026-12-27, 2026-12-28, 2026-12-29, 2026-12-30, 2027-01-01 |
| gow3_pc/src/runtime_jobs.c | 2026-12-26 |
| gow3_pc/src/runtime_jobs.h | 2026-12-26 |
| gow3_pc/src/runtime_races.c | 2026-12-26 |
| gow3_pc/src/runtime_races.h | 2026-12-26 |
| gow3_pc/src/runtime_voice.c | 2026-12-26 |
| gow3_pc/src/voice_codec.h | 2026-12-26 |
| gow3_pc/src/voice_opus.c | 2026-12-26 |
| gow3_pc/tests/no_windows.h | 2026-12-26 |
| gow3_pc/tests/test_jobs.c | 2026-12-26 |
| gow3_pc/tests/test_races.c | 2026-12-26 |
| gow3_pc/tests/test_voice.c | 2026-12-26 |
| tools/upscaler_choice.py | 2026-12-27 |
| gow3_pc/README.md | 2026-12-27 |
| gow3_pc/gpu/shadps4/video_core/buffer_cache/buffer_cache.cpp | 2026-12-27 |
| gow3_pc/gpu/shadps4/video_core/buffer_cache/buffer_cache.h | 2026-12-27 |
| gow3_pc/gpu/shadps4/video_core/host_shaders/camera_motion.comp | 2026-12-27 |
| gow3_pc/gpu/shadps4/video_core/host_shaders/taa_sharpen.comp | 2026-12-27 |
| gow3_pc/gpu/shadps4/video_core/host_shaders/ui_to_display.comp | 2026-12-27 |
| gow3_pc/gpu/shadps4/video_core/renderer_vulkan/finished_picture.h | 2026-12-27 |
| gow3_pc/gpu/shadps4/video_core/renderer_vulkan/vk_camera_motion.cpp | 2026-12-27 |
| gow3_pc/gpu/shadps4/video_core/renderer_vulkan/vk_camera_motion.h | 2026-12-27 |
| gow3_pc/gpu/shadps4/video_core/renderer_vulkan/vk_constant_ring.h | 2026-12-27 |
| gow3_pc/gpu/shadps4/video_core/renderer_vulkan/vk_presenter.cpp | 2026-12-27, 2026-12-28 |
| gow3_pc/gpu/shadps4/video_core/renderer_vulkan/vk_shader_util.cpp | 2026-12-27 |
| gow3_pc/gpu/shadps4/video_core/renderer_vulkan/vk_temporal_upscaler.cpp | 2026-12-27 |
| gow3_pc/gpu/shadps4/video_core/renderer_vulkan/vk_temporal_upscaler.h | 2026-12-27 |
| gow3_pc/gpu/shadps4/video_core/renderer_vulkan/whole_movement.h | 2026-12-27 |
| gow3_pc/gpu/shadps4/video_core/texture_cache/texture_cache.cpp | 2026-12-27, 2026-12-28 |
| gow3_pc/gpu/shim/gow3_settings.cpp | 2026-12-27 |
| gow3_pc/gpu/shim/gow3_settings.h | 2026-12-27 |
| gow3_pc/scripts/red_zone_table.py | 2026-12-27 |
| gow3_pc/src/red_zone.c | 2026-12-27 |
| gow3_pc/src/red_zone.h | 2026-12-27 |
| gow3_pc/tests/test_finished_picture.cpp | 2026-12-27 |
| gow3_pc/tests/test_red_zone_check.c | 2026-12-27 |
| gow3_pc/tests/test_upscaler_fallback.cpp | 2026-12-27 |
| gow3_pc/tests/test_whole_movement.cpp | 2026-12-27 |
| gow3_pc/gpu/shadps4/core/libraries/videoout/driver.cpp | 2026-12-28 |
| gow3_pc/gpu/shadps4/core/libraries/videoout/driver.h | 2026-12-28 |
| gow3_pc/gpu/shadps4/video_core/renderer_vulkan/vk_presenter.h | 2026-12-28 |
| gow3_pc/gpu/shadps4/video_core/renderer_vulkan/vk_swapchain.cpp | 2026-12-28, 2026-12-29 |
| gow3_pc/gpu/shadps4/video_core/renderer_vulkan/vk_swapchain.h | 2026-12-28, 2026-12-29 |
| gow3_pc/gpu/shim/gow3_late_results.h | 2026-12-28 |
| gow3_pc/gpu/shim/gow3_loading.cpp | 2026-12-28 |
| gow3_pc/gpu/shim/gow3_loading.h | 2026-12-28 |
| gow3_pc/tests/test_file_mods.c | 2026-12-28 |
| gow3_pc/tests/test_late_results.cpp | 2026-12-28 |
| gow3_pc/tests/test_loading.cpp | 2026-12-28 |
| gow3_pc/src/runtime_mouse_idle.h | 2026-12-28 |
| gow3_pc/src/runtime_mouselook.c | 2026-12-28, 2026-12-29, 2027-01-01 |
| gow3_pc/tests/test_mouse_idle.c | 2026-12-28 |
| launcher/carry_over_window.py | 2026-12-29 |
| launcher/locales/carryover.json | 2026-12-29 |
| tools/carry_over.py | 2026-12-29 |
| gow3_pc/gpu/gow3gpu.h | 2026-12-29, 2027-01-01 |
| gow3_pc/gpu/shadps4/video_core/renderer_vulkan/vk_platform.cpp | 2026-12-29 |
| gow3_pc/gpu/shim/gow3_overlay.h | 2026-12-29, 2027-01-01 |
| gow3_pc/gpu/shim/gow3gpu.cpp | 2026-12-29, 2027-01-01 |
| gow3_pc/src/runtime_match_notes.c | 2026-12-29, 2026-12-30 |
| gow3_pc/src/runtime_match_notes.h | 2026-12-29, 2027-01-01 |
| gow3_pc/tests/test_match_notes.c | 2026-12-29 |
| launcher/factions_party_panel.py | 2026-12-29 |
| launcher/locales/party.json | 2026-12-29 |
| tools/factions_party.py | 2026-12-29 |
| gow3_pc/gpu/shim/gow3_prompts.cpp | 2026-12-29 |
| gow3_pc/gpu/shim/gow3_prompts.h | 2026-12-29 |
| gow3_pc/src/runtime_friends.c | 2026-12-29 |
| gow3_pc/src/runtime_friends.h | 2026-12-29 |
| gow3_pc/src/runtime_host_patience.c | 2026-12-30 |
| gow3_pc/src/runtime_host_patience.h | 2026-12-30 |
| gow3_pc/src/runtime_pad.c | 2026-12-29 |
| gow3_pc/src/runtime_party.c | 2026-12-29, 2027-01-01 |
| gow3_pc/src/runtime_why_left.c | 2026-12-30 |
| gow3_pc/src/runtime_why_left.h | 2026-12-30 |
| gow3_pc/tests/test_friends.c | 2026-12-29 |
| gow3_pc/tests/test_friends_pad.c | 2026-12-29 |
| gow3_pc/tests/test_party.c | 2026-12-29, 2027-01-01 |
| gow3_pc/tests/test_why_left.c | 2026-12-30 |
