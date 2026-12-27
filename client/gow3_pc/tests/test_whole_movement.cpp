// SPDX-License-Identifier: GPL-2.0-or-later
// Without the game: small modules with the skinning's pattern. With files: whole-movement-test
// <shader.spv> ... says for each whether it changes (the game's own shaders are not in the repository).
#include <cassert>
#include <cstdio>
#include <fstream>
#include <iterator>
#include "gpu/shadps4/video_core/renderer_vulkan/whole_movement.h"

using Vulkan::WithWholeMovement;

struct Shape {
    uint32_t model = 5, scale = std::bit_cast<uint32_t>(2.3841863594498136e-07f), selects = 3, tests = 1;
    bool against_zero = true;
};

std::vector<uint32_t> Module(const Shape& shape) {
    std::vector<uint32_t> code{0x07230203, 0x10600, 0, 100, 0};
    const auto add = [&](uint32_t op, std::initializer_list<uint32_t> words) {
        code.push_back(uint32_t(words.size() + 1) << 16 | op);
        code.insert(code.end(), words);
    };
    add(15, {shape.model, 1, 0x6e69616d, 0});
    add(43, {2, 10, shape.scale});
    add(43, {2, 11, 0});
    add(43, {2, 12, 0x3f800000});
    for (uint32_t test = 0; test < shape.tests; ++test) {
        add(186, {3, 20 + test, shape.against_zero ? 11u : 12u, 50 + test});
        for (uint32_t i = 0; i < shape.selects; ++i) {
            add(169, {2, 30 + test * 4 + i, 20 + test, 40 + i, 11});
        }
    }
    return code;
}

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        std::ifstream file(argv[i], std::ios::binary);
        const std::vector<char> bytes{std::istreambuf_iterator<char>(file), {}};
        std::vector<uint32_t> code(bytes.size() / 4);
        std::copy_n(bytes.begin(), code.size() * 4, reinterpret_cast<char*>(code.data()));
        const auto changed = WithWholeMovement(code);
        if (changed.empty()) {
            continue;
        }
        std::printf("%s changes", argv[i]);
        for (size_t at = 0; at < code.size(); ++at) {
            if (code[at] != changed[at]) {
                std::printf(" [%zu] %08x -> %08x", at, code[at], changed[at]);
            }
        }
        std::puts("");
    }
    const auto code = Module({});
    const auto changed = WithWholeMovement(code);
    assert(changed.size() == code.size());
    size_t differences = 0;
    for (size_t at = 0; at < code.size(); ++at) {
        differences += code[at] != changed[at];
        if ((code[at] & 0xffff) == 186 && code[at] >> 16 == 5) {
            assert(changed[at] == (5u << 16 | 180) && changed[at + 3] == 50 && changed[at + 4] == 50);
        }
    }
    assert(differences == 2);
    assert(WithWholeMovement(changed).empty()); // not twice
    // Anything else stays as it is.
    assert(WithWholeMovement(Module({.model = 0})).empty());
    assert(WithWholeMovement(Module({.scale = 0x3f000000})).empty());
    assert(WithWholeMovement(Module({.selects = 2})).empty());
    assert(WithWholeMovement(Module({.tests = 2})).empty());
    assert(WithWholeMovement(Module({.against_zero = false})).empty());
    assert(WithWholeMovement(std::span(code).first(code.size() - 2)).empty());
    std::puts("Whole movement: PASS (the skinning's test, nothing else)");
}
// Stragglers Online changes on 2026-12-27. See CHANGES.md.
