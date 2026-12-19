// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Stretch.h"

#include <algorithm>
#include <cmath>
#include <complex>

namespace dsp {

std::vector<float> timeStretch(const float* in, size_t frames, double stretch) {
    if (frames == 0) return {};
    stretch = std::clamp(stretch, 0.25, 4.0);
    if (std::fabs(stretch - 1.0) < 1e-3) return std::vector<float>(in, in + frames * 2);

    constexpr int N = 2048, H = N / 2, kTol = 384;   // window, hop and search tolerance (samples)
    const size_t outFrames = size_t(std::llround(double(frames) * stretch));
    const size_t pad = size_t(N + kTol);

    // Pad both ends with silence so every candidate window stays in range.
    std::vector<float> src((frames + 2 * pad) * 2, 0.f);
    std::copy(in, in + frames * 2, src.begin() + std::ptrdiff_t(pad * 2));
    std::vector<float> mono(frames + 2 * pad);
    for (size_t i = 0; i < mono.size(); ++i) mono[i] = 0.5f * (src[2 * i] + src[2 * i + 1]);

    std::vector<float> win(N);
    for (int i = 0; i < N; ++i) win[size_t(i)] = 0.5f * (1.f - float(std::cos(2.0 * 3.14159265358979 * i / N)));

    std::vector<float> out((outFrames + N) * 2, 0.f);
    const double ha = double(H) / stretch;   // analysis hop
    const long maxStart = long(mono.size()) - N - 1;
    long prev = long(pad);

    for (size_t m = 0; m * H < outFrames; ++m) {
        const long ideal = long(pad) + long(std::llround(double(m) * ha));
        long pos = std::clamp(ideal, 0L, maxStart);
        if (m > 0) {
            // Pick the candidate whose start best continues the previous segment's natural successor.
            const long ref = prev + H;
            const long lo = std::max(0L, pos - kTol), hi = std::min(maxStart, pos + kTol);
            double best = -1e30;
            long bestPos = pos;
            for (long c = lo; c <= hi; c += 2) {
                double s = 0, e = 1e-9;
                for (int i = 0; i < H; i += 4) {
                    s += double(mono[size_t(ref + i)]) * mono[size_t(c + i)];
                    e += double(mono[size_t(c + i)]) * mono[size_t(c + i)];
                }
                const double score = s / std::sqrt(e);
                if (score > best) { best = score; bestPos = c; }
            }
            pos = bestPos;
        }
        const size_t o = m * H;
        for (int i = 0; i < N; ++i) {
            const float w = (m == 0 && i < H) ? 1.f : win[size_t(i)];   // no fade-in on the very first segment
            out[(o + size_t(i)) * 2] += src[size_t(pos + i) * 2] * w;
            out[(o + size_t(i)) * 2 + 1] += src[size_t(pos + i) * 2 + 1] * w;
        }
        prev = pos;
    }
    out.resize(outFrames * 2);
    return out;
}

std::vector<float> resample(const std::vector<float>& in, double rate) {
    const size_t n = in.size() / 2;
    if (n < 2 || std::fabs(rate - 1.0) < 1e-6) return in;
    const size_t outN = size_t(double(n) / rate);
    std::vector<float> out(outN * 2);
    for (size_t i = 0; i < outN; ++i) {
        const double x = double(i) * rate;
        const size_t i0 = std::min(size_t(x), n - 1), i1 = std::min(i0 + 1, n - 1);
        const float fr = float(x - double(i0));
        for (int c = 0; c < 2; ++c) out[2 * i + size_t(c)] = in[2 * i0 + size_t(c)] * (1.f - fr) + in[2 * i1 + size_t(c)] * fr;
    }
    return out;
}

std::vector<float> flex(const float* in, size_t frames, double durationRatio, double semitones) {
    const double p = std::pow(2.0, semitones / 12.0);
    std::vector<float> stretched = timeStretch(in, frames, durationRatio * p);
    return std::fabs(semitones) < 0.01 ? stretched : resample(stretched, p);
}

namespace {

using cplx = std::complex<double>;

/// In-place radix-2 FFT (a.size() a power of two); 'inverse' includes the 1/N.
void fft(std::vector<cplx>& a, bool inverse) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const double ang = 2.0 * 3.14159265358979323846 / double(len) * (inverse ? 1 : -1);
        const cplx wl(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            cplx w(1);
            for (size_t k = 0; k < len / 2; ++k) {
                const cplx u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v; a[i + k + len / 2] = u - v;
                w *= wl;
            }
        }
    }
    if (inverse) for (cplx& c : a) c /= double(n);
}

