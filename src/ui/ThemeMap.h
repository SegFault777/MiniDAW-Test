// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// Light theme of the Vulkan and Native user interfaces. The interfaces are written in dark colours; for the light theme every colour is
// translated where it is drawn, so that no colour written anywhere in the code is left out. Greys change their lightness, strong colours
// (tracks, meters, accents) stay what they are.
#pragma once
#include <algorithm>
#include <cstdint>

namespace thememap {

inline bool gLight = false;   // the chosen theme
inline bool gRaw = false;     // true while a picture (a logo) is drawn: its colours stay as they are

/// The light version of a colour 0xAARRGGBB.
inline std::uint32_t light(std::uint32_t c) {
    const int a = int(c >> 24), r = int((c >> 16) & 255), g = int((c >> 8) & 255), b = int(c & 255);
    const int hi = std::max({r, g, b}), lo = std::min({r, g, b});
    const int l = (hi + lo) / 2;
    int out[3] = {r, g, b};
    if (hi - lo < 60) {   // a grey (also the bluish ones of the panels)
        if (hi == 0 && a < 255) return c;   // shadows stay shadows
        static const int in[] = {0, 12, 18, 29, 39, 50, 64, 118, 170, 235, 255};
        static const int to[] = {175, 190, 218, 243, 232, 217, 202, 122, 82, 32, 20};
        int k = 0;
        while (k < 9 && l > in[k + 1]) ++k;
        const int target = to[k] + (to[k + 1] - to[k]) * (l - in[k]) / (in[k + 1] - in[k]);
        for (int& v : out) v = std::clamp(target + (v - l) * 6 / 10, 0, 255);
    } else if (const int lum = (r * 30 + g * 59 + b * 11) / 100; lum > 165) {   // a bright strong colour (amber, the display text): darker, to be read on white
        for (int& v : out) v = v * 120 / lum;
    } else if (l < 100) {   // a deep strong colour (a filled background): paler
        for (int& v : out) v = v + (255 - v) * 72 / 100;
    } else {
        return c;
    }
    return (std::uint32_t(a) << 24) | (std::uint32_t(out[0]) << 16) | (std::uint32_t(out[1]) << 8) | std::uint32_t(out[2]);
}

inline std::uint32_t map(std::uint32_t c) { return gLight && !gRaw ? light(c) : c; }

}  // namespace thememap
