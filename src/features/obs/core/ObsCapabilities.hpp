#pragma once

#include "ObsConfig.hpp"
#include <string>
#include <vector>

namespace paimon::obs {

struct ObsPlatformCaps {
    bool supportsFfmpeg = false;
    bool supportsNativeEncoder = false;
    bool supportsStreaming = false;
    bool supportsReplayBuffer = false;
    bool supportsMicCapture = false;
    bool supportsDesktopAudio = false;
    bool supportsWebcam = false;
    bool supportsMultiTrackAudio = false;

    std::string platformName;
    std::string nativeEncoderLabel;
    std::string micBackendLabel;

    std::vector<EncoderBackend> platformEncoders() const;
};

ObsPlatformCaps const& platformCaps();

} // namespace paimon::obs