/// The smooth spectral envelope (N/2 + 1 values) of a spectrum: the log magnitude with everything above quefrency 'lifter' removed.
std::vector<double> cepstralEnvelope(const std::vector<cplx>& spec, int lifter) {
    const size_t n = spec.size();
    std::vector<cplx> c(n);
    for (size_t k = 0; k < n; ++k) c[k] = std::log(std::abs(spec[k]) + 1e-9);
    fft(c, true);                                        // the real cepstrum
    for (size_t q = size_t(lifter) + 1; q + size_t(lifter) < n; ++q) c[q] = 0;   // keep 0 .. lifter and the mirrored end
    fft(c, false);
    std::vector<double> env(n / 2 + 1);
    for (size_t k = 0; k <= n / 2; ++k) env[k] = std::exp(c[k].real());
    return env;
}

}  // namespace

std::vector<float> shiftPitchFormant(const float* in, size_t frames, double semitones) {
    std::vector<float> y = flex(in, frames, 1.0, semitones);
    y.resize(frames * 2, 0.f);
    if (std::fabs(semitones) < 0.01 || frames < 4096) return y;
    constexpr size_t N = 2048, H = 512;
    constexpr int kLifter = 40;
    std::vector<double> win(N);
    for (size_t i = 0; i < N; ++i) win[i] = 0.5 - 0.5 * std::cos(2.0 * 3.14159265358979323846 * (double(i) + 0.5) / double(N));
    std::vector<float> out(frames * 2, 0.f);
    for (int c = 0; c < 2; ++c) {
        std::vector<double> acc(frames + N, 0.0), wsum(frames + N, 0.0);
        for (size_t pos = 0; pos < frames + N; pos += H) {
            // frame 'pos' covers samples pos - N .. pos - 1 + ... shifted so that the first and the last samples are covered by full windows
            const long start = long(pos) - long(N) + long(H);
            std::vector<cplx> X(N), Y(N);
            for (size_t i = 0; i < N; ++i) {
                const long k = start + long(i);
                const bool ok = k >= 0 && k < long(frames);
                X[i] = ok ? double(in[size_t(k) * 2 + size_t(c)]) * win[i] : 0.0;
                Y[i] = ok ? double(y[size_t(k) * 2 + size_t(c)]) * win[i] : 0.0;
            }
            fft(X, false); fft(Y, false);
            const auto ex = cepstralEnvelope(X, kLifter), ey = cepstralEnvelope(Y, kLifter);
            for (size_t k = 0; k <= N / 2; ++k) {
                const double g = std::clamp(ex[k] / std::max(ey[k], 1e-9), 0.25, 4.0);
                Y[k] *= g;
                if (k > 0 && k < N / 2) Y[N - k] = std::conj(Y[k]);
            }
            fft(Y, true);
            for (size_t i = 0; i < N; ++i) {
                const long k = start + long(i);
                if (k < 0 || k >= long(frames)) continue;
                acc[size_t(k)] += Y[i].real() * win[i];
                wsum[size_t(k)] += win[i] * win[i];
            }
        }
        for (size_t i = 0; i < frames; ++i) out[i * 2 + size_t(c)] = wsum[i] > 1e-6 ? float(acc[i] / wsum[i]) : y[i * 2 + size_t(c)];
    }
    return out;
}

}  // namespace dsp
