// SPDX-License-Identifier: GPL-2.0-or-later
// gow3: temporal upscaling of the HDR scene color (docs/upscaler.md). Off for God of War III
// until its scene color, depth and camera constants are found (run.py). GOW3_UPSCALER=fsr3
// runs FSR 3.1 (FireBurn/FSR-Vulkan, native Vulkan) on the scene color right before the
// post-processing combine pass, with the scene depth and camera motion vectors, and writes the
// result back so the game's own post, tonemap and UI continue unchanged (Native AA preset).
//
// Guest targets stay at 1920x1080. Host scene targets use output/preset dimensions,
// resized at frame boundaries. At 1080p HDR reconstruction precedes post; other outputs
// reconstruct tonemapped scene proxies before output-size UI/display composition.
// GOW3_RENDER_RES retains the older startup-patched guest-resolution path.

#pragma once

#include <array>
#include <chrono>
#include <memory>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "common/types.h"
#include "video_core/renderer_vulkan/finished_picture.h"
#include "video_core/renderer_vulkan/host_passes/fsr_pass.h"
#include "video_core/renderer_vulkan/vk_common.h"
#include "video_core/renderer_vulkan/vk_dlss.h"
#include "video_core/renderer_vulkan/vk_fsr4.h"
#include "video_core/texture_cache/image.h"

struct FfxVkPortableUpscaleContext;

namespace VideoCore {
class TextureCache;
}

namespace Vulkan {

class Instance;
class Scheduler;
class Runtime;
class CameraMotion;
class SceneTargets;

class TemporalUpscaler {
public:
    TemporalUpscaler(const Instance& instance, Scheduler& scheduler,
                     VideoCore::TextureCache& texture_cache, Runtime& runtime,
                     CameraMotion& camera_motion, SceneTargets& scene_targets);
    ~TemporalUpscaler();

    [[nodiscard]] bool Enabled() const noexcept {
        return enabled;
    }

    /// A draw into a full-size RGBA16F target with the scene depth: the scene color.
    void OnSceneColor(VideoCore::ImageId color);

    /// A blended (transparent) draw into the scene color that is not a full-screen pass: the
    /// first one of a frame snapshots the opaque scene for the reactive mask.
    void OnBlendedSceneDraw();

    /// A full-screen pass into the scene color: after a snapshot, the reactive mask is taken
    /// before it (the fog composite rewrites every pixel).
    void OnSceneComposite();

    /// Before a compute dispatch: the post-processing combine shader triggers the upscale.
    void OnDispatch(u64 cs_hash);

    /// Start of a frame in the command stream (display pass).
    bool OnFrameStart();
    /// Stragglers: at a reduced size, a frame without the game's tonemap (loading, movies): the
    /// next upscaled one must not blend with the scene before it.
    void OnSkippedFrame() noexcept {
        reset = true;
        composite_address = 0;
        // Its last frame may have ended without its last pass. The images can be freed now and their
        // numbers used again: a draw into such a new image must not go into ui_image.
        ui_phase = false;
        finished.NextFrame();
        ui_color = {};
    }
    bool RasterScaling() const;
    /// gow3: LOD bias for scene materials, log2(render / output) while a reduced scene is
    /// upscaled (0 at native size, for TAA and without an upscaler).
    [[nodiscard]] float SceneMipBias() const;
    /// gow3: an image of the game's render size (the scene's targets, which the game may align).
    [[nodiscard]] bool RenderSizeTarget(u32 w, u32 h) const {
        return RenderTarget(w, h);
    }
    /// gow3: the state RedirectColor/RedirectDepth/RasterScaling depend on, for memoizing a
    /// draw's render state (Rasterizer::BeginRendering).
    [[nodiscard]] u64 RedirectState() const noexcept {
        return u64(ui_phase) | u64(display_redirect) << 1 | u64(done_this_frame) << 2 |
               u64(ui_color.index) << 8 | u64(ui_depth.index) << 36;
    }


