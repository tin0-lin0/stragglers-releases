// SPDX-License-Identifier: GPL-2.0-or-later
// gow3: camera motion vectors for temporal upscaling (docs/upscaler.md). The scene constants
// give the camera of each frame; the previous one is kept here. GOW3_DEBUG_MOTION=1 blends the
// motion vectors as colors into the frame before it is copied to the display.

#pragma once

#include <array>
#include <utility>
#include <vector>

#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"
#include "video_core/buffer_cache/buffer.h"
#include "video_core/texture_cache/image.h"

namespace VideoCore {
class TextureCache;
}

namespace Vulkan {

class Instance;
class Scheduler;
class Runtime;
class ObjectMotion;

class CameraMotion {
public:
    CameraMotion(const Instance& instance, Scheduler& scheduler,
                 VideoCore::TextureCache& texture_cache, Runtime& runtime);
    ~CameraMotion();
    void InvalidateHistory() { current.valid = previous.valid = false; }
    void SetObjectMotion(ObjectMotion* motion) noexcept {
        object_motion = motion;
    }
    /// This frame's object motion image (after RecordMotion), for the debug view; or null.
    vk::ImageView ObjectMotionView() const noexcept;
    vk::Image ObjectMotionImage(u32 width, u32 height) const noexcept;

    void SetJitter(std::array<float, 2> value) noexcept {
        previous_jitter = jitter;
        jitter = value;
    }

    [[nodiscard]] bool Enabled() const noexcept {
        return debug_overlay || for_upscaler;
    }

    /// Both cameras and the scene depth of the current frame are known; in VelocityMode the
    /// velocity pass's camera and the scene depth.
    [[nodiscard]] bool Ready() const noexcept {
        return velocity_mode ? velocity_camera.valid && depth_id
                             : current.valid && previous.valid && depth_id;
    }
    /// gow3: GOW3_VELOCITY_PS=<pixel shader hash,...>: the game's camera velocity
    /// pass (for its motion blur). Its constants give this frame's view from depth and the
    /// previous frame's projection (OnVelocityConstants); no scene constants are needed then.
    /// Its first target holds distortion (heat haze, shockwaves), the second the camera motion
    /// scaled by the motion blur setting, zero with the default ("Object"): neither is read.
    [[nodiscard]] bool VelocityMode() const noexcept {
        return velocity_mode;
    }
    /// gow3: the game's render size (GOW3_SCENE_SIZE=<w>x<h>, default 1920x1080): the scene
    /// depth of velocity mode has it.
    [[nodiscard]] std::pair<u32, u32> SceneSize() const noexcept {
        return {scene_width, scene_height};
    }
    [[nodiscard]] bool IsVelocityShader(u64 ps_hash) const noexcept;
    /// The velocity pass's constant buffer (`dwords` of it).
    void OnVelocityConstants(const float* data, u32 dwords);
    /// Records the motion vector pass from the velocity pass's camera into `motion_view`
    /// (RG16F storage, General), pixels, previous minus current; zero without that camera.
    /// Stragglers: `stencil_view` (stencil aspect of the scene depth, General): characters
    /// (GOW3_CHARACTER_STENCIL) take their own movement from the image KeepVelocity copied.
    void RecordVelocity(vk::CommandBuffer cmdbuf, vk::ImageView depth_view,
                        vk::ImageView motion_view, u32 width, u32 height, bool objects = true,
                        vk::ImageView stencil_view = {});
    /// The stencil value of characters, 0 without GOW3_CHARACTER_STENCIL.
    [[nodiscard]] u32 CharacterStencil() const noexcept {
        return character_stencil;
    }
    /// The game shortens its characters' movement to 1/60 s for its motion blur: 1/60 s over the frame's
    /// time, 1 for shorter frames. The skinning that writes `bytes` at `address` does that, and it can
    /// already run in the frame before: the draws find their scale by the memory they read.
    void OnSkinning(VAddr address, u64 bytes, float scale) noexcept;
    /// A draw into the velocity target that still needs the scale, and a buffer such a draw reads.
    [[nodiscard]] bool WantsMovementScale(VideoCore::ImageId target) const noexcept {
        return movement_scale == 0.0f && velocity_target && target == velocity_target;
    }
    void OnCharacterBuffer(VAddr address) noexcept;
    /// The velocity pass's first target: the game draws its characters' movement into it next.
    void OnVelocityTarget(VideoCore::ImageId target);
    /// Copies that image, once per frame: before the upscaler reads it, and before the motion blur
    /// (which runs on cleared images when it is off). Ends rendering when there is one.
    void KeepVelocity();
    [[nodiscard]] VideoCore::ImageId Depth() const noexcept {
        return depth_id;
    }
    /// The render size in the scene constants (the game's viewport; its targets may be
    /// allocated larger, e.g. 1916x1080 for a 1916x1078 scene), or zero before the first camera.
    [[nodiscard]] std::array<u32, 2> RenderSize() const noexcept {
        return render_size;
    }
    /// Vertical field of view and near/far planes of the current camera.
    [[nodiscard]] float VerticalFov() const noexcept;
    [[nodiscard]] float Near() const noexcept;
    // Current projection, previous projection, and row Z of previous-view * inverse-view.
    [[nodiscard]] std::array<std::array<float, 4>, 3> TaaDepthParameters() const noexcept;

