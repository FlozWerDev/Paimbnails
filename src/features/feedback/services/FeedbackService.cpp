#include "../../../utils/FilesystemPath.hpp"
#include "FeedbackService.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../utils/HttpClient.hpp"
#include "../../../utils/ImageConverter.hpp"
#include "../../../utils/ImageLoadHelper.hpp"
#include "../../../utils/RenderTexture.hpp"
#include "../../../utils/Utf8Cut.hpp"

#include <Geode/binding/GJAccountManager.hpp>
#include <Geode/binding/GameManager.hpp>
#include <Geode/binding/GJGameLevel.hpp>
#include <Geode/binding/LevelEditorLayer.hpp>
#include <Geode/binding/PlayLayer.hpp>
#include <Geode/utils/file.hpp>
#include <Geode/utils/string.hpp>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <iomanip>
#include <sstream>

using namespace geode::prelude;
using namespace cocos2d;

namespace paimon::feedback {

namespace {

constexpr int kMaxDim = ImageLoadHelper::kMaxImageDim;

void flipVerticalInPlace(uint8_t* data, int width, int height) {
    int const rowSize = width * 4;
    std::vector<uint8_t> tmp(rowSize);
    for (int y = 0; y < height / 2; ++y) {
        uint8_t* top = data + static_cast<size_t>(y) * rowSize;
        uint8_t* bot = data + static_cast<size_t>(height - 1 - y) * rowSize;
        std::memcpy(tmp.data(), top, rowSize);
        std::memcpy(top, bot, rowSize);
        std::memcpy(bot, tmp.data(), rowSize);
    }
}

void forceAlphaOpaque(uint8_t* data, size_t bytes) {
    for (size_t i = 3; i < bytes; i += 4) data[i] = 255;
}

std::string timestampForFile() {
    auto now = std::chrono::system_clock::now();
    std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tmBuf{};
#ifdef GEODE_IS_WINDOWS
    localtime_s(&tmBuf, &tt);
#else
    localtime_r(&tt, &tmBuf);
#endif
    std::ostringstream out;
    out << std::put_time(&tmBuf, "%Y%m%d-%H%M%S");
    return out.str();
}

std::string normalizeCategory(std::string raw) {
    geode::utils::string::trimIP(raw);
    std::transform(raw.begin(), raw.end(), raw.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (raw == "bug" || raw == "idea" || raw == "ui" || raw == "other") return raw;
    return "in-game";
}

FeedbackMeta collectMeta() {
    FeedbackMeta meta;
    if (auto* gm = GameManager::get()) {
        meta.username = gm->m_playerName;
    }
    if (auto* am = GJAccountManager::get()) {
        meta.accountID = am->m_accountID;
    }
    if (auto* pl = PlayLayer::get()) {
        meta.scene = "play";
        if (auto* level = pl->m_level) {
            meta.levelName = level->m_levelName;
            meta.levelID = level->m_levelID.value();
        }
    } else if (auto* ed = LevelEditorLayer::get()) {
        meta.scene = "editor";
        if (auto* level = ed->m_level) {
            meta.levelName = level->m_levelName;
            meta.levelID = level->m_levelID.value();
        }
    } else {
        meta.scene = "menu";
    }
    return meta;
}

} // namespace

FeedbackMeta collectCurrentMeta() {
    return collectMeta();
}

FeedbackShot captureScreen() {
    FeedbackShot shot;

    auto* director = CCDirector::get();
    auto* view = director ? director->getOpenGLView() : nullptr;
    auto* scene = director ? director->getRunningScene() : nullptr;
    if (!director || !view || !scene) return shot;
    if (paimon::isRuntimeShuttingDown()) return shot;

    auto frame = view->getFrameSize();
    float wF = std::max(1.f, frame.width);
    float hF = std::max(1.f, frame.height);
    float const longest = std::max(wF, hF);
    if (longest > static_cast<float>(kMaxDim)) {
        float const scale = static_cast<float>(kMaxDim) / longest;
        wF = std::round(wF * scale);
        hF = std::round(hF * scale);
    }
    int const w = std::max(1, static_cast<int>(wF));
    int const h = std::max(1, static_cast<int>(hF));

    RenderTexture rt(static_cast<uint32_t>(w), static_cast<uint32_t>(h));
    if (!rt.isValid() || !rt.begin()) return shot;

    scene->visit();
    rt.end();

    auto data = rt.getData();
    if (!data) return shot;

    size_t const bytes = static_cast<size_t>(w) * h * 4;
    auto rgba = std::shared_ptr<uint8_t>(new uint8_t[bytes], std::default_delete<uint8_t[]>());
    std::memcpy(rgba.get(), data.get(), bytes);
    // readback is bottom-up; the texture + export paths expect top-down rows.
    flipVerticalInPlace(rgba.get(), w, h);
    forceAlphaOpaque(rgba.get(), bytes);

    auto loaded = ImageLoadHelper::createFromRGBA(rgba.get(), w, h, /*copyBuffer=*/false);
    if (!loaded.success || !loaded.texture) return shot;
    loaded.texture->setAntiAliasTexParameters();

    shot.texture = geode::Ref<CCTexture2D>::adopt(loaded.texture);
    shot.rgba = std::move(rgba);
    shot.width = w;
    shot.height = h;
    shot.valid = true;
    return shot;
}

std::filesystem::path outboxDir() {
    return paimon::paths::toStdPath(Mod::get()->getSaveDir()) / "feedback_outbox";
}

void submit(
    FeedbackSubmission const& submission,
    SubmitCallback callback
) {
    std::string const category = normalizeCategory(submission.category);
    bool const attachImage = submission.includeImage && !submission.imageBytes.empty();
    std::string const ext = submission.imageExt.empty() ? "webp" : submission.imageExt;
    std::string const mime = submission.imageMime.empty() ? "image/webp" : submission.imageMime;
    std::string const modVersion = Mod::get()->getVersion().toVString();

    // always archive locally first: a failed post must not eat the report.
    std::filesystem::path dir;
    try {
        dir = outboxDir() / timestampForFile();
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        if (!ec) {
            if (attachImage) {
                auto res = geode::utils::file::writeBinary(
                    paimon::paths::toSdkPath(dir / ("screenshot." + ext)),
                    submission.imageBytes
                );
                if (res.isErr()) {
                    log::warn("[Feedback] Could not archive screenshot: {}", res.unwrapErr());
                }
            }
            matjson::Value json = matjson::makeObject({
                {"category", category},
                {"message", submission.message},
                {"username", submission.meta.username},
                {"accountID", submission.meta.accountID},
                {"levelName", submission.meta.levelName},
                {"levelID", submission.meta.levelID},
                {"scene", submission.meta.scene},
                {"hasImage", attachImage},
                {"imageFormat", attachImage ? ext : std::string()},
                {"annotationsCount", submission.annotationsCount},
                {"modVersion", modVersion},
                {"createdAt", timestampForFile()},
            });
            auto res = geode::utils::file::writeString(
                paimon::paths::toSdkPath(dir / "feedback.json"),
                json.dump(4)
            );
            if (res.isErr()) {
                log::warn("[Feedback] Could not archive report: {}", res.unwrapErr());
                dir.clear();
            }
        } else {
            dir.clear();
        }
    } catch (std::exception const& e) {
        log::warn("[Feedback] Archive failed: {}", e.what());
        dir.clear();
    }

    std::string const scene = submission.meta.scene.empty() ? "mod" : submission.meta.scene;
    std::string title = submission.meta.levelID > 0 && !submission.meta.levelName.empty()
        ? fmt::format("[{}] {} - {} #{}", category, scene, submission.meta.levelName, submission.meta.levelID)
        : fmt::format("[{}] Feedback ({})", category, scene);
    paimon::utf8::clampToLimit(title, 160);

    std::string description = submission.message;
    geode::utils::string::trimIP(description);
    paimon::utf8::clampToLimit(description, 4000);

    std::string username = submission.meta.username;
    geode::utils::string::trimIP(username);
    paimon::utf8::clampToLimit(username, 40);

    std::string levelName = submission.meta.levelName;
    paimon::utf8::clampToLimit(levelName, 120);

    std::string archivedDir = dir.empty() ? std::string() : paimon::paths::toUtf8(dir);
    auto handleResult = [callback = std::move(callback), archivedDir](bool ok, std::string const& resp) mutable {
        if (ok) {
            auto parsed = matjson::parse(resp);
            if (parsed.isOk() && parsed.unwrap().isObject() && parsed.unwrap().contains("success")) {
                ok = parsed.unwrap()["success"].asBool().unwrapOr(true);
            }
        }
        if (ok) {
            if (callback) callback(true, "ok");
            return;
        }
        log::warn("[Feedback] Submit failed: {}",
            resp.empty() ? std::string("no body") : resp);
        if (callback) {
            callback(false, archivedDir);
        }
    };

    if (attachImage) {
        std::vector<std::pair<std::string, std::string>> fields = {
            {"type", category},
            {"category", category},
            {"title", title},
            {"description", description},
            {"username", username},
            {"accountID", std::to_string(submission.meta.accountID)},
            {"scene", scene},
            {"levelID", std::to_string(submission.meta.levelID)},
            {"levelName", levelName},
            {"modVersion", modVersion},
            {"annotationsCount", std::to_string(submission.annotationsCount)},
        };
        HttpClient::get().uploadMultipart(
            "/api/feedback/submit",
            fields,
            "image",
            "screenshot." + ext,
            submission.imageBytes,
            mime,
            std::move(handleResult)
        );
    } else {
        matjson::Value payload = matjson::makeObject({
            {"type", category},
            {"category", category},
            {"title", title},
            {"description", description},
            {"username", username},
            {"accountID", submission.meta.accountID},
            {"scene", scene},
            {"levelID", submission.meta.levelID},
            {"levelName", levelName},
            {"modVersion", modVersion},
            {"annotationsCount", submission.annotationsCount},
        });
        HttpClient::get().postWithoutModCode(
            "/api/feedback/submit",
            payload.dump(matjson::NO_INDENTATION),
            std::move(handleResult),
            20
        );
    }
}

} // namespace paimon::feedback
