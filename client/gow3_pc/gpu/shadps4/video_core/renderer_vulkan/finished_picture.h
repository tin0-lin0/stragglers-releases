// SPDX-License-Identifier: GPL-2.0-or-later
// Stragglers: which draw finishes a frame's picture, where its HUD begins, and what the last pass
// shows (TemporalUpscaler::OnComposite, OnComputeComposite). No Vulkan here: test_finished_picture.cpp.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace Vulkan {

class FinishedPicture {
public:
    enum class Draw {
        Other,     ///< nothing to do
        Joins,     ///< a full-screen effect that is not in the list, still part of the picture
        StartsHud, ///< the first draw of the HUD or a menu: upscale the picture before it
    };
    enum class End {
        Hud,      ///< the picture is upscaled, with the HUD over it
        NoHud,    ///< upscale it now, nothing was drawn over it
        Unlisted, ///< a picture no listed draw finished: upscale source `picture` now, HUD included
        Stretch,  ///< no 3D picture (a movie)
    };
    struct Source {
        uint64_t uid;    ///< Image::image_uid: image numbers are used again, these are not
        bool looks_like; ///< size and format of a picture
    };

    std::vector<uint32_t> shaders; ///< the draws that finish it (GOW3_FRAME_PS)

    void NextFrame() {
        pending = seen = false;
    }

    /// A draw of `shader` into image `uid`; `render_size`: as large as the scene.
    Draw OnDraw(uint32_t shader, bool full_screen, uint64_t uid, bool render_size, bool hud_started) {
        if (std::ranges::find(shaders, shader) != shaders.end()) {
            // Not into a small helper image, and not once the HUD is on the picture.
            if (render_size && !hud_started) {
                target = uid;
                pending = seen = true;
            }
            return Draw::Other;
        }
        if (!pending || uid != target) {
            return Draw::Other;
        }
        if (full_screen) {
            return Draw::Joins; // it is not remembered: the same shader draws into other images too
        }
        pending = false;
        return Draw::StartsHud;
    }

    /// The frame's last pass reads `sources`.
    End OnEnd(std::span<const Source> sources, bool hud_started, std::size_t& picture) {
        const bool without_hud = pending;
        pending = false;
        for (picture = 0; seen && picture < sources.size(); ++picture) {
            if (sources[picture].uid == target) {
                return without_hud ? End::NoHud : hud_started ? End::Hud : End::Stretch;
            }
        }
        // Also when a listed draw went into another image after all.
        for (picture = 0; !hud_started && picture < sources.size(); ++picture) {
            if (sources[picture].looks_like) {
                return End::Unlisted;
            }
        }
        return End::Stretch;
    }

private:
    uint64_t target = 0;
    bool pending = false; ///< finished, and no HUD on it yet
    bool seen = false;    ///< one of `shaders` finished a picture in this frame
};

} // namespace Vulkan
// Stragglers Online changes on 2026-12-27. See CHANGES.md.
