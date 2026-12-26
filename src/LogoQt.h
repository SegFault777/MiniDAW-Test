// SPDX-License-Identifier: GPL-3.0-or-later
// The logos of ui/LogoData.h as Qt pixmaps.
#pragma once
#include <QImage>
#include <QPixmap>
#include "ui/LogoData.h"

inline QPixmap logoPixmap(const logo::Image& im) {
    QImage img(im.w, im.h, QImage::Format_ARGB32);
    img.fill(0);
    for (std::size_t i = 0; i < im.count; ++i) {
        const logo::Run& r = im.runs[i];
        for (int k = 0; k < r.n; ++k) img.setPixel(r.x + k, r.y, r.argb);
    }
    return QPixmap::fromImage(img);
}