    /// This frame's sub-pixel jitter in pixels (screen x right, y down); zero when off and after
    /// the upscale (post and UI are not jittered).
    [[nodiscard]] std::array<float, 2> Jitter() const noexcept {
        return done_this_frame ? std::array<float, 2>{} : jitter;
    }

    // Scaled presets.

    /// After identifying this draw's targets, before drawing any UI pixels. Menus use
    /// spatial background copy and native UI, without needing scene depth or FSR history.
    void OnDraw(u64 vs_hash, VideoCore::ImageId color, VideoCore::ImageId depth,
                bool native_viewport);

    /// A pass's first color target: the last render-size RGBA8 target before the UI is the
    /// game's finished frame.
    void OnColorTarget(VideoCore::ImageId color);

    struct Target {
        vk::ImageView view;
        vk::ImageLayout layout;
        u32 width, height;
        bool native_ui = false;
    };
    /// Render target redirection (UI passes, display pass): false when not redirected.
    /// `view` is the game's view of the image: redirected views mirror its format (sRGB) and,
    /// for sampling, its channel swizzle.
    bool RedirectColor(VideoCore::ImageId color, const VideoCore::ImageViewInfo& view,
                       Target& target);
    bool RedirectDepth(VideoCore::ImageId depth, Target& target);
    /// A sampled image replaced by the upscaled frame (the display pass).
    bool RedirectSampled(VideoCore::ImageId image, const VideoCore::ImageViewInfo& info,
                         vk::ImageView& view, vk::ImageLayout& layout);
    /// Whether RedirectSampled would replace `image` (it may record a barrier then).
    [[nodiscard]] bool RedirectsSampled(VideoCore::ImageId image) const {
        // With GOW3_FRAME_PS nothing reads ui_image this way (WriteUiToDisplay does), and ui_color can
        // be a freed image whose number a movie's has now.
        return display_redirect && image == ui_color && finished.shaders.empty();
    }

    /// Presenter: the output-size display buffer standing in for the guest one at `address`.
    struct Display {
        vk::Image image;
        vk::Format format;
        u32 width, height;
    };
    bool DisplayOverride(VAddr address, Display& display);

    /// gow3: a game drawn below the output size (velocity mode, GOW3_RENDER_RES smaller than
    /// GOW3_OUTPUT_RES, GOW3_UI_COMPOSITE_PS). The game copies its finished frame back into the
    /// display buffer with that pixel shader and draws the HUD and menus over it. That copy is
    /// replaced by the upscale into a host display buffer of the output size; the HUD and menu
    /// draws after it go there at the output resolution. True: skip the guest's draw, and the
    /// next frame starts here (the rasterizer calls OnFrameStart).
    bool OnComposite(u64 ps_hash, VideoCore::ImageId color, u64 vs_hash);
    /// tlou: a compute shader wrote the finished frame (render size) straight into the display
    /// buffer `display` (GOW3_FRAME_CS, The Last of Us' tonemap): it is upscaled into the host
    /// display buffer of the output size, where the HUD draws after it go. The caller starts the
    /// next frame.
    /// Stragglers: that shader is FXAA over the finished picture, and the game draws its HUD and
    /// menus into its source before it. With GOW3_FRAME_PS the upscale runs before the first of
    /// those draws, and here the picture with them goes into the display buffer.
    /// `source`: what that shader read, if it is the picture. Else (a movie's shader) the display
    /// buffer itself is stretched.
    bool OnComputeComposite(VideoCore::ImageId display, std::span<const VideoCore::ImageId> sources);
    [[nodiscard]] bool CompositeFrames() const noexcept {
        return composite_frames;
    }

private:
    /// gow3: views of guest images the upscaler reads, kept across frames: FSR 4 registers
    /// images by view in a registry of eight (a new view per frame filled it at Native AA).
    vk::ImageView CachedView(const VideoCore::Image& image, vk::Format format,
                             vk::ImageAspectFlags aspect);
    struct ViewEntry {
        vk::Image image;
        u64 uid = 0;
        vk::Format format{};
        vk::ImageAspectFlags aspect{};
        vk::ImageView view;
        u64 last_use = 0;
    };
    std::array<ViewEntry, 6> view_cache{};
    u64 view_uses = 0;

