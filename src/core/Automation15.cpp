// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// Session: automation of any parameter - lanes for instrument and insert parameters, curves, modes (Read / Touch / Latch / Write), lock, copy and
// paste (v0.15).
#include <algorithm>
#include <cmath>

#include "Internal.h"
#include "Session.h"

namespace core {

namespace {

/// The parameter a lane points to: of the instrument (slot -1) or of an insert. Null when it is not there (any more).
dsp::Param* findParam(const Track& t, int slot, const std::string& name) {
    if (slot < 0) return t.instrument ? t.instrument->find(name) : nullptr;
    if (slot >= int(t.inserts.size()) || !t.inserts[size_t(slot)]) return nullptr;
    return t.inserts[size_t(slot)]->find(name);
}

void insertSorted(std::vector<AutoPoint>& v, const AutoPoint& p) {
    const auto it = std::upper_bound(v.begin(), v.end(), p.beat, [](double b, const AutoPoint& x) { return b < x.beat; });
    v.insert(it, p);
}

/// Removes the points with a < beat <= b (aClosed: a <= beat).
void eraseBetween(std::vector<AutoPoint>& v, double a, double b, bool aClosed) {
    v.erase(std::remove_if(v.begin(), v.end(), [&](const AutoPoint& p) { return (aClosed ? p.beat >= a - 1e-9 : p.beat > a + 1e-9) && p.beat <= b + 1e-9; }), v.end());
}

/// What recording leaves behind: a point for every block. Takes out those that lie on the line between their neighbours.
void thin(std::vector<AutoPoint>& v, double from, double to, float tolerance) {
    if (v.size() < 3) return;
    std::vector<AutoPoint> out;
    out.push_back(v.front());
    for (size_t i = 1; i + 1 < v.size(); ++i) {
        const AutoPoint& a = out.back();
        const AutoPoint& p = v[i];
        const AutoPoint& n = v[i + 1];
        const bool inside = p.beat > from - 1e-9 && p.beat < to + 1e-9 && a.curve == kCurveLinear && p.curve == kCurveLinear;
        if (inside && n.beat > a.beat) {
            const float on = a.value + (n.value - a.value) * float((p.beat - a.beat) / (n.beat - a.beat));
            if (std::fabs(on - p.value) <= tolerance) continue;
        }
        out.push_back(p);
    }
    out.push_back(v.back());
    v = std::move(out);
}

float tolerance(float lo, float hi) { return 0.0015f * (hi - lo); }

/// When a pass ends (the control is let go, playback stops) the lane goes back to the line it had, over an eighth of a beat.
void returnToOld(std::vector<AutoPoint>& pts, const LaneRt& rt, float lo) {
    if (rt.old.empty()) return;
    const double at = rt.lastHead + 0.125;
    eraseBetween(pts, rt.lastHead, at, false);
    insertSorted(pts, {at, detail::autoValue(rt.old, at, lo), kCurveLinear});
}

/// One block of one lane, while the transport runs. Returns true when the lane is being written (then it must not move the parameter).
bool stepRecording(std::vector<AutoPoint>& pts, AutoMode mode, bool locked, LaneRt& rt, float value, float lo, float hi, double b0, double b1, bool heldElsewhere = false) {
    bool active = false;
    const bool touched = rt.touched || heldElsewhere;   // the control of the host, or a plug-in window that began an edit
    if (!locked) {
        if (mode == AutoMode::Write) active = true;
        else if (mode == AutoMode::Touch) active = touched;
        else if (mode == AutoMode::Latch) { if (touched) rt.latched = true; active = rt.latched; }
    }
    if (!active) {
        if (rt.writing) { returnToOld(pts, rt, lo); rt.writing = false; rt.old.clear(); }   // the control was let go (Touch)
        return false;
    }
    if (rt.writing && b0 < rt.lastBeat - 1e-9) { returnToOld(pts, rt, lo); rt.writing = false; }   // the playhead jumped back (a loop): a new pass
    if (pts.capacity() < 4096) pts.reserve(4096);
    const float eps = tolerance(lo, hi) * 0.5f;
    if (!rt.writing) {
        rt.old = pts;                                                                         // (once per pass)
        const float start = detail::autoValue(pts, b0, value);                                // the line as it was holds up to here
        eraseBetween(pts, b0, b1, true);
        insertSorted(pts, {b0, start, kCurveLinear});
        rt.writing = true;
        rt.lastValue = start;
        rt.lastBeat = b0;
        rt.wFrom = b0;
    } else {
        eraseBetween(pts, rt.lastBeat, b1, false);                                         // the head of the last block goes
        if (std::fabs(value - rt.lastValue) > eps || b0 - rt.lastBeat >= 1.0) { insertSorted(pts, {b0, value, kCurveLinear}); rt.lastValue = value; rt.lastBeat = b0; }
    }
    if (b1 > b0 + 1e-9) insertSorted(pts, {b1, value, kCurveLinear});                      // the head: the value holds up to the end of this block
    rt.lastHead = b1;
    rt.wTo = b1;
    rt.wrote = true;
    return true;
}

}  // namespace

void Session::automationTick(double beat0, double beat1, bool running) {
    if (!running) return;
    for (Track& t : m_tracks) {
        for (int k = 0; k < kBuiltinLanes; ++k) {
            const auto [lo, hi] = autoRange(AutoParam(k));
            stepRecording(t.autoOf(AutoParam(k)), t.autoMode[k], t.autoLocked[k], t.autoRt[k], t.baseValue(AutoParam(k)), lo, hi, beat0, beat1);
        }
        for (ParamLane& pl : t.paramLanes) {
            dsp::Param* prm = findParam(t, pl.slot, pl.param);
            if (!prm) continue;
            const bool writing = stepRecording(pl.points, pl.mode, pl.locked, pl.rt, prm->get(), prm->min, prm->max, beat0, beat1, prm->held.load());
            if (!writing && pl.mode != AutoMode::Off && !pl.points.empty()) prm->set(detail::autoValue(pl.points, beat0, prm->get()));
        }
    }
}

void Session::finishAutomationWrite() {
    std::lock_guard<std::mutex> l(m_mutex);
    for (Track& t : m_tracks) {
        for (int k = 0; k < kBuiltinLanes; ++k) {
            LaneRt& rt = t.autoRt[k];
            if (rt.wrote) { const auto [lo, hi] = autoRange(AutoParam(k)); if (rt.writing) returnToOld(t.autoOf(AutoParam(k)), rt, lo); thin(t.autoOf(AutoParam(k)), rt.wFrom, rt.wTo + 0.125, tolerance(lo, hi)); }
            rt.latched = rt.writing = rt.wrote = false;
            rt.old.clear();
        }
        for (ParamLane& pl : t.paramLanes) {
            if (pl.rt.wrote) {
                const dsp::Param* prm = findParam(t, pl.slot, pl.param);
                if (pl.rt.writing) returnToOld(pl.points, pl.rt, prm ? prm->min : 0.f);
                thin(pl.points, pl.rt.wFrom, pl.rt.wTo + 0.125, tolerance(prm ? prm->min : 0.f, prm ? prm->max : 1.f));
            }
            pl.rt.latched = pl.rt.writing = pl.rt.wrote = false;
            pl.rt.old.clear();
        }
    }
}

void Session::shiftAutomation(int t, double from, double to, double delta) {
    std::lock_guard<std::mutex> l(m_mutex);
    if (t < 0 || t >= int(m_tracks.size())) return;
    Track& tr = m_tracks[size_t(t)];
    auto shift = [&](std::vector<AutoPoint>& v) {
        bool any = false;
        for (AutoPoint& p : v) if (p.beat >= from - 1e-9 && p.beat < to - 1e-9) { p.beat = std::max(0.0, p.beat + delta); any = true; }
        if (any) std::stable_sort(v.begin(), v.end(), [](const AutoPoint& a, const AutoPoint& b) { return a.beat < b.beat; });
    };
    for (int k = 0; k < kBuiltinLanes; ++k) if (!tr.autoLocked[k]) shift(tr.autoOf(AutoParam(k)));
    for (ParamLane& pl : tr.paramLanes) if (!pl.locked) shift(pl.points);
}

int Session::laneCount(int t) const {
    std::lock_guard<std::mutex> l(m_mutex);
    return t < 0 || t >= int(m_tracks.size()) ? 0 : kBuiltinLanes + int(m_tracks[size_t(t)].paramLanes.size());
}

int Session::addParamLane(int t, int slot, const std::string& param) {
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size())) return -1;
        Track& tr = m_tracks[size_t(t)];
        if (!findParam(tr, slot, param)) return -1;
        for (size_t i = 0; i < tr.paramLanes.size(); ++i)
            if (tr.paramLanes[i].slot == slot && tr.paramLanes[i].param == param) return kBuiltinLanes + int(i);
    }
    checkpoint();
    int lane;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        Track& tr = m_tracks[size_t(t)];
        ParamLane pl;
        pl.slot = slot;
        pl.param = param;
        tr.paramLanes.push_back(std::move(pl));
        lane = kBuiltinLanes + int(tr.paramLanes.size()) - 1;
    }
    changed(false);
    return lane;
}

