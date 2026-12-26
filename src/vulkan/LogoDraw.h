// SPDX-License-Identifier: GPL-3.0-or-later
// Draws a logo of ui/LogoData.h (runs of pixels) on a DrawList.
#pragma once
#include "../ui/LogoData.h"
#include "../ui/ThemeMap.h"
#include "Draw.h"

namespace vkui {

inline void drawLogo(DrawList& d, const logo::Image& im, float x, float y, float scale = 1.f) {
    const bool raw = thememap::gRaw;
    thememap::gRaw = true;
    for (std::size_t i = 0; i < im.count; ++i) {
        const logo::Run& r = im.runs[i];
        d.rect({x + float(r.x) * scale, y + float(r.y) * scale, float(r.n) * scale, scale}, Color(r.argb));
    }
    thememap::gRaw = raw;
}

}  // namespace vkui