    void Run();
    void RunScaled();
    void RunUiOnly(VideoCore::ImageId color, VideoCore::ImageId depth);
    void EnsureUiResources(u32 width, u32 height, vk::Format color, vk::Format depth);
    void PrepareUiDepth(VideoCore::ImageId depth);
    /// Render size below the scaled-preset output size (the resolution patch is on).
    [[nodiscard]] bool Scaled() const;
    /// A target of the patched render size: the game allocates it with aligned dimensions
    /// (a 1916x1078 scene in 1916x1080 targets).
    [[nodiscard]] bool RenderTarget(u32 w, u32 h) const {
        if (!scaled_session) return w == 1920 && h == 1080;
        return w >= render_width && h >= render_height && w < render_width + 8 &&
               h < render_height + 8;
    }
    /// The scene's size inside a `w` x `h` render target: the game's viewport.
    [[nodiscard]] std::array<u32, 2> SceneSize(u32 w, u32 h) const;
    // The scene color is drawn into a reduced SceneTargets proxy (live presets).
    [[nodiscard]] bool ReducedScene(const VideoCore::Image& color) const;
    /// Available and switched on (menu setting, toggle 1 << 24).
    [[nodiscard]] bool Active() const;
    [[nodiscard]] bool ReactiveOn() const;
    bool EnsureResources(u32 width, u32 height, u32 out_width, u32 out_height, bool hdr);
    void CreatePipelines();
    /// Records the reactive mask pass; false when there is no snapshot this frame.
    bool RecordReactive(vk::ImageView color_view);
    /// The scene's stencil for characters, null without GOW3_CHARACTER_STENCIL.
    vk::ImageView CharacterStencilView(const VideoCore::Image& depth, vk::Format format);
    /// FSR 4 is selected, possible in this session (not GOW3_RENDER_RES) and has not failed.
    [[nodiscard]] bool UseFsr4() const;
    /// gow3: DLSS selected and the bridge is ready (NVIDIA RTX, gow3_dlss.dll).
    [[nodiscard]] bool UseDlss() const;
    /// Records DLSS into `cmdbuf` (output in General). `hdr`: linear scene color input.
    bool RecordDlss(vk::CommandBuffer cmdbuf, const Dlss::Resource& color,
                    const Dlss::Resource& depth, u32 w, u32 h, u32 ow, u32 oh, float frame_ms,
                    bool hdr);
    /// Records FSR 4 into output_image; on a permanent failure FSR 3 takes over.
    bool RecordFsr4(vk::CommandBuffer cmdbuf, Fsr4Upscaler::Image color, Fsr4Upscaler::Image depth,
                    u32 w, u32 h, u32 ow, u32 oh, float frame_ms);
    void RecordTaa(vk::CommandBuffer cmdbuf, vk::ImageView color, vk::ImageView depth);
    /// Sharpness above 1 for FSR 3/4 (their RCAS stops at 1): one more RCAS pass over the target
    /// (output_image, or the 8-bit UI image with ldr) in General layout after the upscaler.
    void ExtraSharpen(vk::CommandBuffer cmdbuf, vk::Image target, bool ldr, u32 w, u32 h);

