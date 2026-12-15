#pragma once

#include <Geode/cocos/platform/CCGL.h>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace paimon::obs {

struct WebcamDeviceInfo {
    std::string id;
    std::string name;
};

// Cross-platform webcam capture -> OpenGL texture
// (Windows Media Foundation / macOS & iOS AVCaptureSession).
class ObsWebcamSource {
public:
    ObsWebcamSource() = default;
    ~ObsWebcamSource();

    ObsWebcamSource(ObsWebcamSource const&) = delete;
    ObsWebcamSource& operator=(ObsWebcamSource const&) = delete;

    static std::vector<WebcamDeviceInfo> enumerateCameras();

    bool start(std::string const& deviceId = "");
    void stop();
    void shutdown();

    bool isRunning() const { return m_running.load(std::memory_order_acquire); }

    // Upload newest frame to GL texture on GL thread and return handle.
    GLuint uploadAndGetTexture(int& outW, int& outH);
    void releaseGL(bool deleteHandles = true);

private:
    void captureLoop(std::string deviceId);

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_stopRequested{false};
    std::thread m_thread;
#if defined(GEODE_IS_MACOS) || defined(GEODE_IS_IOS)
    void* m_appleHandle = nullptr;
#endif

    std::mutex m_frameMutex;
    std::vector<uint8_t> m_latestRgba;
    std::vector<uint8_t> m_uploadScratch;
    int m_frameW = 0;
    int m_frameH = 0;
    bool m_dirty = false;

    void const* m_glContextToken = nullptr;
    GLuint m_glTex = 0;
    int m_texW = 0;
    int m_texH = 0;
};

} // namespace paimon::obs
