// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "AudioAnalysis.h"

#include <algorithm>
#include <cmath>

namespace dsp {

namespace {
constexpr double kRate = 44100.0;
constexpr double kPi = 3.14159265358979323846;

struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    double run(double x) {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

// The two K-weighting stages of BS.1770 for any sample rate.
Biquad shelf() {
    const double f0 = 1681.974450955533, g = 3.999843853973347, q = 0.7071752369554196;
    const double k = std::tan(kPi * f0 / kRate), vh = std::pow(10.0, g / 20.0), vb = std::pow(vh, 0.4996667741545416);
    const double a0 = 1.0 + k / q + k * k;
    Biquad b;
    b.b0 = (vh + vb * k / q + k * k) / a0;
    b.b1 = 2.0 * (k * k - vh) / a0;
    b.b2 = (vh - vb * k / q + k * k) / a0;
    b.a1 = 2.0 * (k * k - 1.0) / a0;
    b.a2 = (1.0 - k / q + k * k) / a0;
    return b;
}

Biquad highpass() {
    const double f0 = 38.13547087602444, q = 0.5003270373238773;
    const double k = std::tan(kPi * f0 / kRate);
    const double a0 = 1.0 + k / q + k * k;
    Biquad b;
    b.b0 = 1.0; b.b1 = -2.0; b.b2 = 1.0;
    b.a1 = 2.0 * (k * k - 1.0) / a0;
    b.a2 = (1.0 - k / q + k * k) / a0;
    return b;
}
}  // namespace

double integratedLoudness(const float* st, size_t frames) {
    const size_t block = size_t(0.4 * kRate), hop = size_t(0.1 * kRate);
    if (!st || frames < block) return kSilentLufs;
    // Per-sample K-weighted power (summed over both channels, channel weights are 1).
    std::vector<double> power(frames);
    Biquad s[2] = {shelf(), shelf()}, h[2] = {highpass(), highpass()};
    for (size_t i = 0; i < frames; ++i) {
        double p = 0;
        for (int c = 0; c < 2; ++c) {
            const double y = h[c].run(s[c].run(double(st[2 * i + size_t(c)])));
            p += y * y;
        }
        power[i] = p;
    }
    std::vector<double> prefix(frames + 1, 0.0);
    for (size_t i = 0; i < frames; ++i) prefix[i + 1] = prefix[i] + power[i];
    std::vector<double> blocks;
    for (size_t at = 0; at + block <= frames; at += hop) blocks.push_back((prefix[at + block] - prefix[at]) / double(block));
    auto lufs = [](double ms) { return -0.691 + 10.0 * std::log10(ms); };
    double sum = 0; size_t n = 0;
    for (double b : blocks) if (b > 0 && lufs(b) > -70.0) { sum += b; ++n; }
    if (n == 0) return kSilentLufs;
    const double relGate = lufs(sum / double(n)) - 10.0;
    sum = 0; n = 0;
    for (double b : blocks) if (b > 0 && lufs(b) > relGate) { sum += b; ++n; }
    if (n == 0) return kSilentLufs;
    return lufs(sum / double(n));
}

std::vector<std::pair<size_t, size_t>> findSoundRanges(const float* st, size_t frames, double thresholdDb, size_t minSilenceFrames, size_t padFrames) {
    std::vector<std::pair<size_t, size_t>> out;
    if (!st || frames == 0) return out;
    const size_t win = std::max<size_t>(1, size_t(0.005 * kRate));
    const float thr = float(std::pow(10.0, thresholdDb / 20.0));
    std::vector<std::pair<size_t, size_t>> raw;   // windows above the threshold, merged when the gap is short
    for (size_t at = 0; at < frames; at += win) {
        const size_t end = std::min(frames, at + win);
        float peak = 0;
        for (size_t i = at; i < end; ++i) peak = std::max({peak, std::fabs(st[2 * i]), std::fabs(st[2 * i + 1])});
        if (peak < thr) continue;
        if (!raw.empty() && at - raw.back().second < std::max<size_t>(minSilenceFrames, 1)) raw.back().second = end;
        else raw.emplace_back(at, end);
    }
    for (auto [b, e] : raw) {
        b = b > padFrames ? b - padFrames : 0;
        e = std::min(frames, e + padFrames);
        if (!out.empty() && b <= out.back().second) out.back().second = std::max(out.back().second, e);
        else out.emplace_back(b, e);
    }
    return out;
}

std::vector<size_t> findTransients(const float* stereo, size_t frames, double sensitivity, size_t minGapFrames) {
    std::vector<size_t> out;
    constexpr size_t kHop = 128;
    const size_t blocks = frames / kHop;
    if (blocks < 8) return out;
    std::vector<double> db(blocks);
    for (size_t b = 0; b < blocks; ++b) {
        double e = 0;
        for (size_t i = 0; i < kHop; ++i) {
            const size_t f = b * kHop + i;
            const double m = 0.5 * (double(stereo[2 * f]) + double(stereo[2 * f + 1]));
            e += m * m;
        }
        db[b] = 10.0 * std::log10(e / double(kHop) + 1e-10);
    }
    const double threshold = 14.0 - 10.0 * std::clamp(sensitivity, 0.0, 1.0);   // dB of rise over the preceding blocks
    std::vector<double> rise(blocks, 0.0);
    for (size_t b = 4; b < blocks; ++b) {
        const double before = (db[b - 1] + db[b - 2] + db[b - 3] + db[b - 4]) / 4.0;
        rise[b] = db[b] > -55.0 ? db[b] - before : 0.0;
    }
    if (std::max(db[0], db[1]) > -45.0) out.push_back(0);   // the region starts right on a hit (a loop, a cut sample)
    for (size_t b = 4; b + 1 < blocks; ++b) {
        if (rise[b] < threshold || rise[b] < rise[b - 1] || rise[b] < rise[b + 1]) continue;
        // walk back to where the rise starts (the onset itself, a few blocks before the loudest jump)
        size_t s = b;
        while (s > 4 && b - s < 4 && db[s - 1] < db[s] - 1.5) --s;
        size_t pos = s * kHop;
        // refine inside the block to the first sample that is clearly above the noise before it
        double peak = 0;
        const size_t from = pos > kHop ? pos - kHop : 0, to = std::min(frames, pos + 2 * kHop);
        for (size_t f = from; f < to; ++f) peak = std::max(peak, std::fabs(0.5 * (double(stereo[2 * f]) + double(stereo[2 * f + 1]))));
        for (size_t f = from; f < to; ++f)
            if (std::fabs(0.5 * (double(stereo[2 * f]) + double(stereo[2 * f + 1]))) > peak * 0.25) { pos = f; break; }
        if (!out.empty() && pos < out.back() + minGapFrames) continue;
        out.push_back(pos);
    }
    return out;
}

std::vector<size_t> findSyllables(const float* in, size_t frames, double sensitivity, size_t minGapFrames) {
    std::vector<size_t> out;
    constexpr size_t hop = 220, win = 441;   // 5 ms steps of a 10 ms rms
    if (!in || frames < win * 4) return out;
    const size_t nf = (frames - win) / hop;
    std::vector<double> env(nf);
    for (size_t f = 0; f < nf; ++f) {
        double sum = 0;
        for (size_t i = f * hop; i < f * hop + win; ++i) { const double m = 0.5 * (double(in[2 * i]) + in[2 * i + 1]); sum += m * m; }
        env[f] = 10.0 * std::log10(sum / double(win) + 1e-12);
    }
    std::vector<double> sm(nf);   // smoothed over 25 ms
    for (size_t f = 0; f < nf; ++f) {
        const size_t lo = f >= 2 ? f - 2 : 0, hi = std::min(nf - 1, f + 2);
        double sum = 0; for (size_t q = lo; q <= hi; ++q) sum += env[q];
        sm[f] = sum / double(hi - lo + 1);
    }
    const double prom = 14.0 - 12.0 * std::clamp(sensitivity, 0.0, 1.0);
    const size_t gap = std::max<size_t>(1, minGapFrames / hop);
    // the peaks: the highest point within +-40 ms, above -50 dBFS
    std::vector<size_t> peaks;
    for (size_t f = 0; f < nf; ++f) {
        if (sm[f] < -50.0) continue;
        const size_t lo = f >= 8 ? f - 8 : 0, hi = std::min(nf - 1, f + 8);
        bool top = true;
        for (size_t q = lo; q <= hi && top; ++q) if (q != f && (sm[q] > sm[f] || (sm[q] == sm[f] && q < f))) top = false;
        if (top) peaks.push_back(f);
    }
    if (peaks.empty()) return out;
    // accept the peaks that are separated from the one before by a dip of 'prom' dB
    std::vector<size_t> acc{peaks[0]};
    std::vector<size_t> valley{0};
    for (size_t k = 1; k < peaks.size(); ++k) {
        const size_t p = peaks[k], q = acc.back();
        size_t v = q;
        for (size_t f = q; f <= p; ++f) if (sm[f] < sm[v]) v = f;
        if (p - q >= gap && std::min(sm[p], sm[q]) - sm[v] >= prom) { acc.push_back(p); valley.push_back(v); }
        else if (sm[p] > sm[q]) { acc.back() = p; }   // the same syllable: the higher peak stands for it
    }
    // where the first syllable begins: back from its peak until the level is 12 dB lower
    size_t first = acc[0];
    while (first > 0 && sm[first - 1] > sm[acc[0]] - 12.0) --first;
    out.push_back(first * hop);
    for (size_t k = 1; k < acc.size(); ++k) out.push_back(valley[k] * hop + win / 2);
    return out;
}

std::vector<PitchFrame> trackPitch(const float* in, size_t frames, size_t hop) {
    std::vector<PitchFrame> out;
    if (!in || frames < 4096 || hop == 0) return out;
    // work at 22.05 kHz (average of two frames): a quarter of the work, and nothing above 1 kHz is needed
    const size_t n2 = frames / 2;
    std::vector<float> x(n2);
    for (size_t i = 0; i < n2; ++i) x[i] = 0.25f * (in[4 * i] + in[4 * i + 1] + in[4 * i + 2] + in[4 * i + 3]);
    constexpr size_t W = 1024;
    const double sr = kRate / 2;
    const size_t tauMin = size_t(sr / 1000.0), tauMax = size_t(sr / 70.0);
    std::vector<double> d(tauMax + 2), cm(tauMax + 2);
    for (size_t centre = 2048; centre + 2048 <= frames; centre += hop) {
        PitchFrame pf; pf.frame = centre;
        const size_t c2 = centre / 2, s0 = c2 - W / 2;   // the window starts here; it needs W + tauMax samples
        if (s0 + W + tauMax >= n2) { out.push_back(pf); continue; }
        double energy = 0;
        for (size_t j = 0; j < W; ++j) energy += double(x[s0 + j]) * x[s0 + j];
        if (energy / double(W) < 1e-6) { out.push_back(pf); continue; }   // below -60 dBFS rms: silence
        for (size_t tau = 1; tau <= tauMax; ++tau) {
            double sum = 0;
            for (size_t j = 0; j < W; ++j) { const double df = double(x[s0 + j]) - x[s0 + j + tau]; sum += df * df; }
            d[tau] = sum;
        }
        double run = 0;
        cm[0] = 1;
        for (size_t tau = 1; tau <= tauMax; ++tau) { run += d[tau]; cm[tau] = run > 0 ? d[tau] * double(tau) / run : 1.0; }
        size_t best = 0;
        for (size_t tau = std::max<size_t>(tauMin, 2); tau < tauMax; ++tau)
            if (cm[tau] < 0.15) { while (tau + 1 < tauMax && cm[tau + 1] < cm[tau]) ++tau; best = tau; break; }
        if (best == 0) {
            double lowest = 1e9;
            for (size_t tau = std::max<size_t>(tauMin, 2); tau < tauMax; ++tau) if (cm[tau] < lowest) { lowest = cm[tau]; best = tau; }
        }
        if (best < 2 || best + 1 > tauMax) { out.push_back(pf); continue; }
        // parabolic interpolation around the minimum
        const double a = cm[best - 1], b = cm[best], c = cm[best + 1];
        const double den = a - 2 * b + c;
        const double shift = std::fabs(den) > 1e-12 ? 0.5 * (a - c) / den : 0.0;
        const double tau = double(best) + std::clamp(shift, -1.0, 1.0);
        pf.confidence = std::clamp(1.0 - b, 0.0, 1.0);
        if (pf.confidence >= 0.8) pf.midi = 69.0 + 12.0 * std::log2(sr / tau / 440.0);
        out.push_back(pf);
    }
    return out;
}

std::vector<PitchSegment> segmentPitch(const std::vector<PitchFrame>& fr, size_t hop, double split, size_t minFrames) {
    // A note ends when the pitch has left the average of the last ~270 ms by more than 'split' for four frames in a row, so that the swing of a
    // vibrato (up to a semitone from top to bottom) does not cut a note into pieces but a new note does. The new note begins at the first frame
    // that left.
    std::vector<PitchSegment> out;
    std::vector<double> cur;
    std::vector<const PitchFrame*> pend;
    size_t start = 0, last = 0;
    auto median = [](std::vector<double> v) { std::nth_element(v.begin(), v.begin() + long(v.size() / 2), v.end()); return v[v.size() / 2]; };
    auto close = [&]() {
        if (!cur.empty() && last + hop - start >= minFrames) { PitchSegment sg; sg.start = start; sg.end = last + hop; sg.midi = median(cur); out.push_back(sg); }
        cur.clear(); pend.clear();
    };
    auto reference = [&]() {
        const size_t n = std::min<size_t>(24, cur.size());
        double sum = 0;
        for (size_t i = cur.size() - n; i < cur.size(); ++i) sum += cur[i];
        return sum / double(n);
    };
    for (const PitchFrame& f : fr) {
        if (f.midi <= 0) { close(); continue; }
        if (!cur.empty() && f.frame > last + hop * 2) close();
        if (cur.empty()) { start = f.frame - hop / 2; cur.push_back(f.midi); last = f.frame; continue; }
        if (std::fabs(f.midi - reference()) > split) {
            pend.push_back(&f);
            if (pend.size() >= 4) {
                // four frames away: a new note, which began at the first of them
                const size_t firstAway = pend.front()->frame;
                last = pend.front()->frame - hop;   // the old note ended before it
                const std::vector<const PitchFrame*> moved = pend;
                pend.clear();
                if (!cur.empty() && last + hop - start >= minFrames) { PitchSegment sg; sg.start = start; sg.end = last + hop; sg.midi = median(cur); out.push_back(sg); }
                cur.clear();
                start = firstAway - hop / 2;
                for (const PitchFrame* q : moved) { cur.push_back(q->midi); last = q->frame; }
            }
            continue;
        }
        for (const PitchFrame* q : pend) cur.push_back(q->midi);   // a short excursion: part of the note
        pend.clear();
        cur.push_back(f.midi);
        last = f.frame;
    }
    close();
    return out;
}

}  // namespace dsp