    const Instance& instance;
    Scheduler& scheduler;
    VideoCore::TextureCache& texture_cache;
    Runtime& runtime;
    CameraMotion& camera_motion;
    SceneTargets& scene_targets;
    /// Stragglers: GOW3_UPSCALER_STATS=1: every 5 s, how many frames the upscaler really ran in
    /// and at which sizes (tests: a chosen setting alone proves nothing).
    void ReportStats();
    struct Stats {
        u32 frames = 0, upscaled = 0, stretched = 0, lost_hud = 0, without_history = 0, ui_draws = 0;
        u32 scene_width = 0, scene_height = 0;   ///< the scene's size inside its targets
        u32 target_width = 0, target_height = 0; ///< those targets, as the game made them
        std::chrono::steady_clock::time_point since{};
    } stats;
    int applied_preset = -1;
    int applied_upscaler = -1;
    bool dispatched_last_frame = false;
    bool last_active = false, last_jitter = false;
    u32 unresolved_frames = 0; ///< frames in a row that an active upscaler did not run in


    bool enabled = false;
    bool failed = false;
    u64 trigger_hash = 0x9a9cf8a9;
    VideoCore::ImageId scene_color{};
    bool done_this_frame = false;
    u32 preset_file_frames = 0; ///< GOW3_PRESET_FILE polling
    int applied_output = -1;
    bool snapshot_taken = false;
    bool opaque_valid = false;
    bool mask_ready = false;
    std::array<float, 2> jitter{};
    u32 jitter_index = 0;
    bool reset = true;
    u64 frame_id = 0;
    std::chrono::steady_clock::time_point last_frame{};

