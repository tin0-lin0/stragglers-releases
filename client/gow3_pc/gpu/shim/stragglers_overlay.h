// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#ifdef _WIN32
#include <windows.h>
#endif
#include "imgui.h"

namespace StragglersOverlay {

enum class Position : uint64_t { Center = 0, Left = 1, Right = 2 };

// launcher/factions_overlay.py owns the mapping. No per-frame I/O, waits or retries.
class Feed {
#ifdef _WIN32
    uint64_t* words = nullptr;
#endif
public:
    Feed() = default;
    Feed(const Feed&) = delete;
    Feed& operator=(const Feed&) = delete;

    void Attach() {
#ifdef _WIN32
        const char* net = std::getenv("GOW3_NET_ENABLE");
        const char* key = std::getenv("STRAGGLERS_OVERLAY");
        if (words || !net || std::string_view(net) != "1" || !key) return;
        constexpr std::string_view prefix = "Local\\StragglersOverlay_";
        const std::string_view name(key);
        if (!name.starts_with(prefix) || name.size() != prefix.size() + 32 ||
            name.find_first_not_of("0123456789abcdef", prefix.size()) != name.npos) return;
        if (HANDLE file = OpenFileMappingA(FILE_MAP_READ, FALSE, key)) {
            words = static_cast<uint64_t*>(MapViewOfFile(file, FILE_MAP_READ, 0, 0, 24));
            CloseHandle(file);
        }
#endif
    }

    ~Feed() {
#ifdef _WIN32
        if (words) UnmapViewOfFile(words);
#endif
    }

    Position Placement() const {
#ifdef _WIN32
        if (words) {
            return static_cast<Position>(std::atomic_ref<uint64_t>(words[2]).load(std::memory_order_relaxed));
        }
#endif
        return Position::Center;
    }

    uint64_t Read() const {
#ifdef _WIN32
        if (words) {
            using Word = std::atomic_ref<uint64_t>;
            static_assert(Word::is_always_lock_free);
            const auto stamp = Word(words[0]).load(std::memory_order_acquire);
            // Zero disables the HUD. Also hide it if the launcher hangs or exits.
            if (stamp && GetTickCount64() - stamp <= 3000) {
                return Word(words[1]).load(std::memory_order_relaxed);
            }
        }
#endif
        return UINT64_MAX;
    }
};

inline Feed feed;

inline ImVec2 Origin(float width, float strip_width, float pad, Position position, ImVec2 counter, bool counter_right) {
    const float remaining = width - strip_width;
    const float left = position == Position::Left ? pad :
                       position == Position::Right ? remaining - pad : remaining / 2;
    const float clearance = counter_right ? remaining - left : left;
    const bool overlap = counter.x > 0 && counter.x + pad > clearance;
    return {std::round(left), std::round(pad + (overlap ? counter.y : 0))};
}

// Loss is encoded in hundredths of a percent, plus two reserved values.
constexpr uint16_t TraceLoss = 0xfffe;
constexpr uint16_t RedLoss = 100; // 1% of the packets expected in the last 30 seconds

inline ImU32 LossColor(uint16_t loss, ImU32 normal) {
    if (loss == 0 || loss == UINT16_MAX) return normal;
    if (loss == TraceLoss || loss < RedLoss) return IM_COL32(255, 214, 92, 255);
    return IM_COL32(255, 117, 105, 255);
}

inline void Draw(uint64_t data, ImVec2 top_counter = {}, bool counter_right = false) {
    if (data == UINT64_MAX) return;
    const uint16_t online = data, ping = data >> 16, down = data >> 32, up = data >> 48;
    char players[16] = "-", latency[24] = "-", incoming[16] = "-", outgoing[16] = "-";
    if (online != UINT16_MAX) std::snprintf(players, sizeof(players), "%u", unsigned(online));
    if (!ping) std::snprintf(latency, sizeof(latency), "<1 ms");
    else if (ping != UINT16_MAX) std::snprintf(latency, sizeof(latency), "%u ms", unsigned(ping));
    auto gap = [](char (&buffer)[16], unsigned value) {
        if (value == TraceLoss) {
            std::snprintf(buffer, sizeof(buffer), "<0.01%%");
        } else if (value >= 1000 && value <= 10000) {
            // Keep even 100% within the same slot as 0.00%.
            const auto tenths = (value + 5) / 10;
            std::snprintf(buffer, sizeof(buffer), "%u.%u%%", tenths / 10, tenths % 10);
        } else if (value < 1000) {
            std::snprintf(buffer, sizeof(buffer), "%u.%02u%%", value / 100, value % 100);
        }
    };
    gap(incoming, down);
    gap(outgoing, up);

    // Reserve typical values so a changing ping or player count doesn't move the HUD.
    // Measure with the same font and pixel size as AddText, including at low resolutions.
    const auto screen = ImGui::GetIO().DisplaySize;
    const float scale = ImGui::GetFontSize() / 18.0f;
    const float em = std::min(std::round(15.0f * scale), std::floor(screen.x / 32.0f));
    if (em < 8) return;
    auto* font = ImGui::GetFont();
    auto width = [&](const char* str) {
        return font->CalcTextSizeA(em, FLT_MAX, 0.0f, str).x;
    };
    const float pad = std::round(12.0f * scale);
    const float inset = std::round(0.55f * em), space = std::round(0.35f * em);
    const float count_x = inset + width("Online") + space;
    const float sep1 = count_x + std::max(width("88"), width(players)) + inset;
    const float ping_x = sep1 + inset + width("Relay") + space;
    const float sep2 = ping_x + std::max(width("888 ms"), width(latency)) + inset;
    const float down_x = sep2 + inset + width("Loss") + space;
    const float arrow = width("↓") + std::round(0.15f * em);
    const float loss_width = std::max(width("<0.01%"), width("100.0%"));
    const float up_x = down_x + arrow + loss_width + space;
    const float strip_width = std::ceil(up_x + arrow + loss_width + inset);
    if (strip_width + 2 * pad > screen.x) return;
    const auto origin = Origin(screen.x, strip_width, pad, feed.Placement(), top_counter, counter_right);
    const float left = origin.x, top = origin.y;
    const float ypad = std::round(0.33f * em), height = em + 2 * ypad;
    const ImVec2 end{left + strip_width, top + height};
    auto* draw = ImGui::GetForegroundDrawList();
    const auto label = IM_COL32(200, 210, 199, 255);
    const auto value = IM_COL32(251, 249, 235, 255);
    const auto accent = IM_COL32(209, 226, 143, 255);
    draw->AddRectFilled(origin, end, IM_COL32(10, 15, 14, 211), 0.35f * em);
    draw->AddRect(origin, end, IM_COL32(185, 202, 192, 62), 0.35f * em);
    auto text = [&](float x, ImU32 color, const char* str) {
        draw->AddText(font, em, {left + x, top + ypad}, color, str);
    };
    for (float offset : {sep1, sep2}) {
        const float x = left + offset;
        draw->AddLine({x, top + ypad}, {x, top + height - ypad}, IM_COL32(255, 255, 255, 65));
    }
    text(inset, label, "Online");
    text(count_x, accent, players);
    text(sep1 + inset, label, "Relay");
    text(ping_x, value, latency);
    text(sep2 + inset, label, "Loss");
    text(down_x, accent, "↓");
    text(down_x + arrow, LossColor(down, value), incoming);
    text(up_x, accent, "↑");
    text(up_x + arrow, LossColor(up, value), outgoing);
}

} // namespace StragglersOverlay
// Stragglers Online changes on 2026-12-19, 2026-12-20, 2027-01-01. See CHANGES.md.
