// SPDX-License-Identifier: GPL-2.0-or-later
// Stragglers: The Last of Us draws its characters' movement since the last frame for its motion blur
// (vs e7f16335, after ps dbdfaf50). Its skinning (Cs_SkinningPosNormalTangent and Cs_SkinningPosNormal,
// mode 3) keeps a vertex's movement only on the side that trails, dot(normal, movement) < 0, and
// writes zero for the others: enough for a blur, wrong for an upscaler. This makes the test always
// true in the translated shader. The shader cache keeps the original.
#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace Vulkan {

/// The changed SPIR-V, empty for every other shader.
inline std::vector<uint32_t> WithWholeMovement(std::span<const uint32_t> code) {
    constexpr uint32_t OpEntryPoint = 15, OpConstant = 43, OpSelect = 169, OpFOrdEqual = 180,
                       OpFOrdGreaterThan = 186, GLCompute = 5, Header = 5;
    // The skinning weights' scale, 1 / (2^22 - 1): in no other shader of the game.
    constexpr uint32_t WeightScale = std::bit_cast<uint32_t>(2.3841863594498136e-07f);
    std::vector<uint32_t> zeros;
    bool compute = false, skinning = false;
    struct Test {
        std::size_t at;
        uint32_t result, selects;
    };
    std::vector<Test> tests;
    for (std::size_t at = Header; at < code.size();) {
        const uint32_t words = code[at] >> 16, op = code[at] & 0xffff;
        if (!words || at + words > code.size()) {
            return {};
        }
        if (op == OpEntryPoint && words > 1) {
            compute = code[at + 1] == GLCompute;
            if (!compute) {
                return {};
            }
        } else if (op == OpConstant && words == 4) {
            skinning |= code[at + 3] == WeightScale;
            if (code[at + 3] == 0) {
                zeros.push_back(code[at + 2]);
            }
        } else if (op == OpFOrdGreaterThan && words == 5 && std::ranges::count(zeros, code[at + 3])) {
            tests.push_back({at, code[at + 2], 0});
        } else if (op == OpSelect && words == 6) {
            for (auto& test : tests) {
                test.selects += test.result == code[at + 3];
            }
        }
        at += words;
    }
    // The one test 0 > dot that chooses the three components.
    const Test* found = nullptr;
    for (const auto& test : tests) {
        if (test.selects == 3) {
            if (found) {
                return {};
            }
            found = &test;
        }
    }
    if (!compute || !skinning || !found) {
        return {};
    }
    std::vector<uint32_t> changed{code.begin(), code.end()};
    changed[found->at] = 5u << 16 | OpFOrdEqual; // dot == dot: true, except for a NaN
    changed[found->at + 3] = changed[found->at + 4];
    return changed;
}

} // namespace Vulkan
// Stragglers Online changes on 2026-12-27. See CHANGES.md.