    /// Records the motion vector pass: `depth_view` (depth aspect, General layout) into
    /// `motion_view` (RG16F storage, General), pixels, previous minus current.
    void RecordMotion(vk::CommandBuffer cmdbuf, vk::ImageView depth_view, vk::ImageView motion_view,
                      u32 width, u32 height);

    /// A bound constant buffer of 864 bytes: checks the scene constant signature.
    void OnConstants(const float* data);

    /// The G-buffer pass (5+ color targets): its depth is the scene depth.
    void OnGBufferPass(VideoCore::ImageId depth);

    /// The pass copying the finished frame (`frame`, the last target drawn) to the display: the
    /// frame's depth and camera are complete. Records the debug overlay, starts a new frame.
    void OnDisplayPass(VideoCore::ImageId frame);

private:
    struct Camera {
        std::array<float, 12> view{};     ///< world to view, 3x4 rows
        std::array<float, 12> inv_view{}; ///< view to world, 3x4 rows
        std::array<float, 4> proj{};      ///< x scale, y scale, z scale, z offset
        bool valid = false;
    };

    void Overlay(VideoCore::ImageId frame);

    const Instance& instance;
    Scheduler& scheduler;
    VideoCore::TextureCache& texture_cache;
    Runtime& runtime;
    bool debug_overlay = false;
    bool for_upscaler = false;
    vk::UniqueDescriptorSetLayout motion_desc_layout;
    vk::UniquePipelineLayout motion_pipeline_layout;
    vk::UniquePipeline motion_pipeline;

    ObjectMotion* object_motion = nullptr;
    vk::UniquePipeline character_pipeline;
    u32 character_stencil = 0;
    VideoCore::ImageId velocity_target{};
    u64 velocity_target_uid = 0;
    VideoCore::UniqueImage velocity_copy;
    vk::UniqueImageView velocity_copy_view;
    u32 velocity_copy_width = 0, velocity_copy_height = 0;
    struct Skinned {
        VAddr address;
        u64 bytes, serial, pass; ///< `pass`: the last velocity pass before it
        float scale;
    };
    std::array<Skinned, 256> skinned{}; ///< the last skinning dispatches, one per address
    u64 skinned_serial = 0, velocity_pass = 0;
    float movement_scale = 0.0f; ///< this frame's, 0 while unknown: characters take the camera's motion
    float velocity_copy_scale = 1.0f;
    bool velocity_kept = false; ///< velocity_copy is this frame's
    Camera current, previous;
    bool frame_has_camera = false;
    std::array<float, 2> jitter{}, previous_jitter{};
    std::array<u32, 2> render_size{};
    VideoCore::ImageId depth_id{};
    bool velocity_mode = false;
    u32 scene_width = 1920, scene_height = 1080;
    std::vector<u64> velocity_shaders;
    /// tlou: GOW3_VELOCITY_LAYOUT=view_clip: the velocity pass's rows c12..c23 take the view
    /// position straight to the previous clip x, y, w (The Last of Us, ps dbdfaf50); otherwise
    /// c12..c23 are view to world and c40..c55 world to previous clip (Uncharted, f4b18264).
    bool view_clip_layout = false;
    /// The velocity pass's camera this frame: view position from depth and uv, and the 3x4
    /// view to previous clip (x, y, w rows).
    struct VelocityCamera {
        std::array<float, 12> to_previous_clip{};
        std::array<float, 4> uv_to_view{}; ///< view x = z (a u + c), view y = z (b v + d)
        std::array<float, 2> depth_to_z{}; ///< z = y / (depth - x)
        bool valid = false;
    } velocity_camera;

    vk::UniqueDescriptorSetLayout desc_layout;
    vk::UniquePipelineLayout pipeline_layout;
    vk::UniquePipeline overlay_pipeline;
    /// Debug: the last two finished frames (RGBA8 packed), for the reprojection check.
    std::unique_ptr<VideoCore::Buffer> frames[2];
    u32 frame_index = 0;
};

} // namespace Vulkan
// Stragglers Online changes on 2026-12-27. See CHANGES.md.
