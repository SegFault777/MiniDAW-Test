// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// Session: waveform editing of audio regions (v0.15): silence, delete, fade, gain and restore of a selection, and the start point.
#include <algorithm>
#include <cmath>
#include <functional>
#include "../dsp/AudioAnalysis.h"
#include "../dsp/AudioOps.h"
#include "Internal.h"
#include "Session.h"

namespace core {

namespace {

constexpr i64 kEdge = 220;   // 5 ms: the ramps at the edges of an edited range

std::shared_ptr<AudioData> newAudio(const std::string& name, std::vector<float>&& pcm) {
    auto d = std::make_shared<AudioData>();
    d->name = name;
    d->pcm = std::move(pcm);
    computePeaks(*d);
    return d;
}

/// 1 inside [a + e, b - e), ramping to 0 at both edges of [a, b): the weight of an edit that must not click.
float edgeWeight(i64 i, i64 a, i64 b) {
    const i64 e = std::min<i64>(kEdge, (b - a) / 2);
    if (e <= 0) return 1.f;
    if (i < a + e) return float(i - a + 1) / float(e + 1);
    if (i >= b - e) return float(b - i) / float(e + 1);
    return 1.f;
}

}  // namespace

/// Builds the new audio of a region from its used part, lets 'edit' change it and puts it in as one undo step. 'keepsLength' = the edit does not
/// change the number of frames, so the link to the original (for Restore) is kept; otherwise it is dropped.
static bool rangeEdit(Session& s, std::mutex& mtx, std::vector<Track>& tracks, int t, int r, i64& a, i64& b, bool keepsLength,
                      const std::function<std::vector<float>(const std::vector<float>& in, i64 a, i64 b, const Region& rg)>& edit,
                      const std::function<void()>& checkpoint, const std::function<void()>& changed, const std::function<void(const std::string&)>& say) {
    Region rg;
    {
        std::lock_guard<std::mutex> l(mtx);
        if (t < 0 || t >= int(tracks.size()) || r < 0 || r >= int(tracks[size_t(t)].regions.size())) return false;
        rg = tracks[size_t(t)].regions[size_t(r)];
    }
    (void)s;
    if (rg.midi) return false;
    if (!rg.audio) { say("This audio is still loading."); return false; }
    if (rg.flexed()) { say("This needs a region that is not time-stretched or transposed."); return false; }
    const i64 n = rg.frames;
    if (n < 1 || rg.offset < 0 || rg.offset + n > rg.audio->frames()) return false;
    a = std::clamp<i64>(a, 0, n);
    b = std::clamp<i64>(b, 0, n);
    if (b <= a) return false;
    std::vector<float> in(rg.audio->pcm.begin() + rg.offset * 2, rg.audio->pcm.begin() + (rg.offset + n) * 2);
    std::vector<float> out = edit(in, a, b, rg);
    if (out.empty()) return false;
    const auto d = newAudio(rg.audio->name, std::move(out));
    // the link to the first version of the audio
    std::shared_ptr<const AudioData> orig = rg.canRestore() ? rg.orig : rg.audio;
    const i64 delta = rg.canRestore() ? rg.origDelta + rg.offset : rg.offset;
    checkpoint();
    {
        std::lock_guard<std::mutex> l(mtx);
        if (t >= int(tracks.size()) || r >= int(tracks[size_t(t)].regions.size())) return false;
        Region& x = tracks[size_t(t)].regions[size_t(r)];
        x.audio = x.source = d;
        x.offset = x.srcOffset = 0;
        x.frames = x.srcFrames = i64(d->frames());
        x.follow = false;
        x.semitones = 0;
        x.flexBpm = 0;
        if (keepsLength) { x.orig = orig; x.origFor = d; x.origDelta = delta; }
        else { x.orig.reset(); x.origFor.reset(); x.origDelta = 0; x.fadeIn = std::min(x.fadeIn, x.frames); x.fadeOut = std::min(x.fadeOut, x.frames); }
    }
    changed();
    return true;
}

#define MD_RANGE_EDIT(keeps, ...)                                                                                                          \
    rangeEdit(*this, m_mutex, m_tracks, t, r, a, b, keeps, [&](const std::vector<float>& in, i64 a, i64 b, const Region&) { __VA_ARGS__ }, \
              [&] { checkpoint(); }, [&] { changed(false); }, [&](const std::string& m) { message(tr(m.c_str())); })

bool Session::silenceRegionRange(int t, int r, i64 a, i64 b) {
    return MD_RANGE_EDIT(true, {
        std::vector<float> out = in;
        for (i64 i = a; i < b; ++i) { const float w = 1.f - edgeWeight(i, a, b); out[size_t(2 * i)] *= w; out[size_t(2 * i + 1)] *= w; }
        return out;
    });
}

bool Session::gainRegionRange(int t, int r, i64 a, i64 b, float db) {
    if (!std::isfinite(db)) return false;
    db = std::clamp(db, -60.f, 24.f);
    const float lin = std::pow(10.f, db / 20.f);
    return MD_RANGE_EDIT(true, {
        std::vector<float> out = in;
        for (i64 i = a; i < b; ++i) { const float w = 1.f + (lin - 1.f) * edgeWeight(i, a, b); out[size_t(2 * i)] *= w; out[size_t(2 * i + 1)] *= w; }
        return out;
    });
}

bool Session::fadeRegionRange(int t, int r, i64 a, i64 b, bool fadeIn) {
    return MD_RANGE_EDIT(true, {
        std::vector<float> out = in;
        const i64 len = b - a;
        for (i64 i = a; i < b; ++i) {
            const float g = fadeIn ? dsp::fadeGain(i - a, len, len, 0) : dsp::fadeGain(i - a, len, 0, len);
            out[size_t(2 * i)] *= g; out[size_t(2 * i + 1)] *= g;
        }
        return out;
    });
}

bool Session::deleteRegionRange(int t, int r, i64 a, i64 b) {
    return MD_RANGE_EDIT(false, {
        const i64 n = i64(in.size() / 2);
        if (a <= 0 && b >= n) return std::vector<float>();   // nothing would be left: delete the region instead
        std::vector<float> out;
        out.reserve(size_t(2 * (n - (b - a))));
        out.insert(out.end(), in.begin(), in.begin() + 2 * a);
        out.insert(out.end(), in.begin() + 2 * b, in.end());
        // the join: the end of the part before the cut goes on into what was cut away for a moment and fades out while the part after it fades in
        const i64 e = std::min<i64>(kEdge, std::min(b - a, n - b));
        if (a > 0 && e > 0)
            for (i64 k = 0; k < e; ++k) {
                const float w = float(k + 1) / float(e + 1);   // 0 -> 1
                for (int c = 0; c < 2; ++c) out[size_t(2 * (a + k) + c)] = in[size_t(2 * (a + k) + c)] * (1.f - w) + in[size_t(2 * (b + k) + c)] * w;
            }
        return out;
    });
}

bool Session::restoreRegionRange(int t, int r, i64 a, i64 b) {
    Region rg;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size()) || r < 0 || r >= int(m_tracks[size_t(t)].regions.size())) return false;
        rg = m_tracks[size_t(t)].regions[size_t(r)];
    }
    if (rg.midi || !rg.audio) return false;
    if (!rg.canRestore()) { message(tr("There is nothing to restore: this audio has not been edited, or the edit changed its length.")); return false; }
    const std::shared_ptr<const AudioData> orig = rg.orig;
    const i64 delta = rg.origDelta + rg.offset;   // frame i of the region = frame i + delta of the original
    return MD_RANGE_EDIT(true, {
        std::vector<float> out = in;
        for (i64 i = a; i < b; ++i) {
            const i64 o = i + delta;
            if (o < 0 || o >= orig->frames()) continue;
            out[size_t(2 * i)] = orig->pcm[size_t(2 * o)];
            out[size_t(2 * i + 1)] = orig->pcm[size_t(2 * o + 1)];
        }
        return out;
    });
}

