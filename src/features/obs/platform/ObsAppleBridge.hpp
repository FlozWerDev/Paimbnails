#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace paimon::obs {

struct AppleAudioDevice {
    std::string id;
    std::string name;
};

struct AppleCameraDevice {
    std::string id;
    std::string name;
};

// Returns current OpenGL context pointer on macOS (CGL) / iOS (EAGL).
void const* appleCurrentGlContextToken();

// TCC kills the process if a usage description is missing from the host
// Info.plist; a mod cannot add those keys, so capture is refused up front.
bool appleHasMicrophonePermissionDescription();
bool appleHasCameraPermissionDescription();

// AudioQueue / CoreAudio mic capture
std::vector<AppleAudioDevice> appleEnumerateAudioInputs();
using AppleMicSamplesCallback = std::function<void(float const* interleavedStereo, size_t frames)>;
void* appleStartMicCapture(std::string const& deviceId, AppleMicSamplesCallback cb);
void appleStopMicCapture(void* handle);

// AVCaptureSession webcam capture
std::vector<AppleCameraDevice> appleEnumerateCameras();
using AppleCameraFrameCallback = std::function<void(uint8_t const* rgba, int w, int h)>;
void* appleStartWebcamCapture(std::string const& deviceId, AppleCameraFrameCallback cb);
void appleStopWebcamCapture(void* handle);

// AVAssetWriter + VideoToolbox H.264/HEVC + AAC native encoder
class AppleAssetWriterEncoder {
public:
    AppleAssetWriterEncoder() = default;
    ~AppleAssetWriterEncoder();

    AppleAssetWriterEncoder(AppleAssetWriterEncoder const&) = delete;
    AppleAssetWriterEncoder& operator=(AppleAssetWriterEncoder const&) = delete;

    bool start(
        std::filesystem::path const& outPath,
        int width,
        int height,
        int fps,
        int bitrateKbps,
        int audioBitrateKbps,
        bool useHevc,
        bool isMov
    );
    bool pushNv12Frame(uint8_t const* nv12Data, int width, int height, double ptsSec);
    bool pushPcmFloat(float const* interleavedStereo, size_t frames, double ptsSec);
    void stop();

    uint64_t outputBytes() const;
    std::string lastError() const { return m_lastError; }

private:
    void* m_impl = nullptr;
    std::filesystem::path m_outPath;
    std::string m_lastError;
    int m_width = 0;
    int m_height = 0;
    int m_fps = 60;
    bool m_active = false;
};

} // namespace paimon::obs
