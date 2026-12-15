#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <vector>

namespace paimon::obs {

// Lock-free Single-Producer Single-Consumer interleaved stereo float ring buffer.
class AudioSpscRing {
public:
    explicit AudioSpscRing(size_t capacityFrames = 48000 * 2)
        : m_buf((std::max<size_t>(capacityFrames, 16) + 1) * 2, 0.f)
        , m_capSlots(std::max<size_t>(capacityFrames, 16) + 1) {}

    // Only call when producer & consumer are stopped.
    void clear() {
        m_readIdx.store(0, std::memory_order_release);
        m_writeIdx.store(0, std::memory_order_release);
    }

    size_t capacityFrames() const { return m_capSlots - 1; }

    size_t availableFrames() const {
        size_t const w = m_writeIdx.load(std::memory_order_acquire);
        size_t const r = m_readIdx.load(std::memory_order_acquire);
        return (w >= r) ? (w - r) : (m_capSlots - (r - w));
    }

    size_t push(float const* interleavedStereo, size_t frames) {
        if (!interleavedStereo || frames == 0 || m_capSlots < 2) return 0;
        size_t const w = m_writeIdx.load(std::memory_order_relaxed);
        size_t const r = m_readIdx.load(std::memory_order_acquire);
        size_t const freeSlots = (r > w) ? (r - w - 1) : (m_capSlots - (w - r) - 1);
        size_t const toWrite = std::min(frames, freeSlots);
        if (toWrite == 0) return 0;

        size_t const first = std::min(toWrite, m_capSlots - w);
        std::memcpy(&m_buf[w * 2], interleavedStereo, first * 2 * sizeof(float));
        if (toWrite > first) {
            std::memcpy(&m_buf[0], interleavedStereo + first * 2, (toWrite - first) * 2 * sizeof(float));
        }
        m_writeIdx.store((w + toWrite) % m_capSlots, std::memory_order_release);
        return toWrite;
    }

    size_t pop(float* outInterleavedStereo, size_t maxFrames) {
        if (!outInterleavedStereo || maxFrames == 0 || m_capSlots < 2) return 0;
        size_t const r = m_readIdx.load(std::memory_order_relaxed);
        size_t const w = m_writeIdx.load(std::memory_order_acquire);
        size_t const avail = (w >= r) ? (w - r) : (m_capSlots - (r - w));
        size_t const toRead = std::min(maxFrames, avail);
        if (toRead == 0) return 0;

        size_t const first = std::min(toRead, m_capSlots - r);
        std::memcpy(outInterleavedStereo, &m_buf[r * 2], first * 2 * sizeof(float));
        if (toRead > first) {
            std::memcpy(outInterleavedStereo + first * 2, &m_buf[0], (toRead - first) * 2 * sizeof(float));
        }
        m_readIdx.store((r + toRead) % m_capSlots, std::memory_order_release);
        return toRead;
    }

    // Consumer-only trim to keep ring latency bounded without disturbing producer.
    size_t discardOldestKeep(size_t keepFrames) {
        size_t const r = m_readIdx.load(std::memory_order_relaxed);
        size_t const w = m_writeIdx.load(std::memory_order_acquire);
        size_t const avail = (w >= r) ? (w - r) : (m_capSlots - (r - w));
        if (avail <= keepFrames) return 0;
        size_t const drop = avail - keepFrames;
        m_readIdx.store((r + drop) % m_capSlots, std::memory_order_release);
        return drop;
    }

    // Consumer-only advance without copying, used to keep parallel tracks aligned.
    size_t skip(size_t maxFrames) {
        size_t const r = m_readIdx.load(std::memory_order_relaxed);
        size_t const w = m_writeIdx.load(std::memory_order_acquire);
        size_t const avail = (w >= r) ? (w - r) : (m_capSlots - (r - w));
        size_t const drop = std::min(maxFrames, avail);
        if (drop > 0) m_readIdx.store((r + drop) % m_capSlots, std::memory_order_release);
        return drop;
    }

private:
    std::vector<float> m_buf;
    size_t m_capSlots = 0;
    std::atomic<size_t> m_writeIdx{0};
    std::atomic<size_t> m_readIdx{0};
};

// Continuous linear stereo resampler across chunk boundaries (zero clicks/drops).
class ContinuousStereoResampler {
public:
    void reset() {
        m_phase = 0.0;
        m_prevL = 0.f;
        m_prevR = 0.f;
        m_hasPrev = false;
    }