int Session::scaleTransients(int t, int r, i64 a, i64 b, double db, double sensitivity) {
    if (!std::isfinite(db)) return 0;
    const float lin = std::pow(10.f, float(std::clamp(db, -24.0, 24.0)) / 20.f);
    if (std::fabs(lin - 1.f) < 1e-4f) return 0;
    int hits = 0;
    const bool ok = MD_RANGE_EDIT(true, {
        std::vector<float> out = in;
        const i64 n = i64(in.size() / 2);
        const auto marks = dsp::findTransients(in.data(), size_t(n), std::clamp(sensitivity, 0.0, 1.0), 1323);
        for (size_t p : marks) {
            if (i64(p) < a || i64(p) >= b) continue;
            const i64 w0 = std::max<i64>(0, i64(p) - 441), w1 = std::min<i64>(n, i64(p) + 1323);   // 10 ms before, 30 ms after
            if (w1 - w0 < 64) continue;
            for (i64 i = w0; i < w1; ++i) {
                const float u = float(i - w0) / float(w1 - w0);
                const float g = 1.f + (lin - 1.f) * (0.5f - 0.5f * std::cos(2.f * 3.14159265f * u));   // a bell: 1 at both ends, 'lin' in the middle
                out[size_t(2 * i)] *= g; out[size_t(2 * i + 1)] *= g;
            }
            ++hits;
        }
        if (hits == 0) return std::vector<float>();   // nothing to do: no undo step
        return out;
    });
    return ok ? hits : 0;
}

bool Session::slipRegionAudio(int t, int r, i64 d) {
    if (d == 0) return false;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size()) || r < 0 || r >= int(m_tracks[size_t(t)].regions.size())) return false;
        const Region& rg = m_tracks[size_t(t)].regions[size_t(r)];
        if (rg.midi || !rg.audio || rg.flexed()) return false;
        if (rg.offset + d < 0 || rg.offset + d + rg.frames > rg.audio->frames()) return false;
    }
    checkpoint();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        Region& rg = m_tracks[size_t(t)].regions[size_t(r)];
        rg.offset += d;
        rg.srcOffset = rg.offset;
    }
    changed(false);
    return true;
}

}  // namespace core