bool Session::removeParamLane(int t, int lane) {
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (t < 0 || t >= int(m_tracks.size()) || lane < kBuiltinLanes || lane - kBuiltinLanes >= int(m_tracks[size_t(t)].paramLanes.size())) return false;
        if (m_tracks[size_t(t)].paramLanes[size_t(lane - kBuiltinLanes)].locked) return false;
    }
    checkpoint();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        auto& v = m_tracks[size_t(t)].paramLanes;
        if (lane - kBuiltinLanes >= int(v.size())) return false;
        v.erase(v.begin() + (lane - kBuiltinLanes));
    }
    changed(false);
    return true;
}

std::string Session::laneName(int t, int lane) const {
    static const char* const names[4] = {"Volume", "Pan", "Send A (Reverb)", "Send B (Echo)"};
    std::lock_guard<std::mutex> l(m_mutex);
    if (t < 0 || t >= int(m_tracks.size()) || lane < 0) return {};
    if (lane < kBuiltinLanes) return names[lane];
    const Track& tr = m_tracks[size_t(t)];
    if (lane - kBuiltinLanes >= int(tr.paramLanes.size())) return {};
    const ParamLane& pl = tr.paramLanes[size_t(lane - kBuiltinLanes)];
    if (pl.slot < 0) return "Instrument > " + pl.param;
    const std::string fx = pl.slot < int(tr.inserts.size()) && tr.inserts[size_t(pl.slot)] ? std::string(tr.inserts[size_t(pl.slot)]->displayName()) : std::string("?");
    return "Insert " + std::to_string(pl.slot + 1) + ": " + fx + " > " + pl.param;
}

