#pragma once

#include "../core/ObsConfig.hpp"
#include "ObsAudioDsp.hpp"
#include <Geode/fmod/fmod.hpp>

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace paimon::obs {

struct AudioDeviceInfo {
    std::string id;
    std::string name;
};

// Per-session audio tap. The engine mixes once and fans the result out to
// every active tap, so a recording and a stream can consume the same PCM
// without competing for the single-producer capture rings.
class ObsAudioConsumer {
public:
    size_t popMixedStereo(float* outInterleaved, size_t maxFrames);
    size_t popSeparateTracks(
        float* outMix,
        float* outGame,
        float* outMic,
        float* outDesktop,
        size_t maxFrames
    );

private:
    friend class ObsAudioEngine;
    AudioSpscRing m_mixRing{48000};
    AudioSpscRing m_gameRing{48000};
    AudioSpscRing m_micRing{48000};
    AudioSpscRing m_desktopRing{48000};
};

// Captures GD Game Audio (via FMOD Master DSP tap), Microphone (WASAPI / AAudio / CoreAudio),
// and System/Desktop Loopback (WASAPI), providing real-time VU meters, attack/hold/release
// vocal noise gate + compressor, soft limiter, audio sync delay, 32-band spectrum, and
// mixed or multi-track 48kHz stereo float PCM.
class ObsAudioEngine {
public:
    ObsAudioEngine() = default;
    ~ObsAudioEngine();

    ObsAudioEngine(ObsAudioEngine const&) = delete;
    ObsAudioEngine& operator=(ObsAudioEngine const&) = delete;

    static std::vector<AudioDeviceInfo> enumerateInputDevices();

    bool start(ObsAudioConfig const& cfg);
    void stop();
    void updateConfig(ObsAudioConfig const& cfg);
    void setPushToTalkActive(bool active);
    void setMeteringOnly(bool meteringOnly);

    bool isRunning() const { return m_running.load(std::memory_order_acquire); }

    std::shared_ptr<ObsAudioConsumer> createConsumer();
    void removeConsumer(std::shared_ptr<ObsAudioConsumer> const& consumer);

    float gamePeakDb() const { return m_gamePeakDb.load(std::memory_order_relaxed); }
    float micPeakDb() const { return m_micPeakDb.load(std::memory_order_relaxed); }
    float desktopPeakDb() const { return m_desktopPeakDb.load(std::memory_order_relaxed); }
    std::array<float, 32> spectrumSnapshot() const;

    void shutdown();

private:
    void startMixer();
    void stopMixer();
    void mixerLoop();
    static FMOD_RESULT F_CALLBACK fmodReadCallback(
        FMOD_DSP_STATE* dspState,
        float* inbuffer,
        float* outbuffer,
        unsigned int length,
        int inchannels,
        int* outchannels
    );

    bool attachFmodTap();
    void detachFmodTap();
    void onFmodSamples(float const* inbuffer, unsigned int frames, int inchannels);

    void startCaptureThreads();
    void stopCaptureThreads();
    void wasapiCaptureLoop(bool loopback);
    void androidMicLoop();
    void startAppleMic();
    void stopAppleMic();

    mutable std::mutex m_cfgMutex;
    ObsAudioConfig m_cfg;

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_meteringOnly{false};
    std::atomic<bool> m_pttActive{false};
    std::atomic<bool> m_stopThreads{false};
    std::atomic<bool> m_tapAttached{false};
    std::atomic<int> m_tapCallbacks{0};

    FMOD::DSP* m_tapDsp = nullptr;
    int m_fmodSampleRate = 48000;
    ContinuousStereoResampler m_fmodResampler;
    std::vector<float> m_fmodScratch;
    std::vector<float> m_fmodResampled;

    AudioSpscRing m_gameRing;
    AudioSpscRing m_micRing;
    AudioSpscRing m_desktopRing;

    std::thread m_micThread;
    std::thread m_desktopThread;
#if defined(GEODE_IS_MACOS) || defined(GEODE_IS_IOS)
    void* m_appleMicHandle = nullptr;
#endif

    std::atomic<float> m_gamePeakDb{-60.f};
    std::atomic<float> m_micPeakDb{-60.f};
    std::atomic<float> m_desktopPeakDb{-60.f};

    VocalNoiseGate m_micGate;
    AudioDelayLine m_gameDelay{24000};
    AudioDelayLine m_micDelay{24000};
    AudioDelayLine m_desktopDelay{24000};

    std::vector<float> m_mixGameBuf;
    std::vector<float> m_mixMicBuf;
    std::vector<float> m_mixDeskBuf;
    std::vector<float> m_outMixBuf;
    std::vector<float> m_outGameBuf;
    std::vector<float> m_outMicBuf;
    std::vector<float> m_outDeskBuf;

    std::thread m_mixerThread;
    std::atomic<bool> m_mixerStop{false};
    std::mutex m_consumersMutex;
    std::vector<std::shared_ptr<ObsAudioConsumer>> m_consumers;

    mutable std::mutex m_specMutex;
    std::array<float, 32> m_spectrum{};
};

} // namespace paimon::obs
