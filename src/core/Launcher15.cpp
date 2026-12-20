// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// Session: the clip launcher (v0.15): scenes, clips in (track x scene) slots, quantized launch and stop.
#include <algorithm>
#include <cmath>
#include "Internal.h"
#include "Session.h"

namespace core {

namespace {

/// The beat where a launch or a stop at play position 'pos' takes place: the next multiple of 'q' (at least a little ahead while the transport runs).
double boundary(double pos, double q) {
    if (q <= 0) return pos;
    double b = std::ceil(pos / q - 1e-9) * q;
    if (b - pos < 0.02) b += q;   // a moment that is already gone
    return std::max(0.0, b);
}

bool gBatch = false;   // launchScene / stopAllClips make one undo step of the launches and stops that they do

}  // namespace

int Session::sceneCount() const { std::lock_guard<std::mutex> l(m_mutex); return int(m_sceneNames.size()); }

std::string Session::sceneName(int scene) const {
    std::lock_guard<std::mutex> l(m_mutex);
    return scene >= 0 && scene < int(m_sceneNames.size()) ? m_sceneNames[size_t(scene)] : std::string();
}

int Session::addScene(const std::string& name) {
    int idx;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        idx = int(m_sceneNames.size());
        m_sceneNames.push_back(name.empty() ? "Scene " + std::to_string(idx + 1) : name);
    }
    changed(false);
    return idx;
}

bool Session::renameScene(int scene, const std::string& name) {
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (scene < 0 || scene >= int(m_sceneNames.size()) || name.empty()) return false;
        m_sceneNames[size_t(scene)] = name;
    }
    changed(false);
    return true;
}

bool Session::removeScene(int scene) {
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (scene < 0 || scene >= int(m_sceneNames.size())) return false;
        m_sceneNames.erase(m_sceneNames.begin() + scene);
        std::map<std::pair<int, int>, Region> moved;
        for (auto& kv : m_clips) {
            if (kv.first.second == scene) continue;
            moved[{kv.first.first, kv.first.second > scene ? kv.first.second - 1 : kv.first.second}] = std::move(kv.second);
        }
        m_clips = std::move(moved);
    }
    changed(false);
    return true;
}

bool Session::setClip(int t, int scene, int r) {
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size()) || scene < 0 || scene >= int(m_sceneNames.size())) return false;
        const Track& tr = m_tracks[size_t(t)];
        if (r < 0 || r >= int(tr.regions.size())) return false;
        Region c = tr.regions[size_t(r)];
        if (!c.midi && !c.audio) return false;   // audio that is still loading
        c.launchScene = -1;
        c.start = 0;
        m_clips[{tr.id, scene}] = std::move(c);
    }
    changed(false);
    return true;
}

bool Session::clearClip(int t, int scene) {
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size())) return false;
        if (m_clips.erase({m_tracks[size_t(t)].id, scene}) == 0) return false;
    }
    changed(false);
    return true;
}

Session::ClipInfo Session::clipInfo(int t, int scene) const {
    ClipInfo ci;
    Region c;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size())) return ci;
        const auto it = m_clips.find({m_tracks[size_t(t)].id, scene});
        if (it == m_clips.end()) return ci;
        c = it->second;
    }
    ci.valid = true;
    ci.name = c.name;
    ci.midi = c.midi;
    ci.lengthBeats = regionBeats(c);
    return ci;
}

/// Takes away what earlier launches put on the track from beat 'b' on: regions that start there are removed, the one that spans it is cut.
/// Called with the mutex held. Returns whether anything changed.
static bool cutLaunched(Track& tr, double b, const std::function<double(const Region&)>& lenOf, const std::function<i64(double, double)>& framesBetween) {
    bool any = false;
    for (size_t i = tr.regions.size(); i-- > 0;) {
        Region& g = tr.regions[i];
        if (g.launchScene < 0) continue;
        const double len = lenOf(g);
        if (g.start >= b - 1e-9) { tr.regions.erase(tr.regions.begin() + long(i)); any = true; continue; }
        if (g.start + len <= b + 1e-9) continue;
        const double keep = b - g.start;
        if (g.midi) {
            g.lengthBeats = keep;
            std::vector<Note> notes;
            for (Note n : g.notes) { if (n.start >= keep - 1e-9) continue; n.length = std::min(n.length, keep - n.start); notes.push_back(n); }
            g.notes = std::move(notes);
        } else {
            g.frames = std::max<i64>(1, framesBetween(g.start, keep));
            g.fadeOut = std::min(g.fadeOut, g.frames);
        }
        any = true;
    }
    return any;
}