std::pair<float, float> Session::laneRange(int t, int lane) const {
    std::lock_guard<std::mutex> l(m_mutex);
    if (t < 0 || t >= int(m_tracks.size()) || lane < 0) return {0.f, 1.f};
    if (lane < kBuiltinLanes) return autoRange(AutoParam(lane));
    const Track& tr = m_tracks[size_t(t)];
    if (lane - kBuiltinLanes >= int(tr.paramLanes.size())) return {0.f, 1.f};
    const ParamLane& pl = tr.paramLanes[size_t(lane - kBuiltinLanes)];
    const dsp::Param* p = findParam(tr, pl.slot, pl.param);
    return p ? std::pair<float, float>{p->min, p->max} : std::pair<float, float>{0.f, 1.f};
}

namespace {
struct LaneRefs { std::vector<AutoPoint>* pts = nullptr; AutoMode* mode = nullptr; bool* locked = nullptr; LaneRt* rt = nullptr; float lo = 0, hi = 1; };
LaneRefs refsOf(std::vector<Track>& tracks, int t, int lane) {
    LaneRefs r;
    if (t < 0 || t >= int(tracks.size()) || lane < 0) return r;
    Track& tr = tracks[size_t(t)];
    if (lane < Session::kBuiltinLanes) {
        r.pts = &tr.autoOf(AutoParam(lane)); r.mode = &tr.autoMode[lane]; r.locked = &tr.autoLocked[lane]; r.rt = &tr.autoRt[lane];
        const auto range = autoRange(AutoParam(lane));
        r.lo = range.first; r.hi = range.second;
        return r;
    }
    if (lane - Session::kBuiltinLanes >= int(tr.paramLanes.size())) return r;
    ParamLane& pl = tr.paramLanes[size_t(lane - Session::kBuiltinLanes)];
    r.pts = &pl.points; r.mode = &pl.mode; r.locked = &pl.locked; r.rt = &pl.rt;
    if (const dsp::Param* p = findParam(tr, pl.slot, pl.param)) { r.lo = p->min; r.hi = p->max; }
    return r;
}
}  // namespace

bool Session::setLaneAuto(int t, int lane, std::vector<AutoPoint> points, bool undoStep) {
    {
        std::lock_guard<std::mutex> l(m_mutex);
        const LaneRefs r = refsOf(m_tracks, t, lane);
        if (!r.pts || *r.locked) return false;
    }
    std::stable_sort(points.begin(), points.end(), [](const AutoPoint& a, const AutoPoint& b) { return a.beat < b.beat; });
    if (undoStep) checkpoint();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        const LaneRefs r = refsOf(m_tracks, t, lane);
        if (!r.pts) return false;
        for (AutoPoint& p : points) { p.beat = std::max(0.0, p.beat); p.value = std::clamp(p.value, r.lo, r.hi); p.curve = std::min<std::uint8_t>(p.curve, kCurveStep); }
        *r.pts = std::move(points);
    }
    changed(false);
    return true;
}

float Session::laneValue(int t, int lane) const {
    std::lock_guard<std::mutex> l(m_mutex);
    if (t < 0 || t >= int(m_tracks.size()) || lane < 0) return 0.f;
    const Track& tr = m_tracks[size_t(t)];
    if (lane < kBuiltinLanes) return tr.baseValue(AutoParam(lane));
    if (lane - kBuiltinLanes >= int(tr.paramLanes.size())) return 0.f;
    const ParamLane& pl = tr.paramLanes[size_t(lane - kBuiltinLanes)];
    const dsp::Param* p = findParam(tr, pl.slot, pl.param);
    return p ? p->get() : 0.f;
}