    u32 width = 0, height = 0;             ///< render size
    u32 out_width = 0, out_height = 0;     ///< output size of the context
    bool context_hdr = true;
    u32 target_width = 1920, target_height = 1080; ///< output size of scaled presets
    u64 ui_trigger_vs = 0x34e8a281;
    VideoCore::ImageId ldr_target{};
    VideoCore::ImageId ui_color{}, ui_depth{};
    bool ui_phase = false;         ///< from the upscale to the next display pass
    bool display_redirect = false; ///< the display pass of an upscaled frame
    bool ui_read_barrier = false;
    VideoCore::UniqueImage ui_image;
    VideoCore::UniqueImage ui_depth_image;
    vk::UniqueImageView ui_view;
    vk::UniqueImageView ui_depth_view;
    bool depth_blit = false;
    bool scaled_session = false;
    u32 ui_width = 0, ui_height = 0;
    u32 render_width = 0, render_height = 0;
    vk::Format ui_format = vk::Format::eUndefined;
    vk::Format ui_depth_format = vk::Format::eUndefined;
    /// Views of the port's images in the formats/swizzles the game's views use.
    struct MirrorView {
        vk::Format format;
        vk::ComponentMapping mapping;
        vk::UniqueImageView view;
    };
    vk::ImageView Mirror(vk::Image image, std::vector<MirrorView>& views, vk::Format format,
                         vk::ComponentMapping mapping);
    std::vector<MirrorView> ui_views;
    struct DisplayImage {
        VideoCore::UniqueImage image;
        std::vector<MirrorView> views;
        vk::UniqueImageView storage_view; ///< for WriteUiToDisplay
        vk::Format format{};
        u32 width = 0, height = 0;
        bool valid = false;
        bool written = false; ///< holds a picture (its layout is General then)
    };
    VAddr composite_address = 0; ///< the display buffer of the frame upscaled last
    std::mutex display_mutex;
    std::unordered_map<VAddr, DisplayImage> displays;
    /// The host buffer for a display buffer at ui_width x ui_height (display_mutex held).
    DisplayImage& HostDisplay(VAddr address, vk::Format format);
    /// Upscales source (the finished frame at the render size) into ui_image; draws into source
    /// go to ui_image after it.
    void UpscaleToUi(VideoCore::ImageId source);
    /// Copies ui_image into the host display buffer for `address` (OnComposite's last step).
    bool CopyUiToDisplay(VAddr address, vk::Format format);
    /// The format storage writes reach ui_image through: 8-bit frames through an RGBA8 UNORM
    /// view (sRGB images cannot be storage), others (10-bit) in their own format.
    [[nodiscard]] vk::Format UiStorageFormat() const;
    u64 composite_ps = 0;
    u64 tonemap_ps = 0;               ///< the draw finishing the frame (GOW3_UI_TONEMAP_PS)
    VideoCore::ImageId tonemap_target{};
    bool tonemap_pending = false;     ///< the next draw upscales tonemap_target
    FinishedPicture finished;         ///< with GOW3_FRAME_PS: where the HUD begins
    u64 ui_color_uid = 0;             ///< image numbers are used again, these are not
    bool told_unlisted = false;
    std::vector<std::pair<u32, std::string_view>> told_draws; ///< named once each
    void TellFullScreenDraw(u64 ps_hash, VideoCore::ImageId color, std::string_view what);
    /// ui_image with the HUD into the host display buffer for `address`.
    bool WriteUiToDisplay(VAddr address, vk::Format format);
    /// A finished frame that is no 3D picture (a movie) from the guest's display buffer to the host's.
    bool StretchToDisplay(VideoCore::ImageId source);
    u32 format_mismatches = 0;        ///< in a row: then the HUD stays at the scene's size
    vk::Format upscaled_format{};     ///< what the history was made of
    vk::UniquePipeline taa_sharpen_r11_pipeline; ///< taa_sharpen_ldr for a B10G11R11 ui_image
    vk::UniquePipeline ui_to_display_pipeline;
    bool composite_frames = false;  ///< OnComposite replaces the frame's display copy
    bool composite_done = false;    ///< this frame's OnComposite ran: its UI draws follow
    HostPasses::FsrPass fsr1_pass;  ///< FSR 1 (EASU) at OnComposite without a temporal upscale
    bool fsr1_created = false;
    FfxVkPortableUpscaleContext* context = nullptr;
    bool resources_ready = false; ///< images below match width/height/out size
    bool resources_fsr4 = false;  ///< made for FSR 4 (no FSR 3 context)
    bool resources_taa = false;
    std::unique_ptr<Fsr4Upscaler> fsr4;
    bool fsr4_failed = false;
    bool dlss_failed = false;
    VideoCore::UniqueImage motion_image;
    VideoCore::UniqueImage output_image;
    vk::UniqueImageView motion_view;
    vk::UniqueImageView output_view;
    VideoCore::UniqueImage opaque_image;   ///< scene color before the blended draws
    VideoCore::UniqueImage reactive_image; ///< R8 reactive mask
    vk::UniqueImageView opaque_view;
    vk::UniqueImageView reactive_view;
    vk::UniqueDescriptorSetLayout reactive_desc_layout;
    vk::UniquePipelineLayout reactive_pipeline_layout;
    vk::UniquePipeline reactive_pipeline;
    vk::UniqueDescriptorSetLayout merge_desc_layout;
    vk::UniquePipelineLayout merge_pipeline_layout;
    vk::UniquePipeline merge_pipeline;
    std::array<VideoCore::UniqueImage, 2> taa_history;
    std::array<vk::UniqueImageView, 2> taa_history_views;
    u32 taa_next = 0;
    vk::UniqueSampler taa_sampler;
    vk::UniqueDescriptorSetLayout taa_desc_layout;
    vk::UniquePipelineLayout taa_pipeline_layout;
    vk::UniquePipeline taa_pipeline;
    vk::UniqueDescriptorSetLayout taa_sharpen_desc_layout;
    vk::UniquePipelineLayout taa_sharpen_pipeline_layout;
    vk::UniquePipeline taa_sharpen_pipeline;
    vk::UniquePipeline taa_sharpen_ldr_pipeline;
    // ExtraSharpen: a copy of the upscaled frame (RCAS reads neighbours) and the target views.
    VideoCore::UniqueImage extra_sharpen_image;
    vk::UniqueImageView extra_sharpen_view;
    u32 extra_sharpen_width = 0, extra_sharpen_height = 0;
    vk::UniqueImageView ui_storage_view;
};

} // namespace Vulkan
// Stragglers Online changes on 2026-12-27. See CHANGES.md.