    size_t process(
        float const* in,
        size_t inFrames,
        int inRate,
        int outRate,
        float* out,
        size_t maxOutFrames
    ) {
        if (!in || inFrames == 0 || !out || maxOutFrames == 0) return 0;
        if (inRate <= 0 || outRate <= 0 || inRate == outRate) {
            size_t const n = std::min(inFrames, maxOutFrames);
            std::memcpy(out, in, n * 2 * sizeof(float));
            m_prevL = in[(n - 1) * 2 + 0];
            m_prevR = in[(n - 1) * 2 + 1];
            m_hasPrev = true;
            m_phase = 0.0;
            return n;
        }

        double const step = static_cast<double>(inRate) / static_cast<double>(outRate);
        size_t outCount = 0;

        if (m_hasPrev) {
            while (m_phase < 0.0 && outCount < maxOutFrames) {
                float const frac = static_cast<float>(m_phase + 1.0);
                out[outCount * 2 + 0] = m_prevL * (1.f - frac) + in[0] * frac;
                out[outCount * 2 + 1] = m_prevR * (1.f - frac) + in[1] * frac;
                ++outCount;
                m_phase += step;
            }
        } else if (m_phase < 0.0) {
            m_phase = 0.0;
        }

        double const limit = static_cast<double>(inFrames - 1);
        while (m_phase < limit && outCount < maxOutFrames) {
            size_t const i0 = static_cast<size_t>(m_phase);
            size_t const i1 = i0 + 1;
            float const frac = static_cast<float>(m_phase - static_cast<double>(i0));
            out[outCount * 2 + 0] = in[i0 * 2 + 0] * (1.f - frac) + in[i1 * 2 + 0] * frac;
            out[outCount * 2 + 1] = in[i0 * 2 + 1] * (1.f - frac) + in[i1 * 2 + 1] * frac;
            ++outCount;
            m_phase += step;
        }

        m_prevL = in[(inFrames - 1) * 2 + 0];
        m_prevR = in[(inFrames - 1) * 2 + 1];
        m_hasPrev = true;
        m_phase -= static_cast<double>(inFrames);
        return outCount;
    }

private:
    double m_phase = 0.0;
    float m_prevL = 0.f;
    float m_prevR = 0.f;
    bool m_hasPrev = false;
};

// Fixed-delay stereo ring for audio-video sync offset (0 .. maxDelayFrames).
class AudioDelayLine {
public:
    explicit AudioDelayLine(size_t maxDelayFrames = 48000)
        : m_buf((maxDelayFrames + 1) * 2, 0.f)
        , m_maxDelay(maxDelayFrames) {}

    void reset() {
        std::fill(m_buf.begin(), m_buf.end(), 0.f);
        m_cursor = 0;
        m_activeDelay = 0;
    }

    void process(float* interleavedStereo, size_t frames, size_t delayFrames) {
        if (!interleavedStereo || frames == 0) return;
        size_t const clamped = std::min(delayFrames, m_maxDelay);
        if (clamped == 0 && m_activeDelay == 0) return;
        if (clamped != m_activeDelay) {
            m_activeDelay = clamped;
        }
        size_t const bufFrames = m_maxDelay + 1;
        for (size_t i = 0; i < frames; ++i) {
            m_buf[m_cursor * 2 + 0] = interleavedStereo[i * 2 + 0];
            m_buf[m_cursor * 2 + 1] = interleavedStereo[i * 2 + 1];
            size_t const readPos = (m_cursor + bufFrames - m_activeDelay) % bufFrames;
            interleavedStereo[i * 2 + 0] = m_buf[readPos * 2 + 0];
            interleavedStereo[i * 2 + 1] = m_buf[readPos * 2 + 1];
            m_cursor = (m_cursor + 1) % bufFrames;
        }
    }

private:
    std::vector<float> m_buf;
    size_t m_maxDelay = 0;
    size_t m_cursor = 0;
    size_t m_activeDelay = 0;
};

// Attack/Hold/Release vocal noise gate + optional gentle soft-knee vocal compressor.
class VocalNoiseGate {
public:
    void reset() {
        m_envelope = 0.f;
        m_holdRemaining = 0;
        m_compGain = 1.f;
    }

    void processSample(
        float& l,
        float& r,
        float threshLinear,
        int holdSamples,
        bool compressorEnabled
    ) {
        float const amp = std::max(std::abs(l), std::abs(r));
        if (amp >= threshLinear) {
            m_holdRemaining = std::max(0, holdSamples);
            m_envelope = m_envelope * 0.90f + 0.10f; // fast ~5ms attack
        } else if (m_holdRemaining > 0) {
            --m_holdRemaining;
            m_envelope = m_envelope * 0.90f + 0.10f;
        } else {
            m_envelope *= 0.9994f; // smooth ~120ms release at 48kHz
        }

        l *= m_envelope;
        r *= m_envelope;

        if (compressorEnabled && m_envelope > 0.05f) {
            float const postAmp = std::max(std::abs(l), std::abs(r));
            constexpr float kCompThresh = 0.1259f; // -18 dBFS
            float targetGain = 1.15f; // +1.2 dB presence
            if (postAmp > kCompThresh) {
                float const over = postAmp / kCompThresh;
                float const compressed = std::pow(over, 0.4f); // 2.5:1 ratio
                targetGain = (kCompThresh * compressed / postAmp) * 1.15f;
            }
            m_compGain = m_compGain * 0.985f + targetGain * 0.015f;
            l *= m_compGain;
            r *= m_compGain;
        }
    }

    float envelope() const { return m_envelope; }

private:
    float m_envelope = 0.f;
    int m_holdRemaining = 0;
    float m_compGain = 1.f;
};

} // namespace paimon::obs
