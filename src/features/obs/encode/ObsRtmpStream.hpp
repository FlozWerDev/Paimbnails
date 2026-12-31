#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <cctype>
#include <vector>

namespace paimon::obs {

class ObsRtmpStream {
public:
    ObsRtmpStream();
    ~ObsRtmpStream();

    ObsRtmpStream(ObsRtmpStream const&) = delete;
    ObsRtmpStream& operator=(ObsRtmpStream const&) = delete;

    bool start(
        std::string const& serverUrl,
        std::string const& streamKey,
        bool autoReconnect,
        int maxRetryCount
    );
    void stop();

    void setVideoConfig(std::vector<uint8_t> avcConfigRecord);
    void setAudioConfig(std::vector<uint8_t> audioSpecificConfig);
    void pushVideoPacket(bool keyFrame, int64_t ptsUs, std::vector<uint8_t> avccPayload);
    void pushAudioPacket(int64_t ptsUs, std::vector<uint8_t> rawAacPayload);

    bool isConnected() const;
    bool isReconnecting() const;
    int reconnectAttempts() const;
    std::string lastError() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace paimon::obs
