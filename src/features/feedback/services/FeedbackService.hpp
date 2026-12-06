#pragma once

#include <Geode/Geode.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace paimon::feedback {

// live-screen snapshot used as the feedback canvas. rgba is top-down.
struct FeedbackShot {
    geode::Ref<cocos2d::CCTexture2D> texture;
    std::shared_ptr<uint8_t> rgba;
    int width = 0;
    int height = 0;
    bool valid = false;
};

// main thread + live gl context only.
FeedbackShot captureScreen();

struct FeedbackMeta {
    std::string username;
    int accountID = 0;
    std::string levelName;
    int levelID = 0;
    std::string scene;
};

struct FeedbackSubmission {
    std::string category = "bug"; // "bug", "idea", "ui", "other"
    std::string message;
    std::vector<uint8_t> imageBytes;
    std::string imageMime = "image/webp";
    std::string imageExt = "webp";
    bool includeImage = true;
    int annotationsCount = 0;
    FeedbackMeta meta;
};

using SubmitCallback = geode::CopyableFunction<void(bool ok, std::string const& message)>;

// player + location info attached to a report.
FeedbackMeta collectCurrentMeta();

// posts to the worker (multipart with annotated screenshot when included, or JSON
// when text-only); always archives a local copy in <save>/feedback_outbox first.
void submit(
    FeedbackSubmission const& submission,
    SubmitCallback callback
);

std::filesystem::path outboxDir();

} // namespace paimon::feedback