double Session::launchClip(int t, int scene, double quantizeBeats, double horizonBeats) {
    horizonBeats = std::clamp(horizonBeats, 1.0, 512.0);
    const double b = boundary(positionBeats(), std::max(0.0, quantizeBeats));
    const auto tm = tempoMap();
    const auto lenOf = [this](const Region& g) { return regionBeats(g); };
    const auto framesBetween = [&](double start, double len) { return i64(std::llround(tm->beatToFrame(start + len) - tm->beatToFrame(start))); };
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size())) return -1;
        const auto it = m_clips.find({m_tracks[size_t(t)].id, scene});
        if (it == m_clips.end()) return -1;
    }
    if (!gBatch) checkpoint();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        Track& tr = m_tracks[size_t(t)];
        const Region clip = m_clips.at({tr.id, scene});
        const double len = regionBeats(clip);
        if (len < 0.05) return -1;
        cutLaunched(tr, b, lenOf, framesBetween);
        for (double at = b; at < b + horizonBeats - 1e-9; at += len) {
            Region g = clip;
            g.start = at;
            g.launchScene = scene;
            g.mute = false;
            tr.regions.push_back(std::move(g));
        }
    }
    changed(true);
    return b;
}

bool Session::stopClip(int t, double quantizeBeats) {
    const double b = boundary(positionBeats(), std::max(0.0, quantizeBeats));
    const auto tm = tempoMap();
    const auto lenOf = [this](const Region& g) { return regionBeats(g); };
    const auto framesBetween = [&](double start, double len) { return i64(std::llround(tm->beatToFrame(start + len) - tm->beatToFrame(start))); };
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size())) return false;
        bool has = false;
        for (const Region& g : m_tracks[size_t(t)].regions) if (g.launchScene >= 0 && g.start + lenOf(g) > b + 1e-9) has = true;
        if (!has) return false;
    }
    if (!gBatch) checkpoint();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        cutLaunched(m_tracks[size_t(t)], b, lenOf, framesBetween);
    }
    changed(true);
    return true;
}

int Session::launchScene(int scene, double quantizeBeats, double horizonBeats) {
    int tracks;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (scene < 0 || scene >= int(m_sceneNames.size())) return 0;
        tracks = int(m_tracks.size());
    }
    // one undo step for the whole scene
    checkpoint();
    struct Batch { Batch() { gBatch = true; } ~Batch() { gBatch = false; } } batch;
    int started = 0;
    std::vector<int> stops;
    for (int t = 0; t < tracks; ++t) {
        if (clipInfo(t, scene).valid) { if (launchClip(t, scene, quantizeBeats, horizonBeats) >= 0) ++started; }
        else stops.push_back(t);
    }
    for (int t : stops) stopClip(t, quantizeBeats);
    return started;
}

int Session::stopAllClips(double quantizeBeats) {
    const double b = boundary(positionBeats(), std::max(0.0, quantizeBeats));
    int tracks;
    bool any = false;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        tracks = int(m_tracks.size());
        for (const Track& tr : m_tracks) for (const Region& g : tr.regions) if (g.launchScene >= 0 && g.start + regionBeats(g) > b + 1e-9) any = true;
    }
    if (!any) return 0;
    checkpoint();
    struct Batch { Batch() { gBatch = true; } ~Batch() { gBatch = false; } } batch;
    int n = 0;
    for (int t = 0; t < tracks; ++t) if (stopClip(t, quantizeBeats)) ++n;
    return n;
}

int Session::launchedScene(int t) const {
    const double pos = positionBeats();
    std::lock_guard<std::mutex> l(m_mutex);
    if (t < 0 || t >= int(m_tracks.size())) return -1;
    int scene = -1;
    double best = 1e18;
    for (const Region& g : m_tracks[size_t(t)].regions) {
        if (g.launchScene < 0) continue;
        const double end = g.start + regionBeats(g);
        if (end <= pos) continue;
        const double d = std::max(0.0, g.start - pos);   // 0 for the one that is playing
        if (d < best) { best = d; scene = g.launchScene; }
    }
    return scene;
}

}  // namespace core