bool Session::setLaneMode(int t, int lane, AutoMode mode) {
    std::lock_guard<std::mutex> l(m_mutex);
    const LaneRefs r = refsOf(m_tracks, t, lane);
    if (!r.pts) return false;
    *r.mode = mode;
    r.rt->latched = r.rt->writing = false;
    return true;
}

bool Session::setLaneLocked(int t, int lane, bool locked) {
    std::lock_guard<std::mutex> l(m_mutex);
    const LaneRefs r = refsOf(m_tracks, t, lane);
    if (!r.pts) return false;
    *r.locked = locked;
    return true;
}

bool Session::laneLocked(int t, int lane) const {
    std::lock_guard<std::mutex> l(m_mutex);
    const LaneRefs r = refsOf(const_cast<std::vector<Track>&>(m_tracks), t, lane);
    return r.pts && *r.locked;
}

void Session::automationTouch(int t, int lane, bool down) {
    std::lock_guard<std::mutex> l(m_mutex);
    const LaneRefs r = refsOf(m_tracks, t, lane);
    if (!r.rt) return;
    r.rt->touched = down;
}

bool Session::copyAutomation(int t, int lane, double beatA, double beatB) {
    if (beatB < beatA) std::swap(beatA, beatB);
    std::lock_guard<std::mutex> l(m_mutex);
    const LaneRefs r = refsOf(m_tracks, t, lane);
    if (!r.pts || beatB - beatA < 1e-6 || r.hi <= r.lo) return false;
    AutoClip c;
    c.length = beatB - beatA;
    // the line at both ends of the range is part of the copy, so that the curve is the same after pasting it
    const float vA = detail::autoValue(*r.pts, beatA, r.lo), vB = detail::autoValue(*r.pts, beatB, r.lo);
    auto norm = [&](float v) { return (v - r.lo) / (r.hi - r.lo); };
    uint8_t curveA = kCurveLinear;
    for (const AutoPoint& p : *r.pts) if (p.beat <= beatA + 1e-9) curveA = p.curve;
    c.points.push_back({0.0, norm(vA), curveA});
    for (const AutoPoint& p : *r.pts) if (p.beat > beatA + 1e-9 && p.beat < beatB - 1e-9) c.points.push_back({p.beat - beatA, norm(p.value), p.curve});
    c.points.push_back({c.length, norm(vB), kCurveLinear});
    m_autoClip = std::move(c);
    return true;
}

bool Session::deleteAutomationRange(int t, int lane, double beatA, double beatB) {
    if (beatB < beatA) std::swap(beatA, beatB);
    {
        std::lock_guard<std::mutex> l(m_mutex);
        const LaneRefs r = refsOf(m_tracks, t, lane);
        if (!r.pts || *r.locked) return false;
        bool any = false;
        for (const AutoPoint& p : *r.pts) if (p.beat >= beatA - 1e-9 && p.beat <= beatB + 1e-9) any = true;
        if (!any) return false;
    }
    checkpoint();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        const LaneRefs r = refsOf(m_tracks, t, lane);
        if (!r.pts) return false;
        eraseBetween(*r.pts, beatA, beatB, true);
    }
    changed(false);
    return true;
}

bool Session::cutAutomation(int t, int lane, double beatA, double beatB) {
    if (laneLocked(t, lane)) return false;
    if (!copyAutomation(t, lane, beatA, beatB)) return false;
    deleteAutomationRange(t, lane, beatA, beatB);
    return true;
}

bool Session::pasteAutomation(int t, int lane, double atBeat) {
    AutoClip c;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        const LaneRefs r = refsOf(m_tracks, t, lane);
        if (!r.pts || *r.locked || m_autoClip.points.empty() || m_autoClip.length <= 0) return false;
        c = m_autoClip;
    }
    checkpoint();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        const LaneRefs r = refsOf(m_tracks, t, lane);
        if (!r.pts) return false;
        const double at = std::max(0.0, atBeat);
        // what was in the range is replaced; the line outside of it is kept as it was
        const float before = detail::autoValue(*r.pts, at + c.length, r.lo);
        const uint8_t curveAfter = kCurveLinear;
        eraseBetween(*r.pts, at, at + c.length, true);
        (void)before; (void)curveAfter;
        for (const AutoPoint& p : c.points) insertSorted(*r.pts, {at + p.beat, r.lo + p.value * (r.hi - r.lo), p.curve});
    }
    changed(false);
    return true;
}

}  // namespace core
