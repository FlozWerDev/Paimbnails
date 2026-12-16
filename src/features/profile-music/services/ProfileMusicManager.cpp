#include "../../../utils/FilesystemPath.hpp"
#include "ProfileMusicManager.hpp"
#include "../../audio/services/AudioContextCoordinator.hpp"
#include "../../dynamic-songs/services/DynamicSongManager.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../utils/ThreadTracker.hpp"
#include "../../../utils/Base64.hpp"
#include "../../../utils/JsonHelper.hpp"
#include "../../../core/Settings.hpp"
#include "../../../utils/AudioInterop.hpp"
#include "../../../utils/HttpClient.hpp"
#include "../../../utils/MainThreadDelay.hpp"
#include "../../../utils/MusicChannel.hpp"
#include "../../../utils/VideoThumbnailSprite.hpp"
#include "../../../video/AudioExtractor.hpp"
#include <Geode/binding/MusicDownloadManager.hpp>
#include <Geode/binding/SongInfoObject.hpp>
#include <Geode/binding/GameManager.hpp>
#include <Geode/loader/Mod.hpp>
#include <Geode/utils/string.hpp>
#include <Geode/utils/file.hpp>
#include <Geode/utils/general.hpp>
#include <algorithm>
#include <bit>
#include <memory>
#include <cmath>
#include <chrono>
#include <limits>

using namespace geode::prelude;

namespace {
constexpr auto PROFILE_MUSIC_CACHE_MAX_AGE = std::chrono::hours(24 * 30);

void releaseSound(FMOD::Sound* sound) {
    sound->release();
}

// a captured lifetime token stays valid only while its owner lives and the
// runtime is up; every async hop re-checks before touching state.
bool alive(std::shared_ptr<std::atomic<bool>> const& token) {
    return token->load(std::memory_order_acquire) && !paimon::isRuntimeShuttingDown();
}

int pcmBits(FMOD_SOUND_FORMAT format) {
    switch (format) {
        case FMOD_SOUND_FORMAT_PCM8: return 8;
        case FMOD_SOUND_FORMAT_PCM16: return 16;
        case FMOD_SOUND_FORMAT_PCM24: return 24;
        case FMOD_SOUND_FORMAT_PCM32: case FMOD_SOUND_FORMAT_PCMFLOAT: return 32;
        default: return 0;
    }
}

uint32_t readPcm32(uint8_t const* source) {
    return static_cast<uint32_t>(source[0]) | (static_cast<uint32_t>(source[1]) << 8)
        | (static_cast<uint32_t>(source[2]) << 16) | (static_cast<uint32_t>(source[3]) << 24);
}

int16_t readPcm16(uint8_t const* source) {
    auto const bits = static_cast<uint16_t>(source[0] | (static_cast<uint16_t>(source[1]) << 8));
    return std::bit_cast<int16_t>(bits);
}

std::mutex& getProfileMusicCachePruneMutex() {
    static std::mutex mutex;
    return mutex;
}

std::filesystem::path getProfileMusicCacheDirStatic() {
    return paimon::paths::toStdPath(Mod::get()->getSaveDir()) / "profile_music";
}

size_t getProfileMusicCacheMaxBytes() {
    return std::clamp<size_t>(
        paimon::settings::quality::diskCacheBytes(),
        256ull * 1024ull * 1024ull,
        1024ull * 1024ull * 1024ull
    );
}

void removeProfileMusicCachePair(std::filesystem::path const& audioPath) {
    std::error_code ec;
    std::filesystem::remove(audioPath, ec);
    auto metaPath = audioPath;
    metaPath.replace_extension(".meta");
    ec.clear();
    std::filesystem::remove(metaPath, ec);
}

void pruneProfileMusicCache() {
    std::lock_guard<std::mutex> lock(getProfileMusicCachePruneMutex());

    auto cacheDir = getProfileMusicCacheDirStatic();
    std::error_code ec;
    if (!std::filesystem::exists(cacheDir, ec)) {
        return;
    }

    struct CacheEntry {
        std::filesystem::path mp3Path;
        std::filesystem::file_time_type mtime;
        uintmax_t size = 0;
    };

    std::vector<CacheEntry> entries;
    uintmax_t totalBytes = 0;
    auto now = std::filesystem::file_time_type::clock::now();

    for (std::filesystem::directory_iterator paimonDirIt(cacheDir, ec), paimonDirEnd; !ec && paimonDirIt != paimonDirEnd; paimonDirIt.increment(ec)) {
        auto const& entry = *paimonDirIt;
        std::error_code fileEc;
        if (!entry.is_regular_file(fileEc) || fileEc || (entry.path().extension() != ".wav" && entry.path().extension() != ".mp3")) {
            continue;
        }

        std::error_code sizeEc;
        auto mp3Size = entry.file_size(sizeEc);
        if (sizeEc) {
            continue;
        }

        auto metaPath = entry.path();
        metaPath.replace_extension(".meta");
        uintmax_t totalEntrySize = mp3Size;
        if (std::filesystem::exists(metaPath, sizeEc) && !sizeEc) {
            sizeEc.clear();
            auto metaSize = std::filesystem::file_size(metaPath, sizeEc);
            if (!sizeEc) {
                totalEntrySize += metaSize;
            }
        }

        std::error_code timeEc;
        auto mtime = entry.last_write_time(timeEc);
        if (timeEc) {
            continue;
        }

        if (now - mtime > PROFILE_MUSIC_CACHE_MAX_AGE) {
            removeProfileMusicCachePair(entry.path());
            continue;
        }

        totalBytes += totalEntrySize;
        entries.push_back({entry.path(), mtime, totalEntrySize});
    }

    auto maxBytes = getProfileMusicCacheMaxBytes();
    if (totalBytes <= maxBytes) {
        return;
    }

    std::sort(entries.begin(), entries.end(), [](CacheEntry const& lhs, CacheEntry const& rhs) {
        return lhs.mtime < rhs.mtime;
    });

    for (auto const& entry : entries) {
        if (totalBytes <= maxBytes) {
            break;
        }

        removeProfileMusicCachePair(entry.mp3Path);
        totalBytes = (entry.size > totalBytes) ? 0 : (totalBytes - entry.size);
    }
}

void pruneProfileMusicCacheAsync() {
    paimon::ThreadTracker::get().spawn([] {
        geode::utils::thread::setName("PaimonProfileMusicPrune");
        if (paimon::isRuntimeShuttingDown()) return;
        pruneProfileMusicCache();
    });
}
}

static FMOD::Channel* getMainBgChannel(FMODAudioEngine* engine) {
    return paimon::audio::mainMusicChannel(engine);
}

ProfileMusicManager::ProfileMusicManager() {
    std::error_code ec;
    std::filesystem::create_directories(getCacheDir(), ec);
    // pruning walks and stats the whole cache dir; keep it off the main thread.
    pruneProfileMusicCacheAsync();
}

std::filesystem::path ProfileMusicManager::getCacheDir() {
    return getProfileMusicCacheDirStatic();
}

std::filesystem::path ProfileMusicManager::getCachePath(int accountID) {
    return getCacheDir() / fmt::format("{}.wav", accountID);
}

bool ProfileMusicManager::isCached(int accountID) {
    std::error_code ec;
    return std::filesystem::exists(getCachePath(accountID), ec);
}

void ProfileMusicManager::injectBundleConfig(int accountID, const ProfileMusicConfig& config) {
    m_configCache[accountID] = config;
    while (m_configCache.size() > MAX_CONFIG_CACHE_SIZE) {
        m_configCache.erase(m_configCache.begin());
    }
}

ProfileMusicManager::ProfileMusicConfig ProfileMusicManager::parseConfig(matjson::Value const& json) {
    ProfileMusicConfig config;
    if (!json.isObject()) {
        config.enabled = false;
        return config;
    }
    config.songID = std::max(0, paimon::json::integerOr<int>(json["songID"]));
    config.startMs = std::max(0, paimon::json::integerOr<int>(json["startMs"]));
    config.endMs = std::max(0, paimon::json::integerOr<int>(json["endMs"], config.endMs));
    config.volume = std::clamp(paimon::json::floatOr(json["volume"], config.volume), 0.f, 1.f);
    config.enabled = json["enabled"].asBool().unwrapOr(config.enabled);
    config.songName = json["songName"].asString().unwrapOr("");
    config.artistName = json["artistName"].asString().unwrapOr("");
    config.updatedAt = json["updatedAt"].asString().unwrapOr("");
    config.isCustom = json["isCustom"].asBool().unwrapOr(config.isCustom);
    return config;
}

bool ProfileMusicManager::tryGetImmediateConfig(int accountID, ProfileMusicConfig& outConfig) {
    if (auto it = m_configCache.find(accountID); it != m_configCache.end()) {
        outConfig = it->second;
        return true;
    }

    auto metaPath = getMetaPath(accountID);
    std::error_code ec;
    if (ec || !std::filesystem::exists(metaPath, ec)) {
        return false;
    }

    auto readRes = geode::utils::file::readString(paimon::paths::toSdkPath(metaPath));
    if (readRes.isErr()) return false;

    std::string content = readRes.unwrap();
    auto nlPos = content.find('\n');
    if (nlPos != std::string::npos) content = content.substr(0, nlPos);
    if (content.empty()) return false;

    std::vector<std::string> parts;
    size_t start = 0;
    while (true) {
        size_t sep = content.find('|', start);
        parts.push_back(content.substr(start, sep == std::string::npos ? std::string::npos : sep - start));
        if (sep == std::string::npos) {
            break;
        }
        start = sep + 1;
    }

    if (parts.size() != 4 && parts.size() != 5) {
        return false;
    }

    ProfileMusicConfig config;
    config.songID = geode::utils::numFromString<int>(parts[0]).unwrapOr(0);
    config.startMs = geode::utils::numFromString<int>(parts[1]).unwrapOr(0);
    config.endMs = geode::utils::numFromString<int>(parts[2]).unwrapOr(20000);
    config.updatedAt = parts[3];
    if (parts.size() == 5) {
        config.isCustom = (parts[4] == "1" || parts[4] == "true");
    }
    if (config.songID <= 0 && !config.isCustom) {
        return false;
    }

    m_configCache[accountID] = config;
    while (m_configCache.size() > MAX_CONFIG_CACHE_SIZE) {
        m_configCache.erase(m_configCache.begin());
    }

    outConfig = config;
    return true;
}

bool ProfileMusicManager::isEnabled() const {
    return Mod::get()->getSettingValue<bool>("profile-music-enabled");
}

bool ProfileMusicManager::isCrossfadeEnabled() const {
    return Mod::get()->getSavedValue<bool>("profile-music-crossfade", true);
}

float ProfileMusicManager::getFadeDurationMs() const {
    float seconds = static_cast<float>(Mod::get()->getSavedValue<double>("profile-music-fade-duration", 0.3));
    return seconds * 1000.0f;
}

void ProfileMusicManager::getProfileMusicConfig(int accountID, ConfigCallback callback) {
    std::string endpoint = fmt::format("/api/profile-music/{}", accountID);
    log::info("[ProfileMusic] Fetching config from: {}", endpoint);

    auto token = m_lifetimeToken;
    HttpClient::get().get(endpoint, [this, token, accountID, callback](bool success, std::string const& response) {
        Loader::get()->queueInMainThread([this, token, accountID, callback, success, response]() {
            if (!alive(token)) return;
            if (!success) {
                log::error("[ProfileMusic] Failed to fetch config for account {}: {}", accountID, response);
                callback(false, ProfileMusicConfig{});
                return;
            }

            log::info("[ProfileMusic] Received response for account {}: {}", accountID, response.substr(0, 200));

            auto parsed = matjson::parse(response);
            if (!parsed.isOk() || !parsed.unwrap().isObject()) {
                log::error("[ProfileMusic] Failed to parse JSON for account {}", accountID);
                callback(false, ProfileMusicConfig{});
                return;
            }

            auto const& root = parsed.unwrap();
            if (root.contains("error") || !root.contains("songID")) {
                log::warn("[ProfileMusic] No music config found for account {}", accountID);
                callback(false, ProfileMusicConfig{});
                return;
            }

            auto config = parseConfig(root);

            log::info("[ProfileMusic] Config loaded for account {}: songID={}, enabled={}", accountID, config.songID, config.enabled);

            m_configCache[accountID] = config;
            while (m_configCache.size() > MAX_CONFIG_CACHE_SIZE) {
                m_configCache.erase(m_configCache.begin());
            }
            callback(true, config);
        });
    });
}

void ProfileMusicManager::uploadFragment(int accountID, std::string const& username, std::string const& filePath,
                                          ProfileMusicConfig const& config, bool isCustom, UploadCallback callback) {
    auto token = m_lifetimeToken;
    paimon::ThreadTracker::get().spawn([this, token, filePath, accountID, username, config, isCustom, callback]() {
        geode::utils::thread::setName("PaimonProfileMusic");
        if (!alive(token)) {
            return;
        }

        auto fragmentData = extractAudioFragment(filePath, config.startMs, config.endMs);

        if (fragmentData.empty()) {
            Loader::get()->queueInMainThread([token, callback, isCustom]() {
                if (!alive(token)) {
                    return;
                }

                callback(false, isCustom ? "Could not extract audio fragment from file"
                                         : "Could not extract audio fragment");
            });
            return;
        }

        char const* tag = isCustom ? "custom fragment" : "fragment";
        log::info("[ProfileMusic] Extracted {}: {} bytes ({}ms - {}ms)",
            tag, fragmentData.size(), config.startMs, config.endMs);

        std::string base64 = paimon::base64Encode(fragmentData);
        size_t size = fragmentData.size();

        log::info("[ProfileMusic] Uploading {}: {} bytes ({} base64 chars)",
            tag, size, base64.size());

        matjson::Value payload;
        payload["accountID"] = accountID;
        payload["username"] = username;
        payload["songID"] = config.songID;
        payload["startMs"] = config.startMs;
        payload["endMs"] = config.endMs;
        payload["volume"] = config.volume;
        payload["songName"] = config.songName;
        payload["artistName"] = config.artistName;
        payload["audioData"] = base64;
        if (isCustom) payload["isCustom"] = true;

        std::string jsonData = payload.dump(matjson::NO_INDENTATION);

        if (!alive(token)) {
            return;
        }

        Loader::get()->queueInMainThread([this, token, jsonData = std::move(jsonData), accountID, isCustom, callback]() {
            if (!alive(token)) {
                return;
            }

            HttpClient::get().postWithAuth("/api/profile-music/upload", jsonData, [this, token, accountID, isCustom, callback](bool success, std::string const& response) {
                if (!alive(token)) {
                    return;
                }

                Loader::get()->queueInMainThread([this, token, accountID, isCustom, callback, success, response]() {
                    if (!alive(token)) {
                        return;
                    }

                    if (success) {
                        invalidateCache(accountID);
                        callback(true, isCustom ? "Custom music uploaded successfully"
                                               : "Music uploaded successfully");
                    } else {
                        callback(false, response);
                    }
                });
            }, 60);
        });
    });
}

void ProfileMusicManager::uploadProfileMusic(int accountID, std::string const& username, const ProfileMusicConfig& config, UploadCallback callback) {
    auto token = m_lifetimeToken;
    downloadSongForPreview(config.songID, [this, token, accountID, username, config, callback](bool success, std::string const& localPath) {
        if (!success || localPath.empty()) {
            Loader::get()->queueInMainThread([callback]() {
                if (paimon::isRuntimeShuttingDown()) return;
                callback(false, "Could not download song. Press the Download button first.");
            });
            return;
        }

        uploadFragment(accountID, username, localPath, config, false, callback);
    });
}

std::vector<uint8_t> ProfileMusicManager::extractAudioFragment(std::string const& filePath, int startMs, int endMs) {
    std::vector<uint8_t> result;

    auto engine = FMODAudioEngine::sharedEngine();
    if (!engine || !engine->m_system) {
        log::error("[ProfileMusic] FMOD not available");
        return result;
    }

    FMOD::Sound* sound = nullptr;
    FMOD_RESULT res = engine->m_system->createSound(
        filePath.c_str(), FMOD_OPENONLY | FMOD_ACCURATETIME, nullptr, &sound);
    if (res != FMOD_OK || !sound) {
        log::error("[ProfileMusic] Cannot decode sound: FMOD error {}", static_cast<int>(res));
        return result;
    }
    std::unique_ptr<FMOD::Sound, decltype(&releaseSound)> heldSound(sound, &releaseSound);

    unsigned int totalDurationMs = 0;
    if (sound->getLength(&totalDurationMs, FMOD_TIMEUNIT_MS) != FMOD_OK
        || totalDurationMs == 0 || totalDurationMs > static_cast<unsigned int>(std::numeric_limits<int>::max())) return {};

    if (endMs > static_cast<int>(totalDurationMs) || endMs <= 0) endMs = static_cast<int>(totalDurationMs);
    if (startMs < 0) startMs = 0;
    if (startMs >= endMs) {
        return result;
    }

    FMOD_SOUND_FORMAT sndFormat = FMOD_SOUND_FORMAT_NONE;
    int channels = 0, bits = 0;
    if (sound->getFormat(nullptr, &sndFormat, &channels, &bits) != FMOD_OK
        || channels <= 0 || channels > 32) return {};
    int const expectedBits = pcmBits(sndFormat);
    if (!expectedBits || bits != expectedBits) return {};

    float frequency = 44100.f;
    if (sound->getDefaults(&frequency, nullptr) != FMOD_OK
        || !std::isfinite(frequency) || frequency < 1.f || frequency > 768000.f) return {};

    int sampleRate = static_cast<int>(frequency);
    int bytesPerSample = channels * (bits / 8);

    unsigned int totalPcmBytes = 0;
    if (sound->getLength(&totalPcmBytes, FMOD_TIMEUNIT_PCMBYTES) != FMOD_OK
        || totalPcmBytes == 0) return {};

    unsigned int startByte = static_cast<unsigned int>(
        static_cast<double>(startMs) / totalDurationMs * totalPcmBytes);
    unsigned int endByte = static_cast<unsigned int>(
        static_cast<double>(endMs) / totalDurationMs * totalPcmBytes);

    startByte = (startByte / bytesPerSample) * bytesPerSample;
    endByte = (endByte / bytesPerSample) * bytesPerSample;

    if (endByte <= startByte || endByte > totalPcmBytes) {
        return result;
    }

    unsigned int fragmentBytes = endByte - startByte;
    if (sound->seekData(startByte / bytesPerSample) != FMOD_OK) return {};
    std::vector<uint8_t> pcmData(fragmentBytes);
    size_t written = 0;
    auto const chunkBytes = static_cast<unsigned int>(65536 / bytesPerSample * bytesPerSample);
    while (written < pcmData.size()) {
        auto const requested = static_cast<unsigned int>(std::min<size_t>(chunkBytes, pcmData.size() - written));
        unsigned int read = 0;
        res = sound->readData(pcmData.data() + written, requested, &read);
        if ((res != FMOD_OK && res != FMOD_ERR_FILE_EOF)
            || read > requested || read % bytesPerSample != 0) return {};
        written += read;
        if (!read || res == FMOD_ERR_FILE_EOF) break;
    }
    if (written != pcmData.size()) return {};
    heldSound.reset();

    std::vector<int16_t> samples16;
    auto pushFloatSample = [&samples16](float f) {
        if (!std::isfinite(f)) f = 0.f;
        if (f > 1.0f) f = 1.0f;
        else if (f < -1.0f) f = -1.0f;
        samples16.push_back(static_cast<int16_t>(std::lround(f * 32767.0f)));
    };
    switch (sndFormat) {
        case FMOD_SOUND_FORMAT_PCM16: {
            size_t count = pcmData.size() / 2;
            samples16.resize(count);
            for (size_t i = 0; i < count; ++i) samples16[i] = readPcm16(pcmData.data() + i * 2);
            break;
        }
        case FMOD_SOUND_FORMAT_PCMFLOAT: {
            size_t count = pcmData.size() / 4;
            samples16.reserve(count);
            for (size_t i = 0; i < count; ++i) {
                pushFloatSample(std::bit_cast<float>(readPcm32(pcmData.data() + i * 4)));
            }
            break;
        }
        case FMOD_SOUND_FORMAT_PCM8: {
            samples16.reserve(pcmData.size());
            for (size_t i = 0; i < pcmData.size(); ++i) {
                int8_t s = static_cast<int8_t>(pcmData[i]);
                samples16.push_back(static_cast<int16_t>(static_cast<int>(s) * 256));
            }
            break;
        }
        case FMOD_SOUND_FORMAT_PCM24: {
            size_t count = pcmData.size() / 3;
            samples16.reserve(count);
            for (size_t i = 0; i < count; ++i) {
                const uint8_t* p = pcmData.data() + i * 3;
                int32_t s = static_cast<int32_t>(p[0])
                          | (static_cast<int32_t>(p[1]) << 8)
                          | (static_cast<int32_t>(p[2]) << 16);
                if (s & 0x800000) s |= ~0xFFFFFF;
                samples16.push_back(static_cast<int16_t>(s >> 8));
            }
            break;
        }
        case FMOD_SOUND_FORMAT_PCM32: {
            size_t count = pcmData.size() / 4;
            samples16.reserve(count);
            for (size_t i = 0; i < count; ++i) {
                int32_t s = std::bit_cast<int32_t>(readPcm32(pcmData.data() + i * 4));
                samples16.push_back(static_cast<int16_t>(s >> 16));
            }
            break;
        }
        default: return {};
    }

    if (samples16.empty()) {
        log::error("[ProfileMusic] No PCM data after 16-bit conversion");
        return result;
    }

    auto writeU16 = [&](uint16_t v) {
        result.push_back(static_cast<uint8_t>(v & 0xFF));
        result.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    };
    auto writeU32 = [&](uint32_t v) {
        result.push_back(static_cast<uint8_t>(v & 0xFF));
        result.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
        result.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
        result.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    };

    if (samples16.size() > (std::numeric_limits<uint32_t>::max() - 44) / sizeof(int16_t)) return {};
    uint32_t dataSize = static_cast<uint32_t>(samples16.size() * sizeof(int16_t));
    result.reserve(static_cast<size_t>(dataSize) + 44);
    uint16_t numChannels = static_cast<uint16_t>(channels);
    uint16_t bitsPerSample = 16;
    uint32_t byteRate = static_cast<uint32_t>(sampleRate) * numChannels * (bitsPerSample / 8);
    uint16_t blockAlign = numChannels * (bitsPerSample / 8);

    result.push_back('R'); result.push_back('I'); result.push_back('F'); result.push_back('F');
    writeU32(36 + dataSize);
    result.push_back('W'); result.push_back('A'); result.push_back('V'); result.push_back('E');

    result.push_back('f'); result.push_back('m'); result.push_back('t'); result.push_back(' ');
    writeU32(16);
    writeU16(1);
    writeU16(numChannels);
    writeU32(static_cast<uint32_t>(sampleRate));
    writeU32(byteRate);
    writeU16(blockAlign);
    writeU16(bitsPerSample);

    result.push_back('d'); result.push_back('a'); result.push_back('t'); result.push_back('a');
    writeU32(dataSize);

    if constexpr (std::endian::native == std::endian::little) {
        auto const* sampleBytes = reinterpret_cast<uint8_t const*>(samples16.data());
        result.insert(result.end(), sampleBytes, sampleBytes + dataSize);
    } else {
        for (auto sample : samples16) writeU16(static_cast<uint16_t>(sample));
    }

    log::info("[ProfileMusic] Created WAV fragment: {} bytes ({}ms-{}ms, {}Hz, {}ch, 16bit out, src {}bit fmt {})",
        result.size(), startMs, endMs, sampleRate, channels, bits, static_cast<int>(sndFormat));

    return result;
}

void ProfileMusicManager::deleteProfileMusic(int accountID, std::string const& username, UploadCallback callback) {
    auto token = m_lifetimeToken;
    matjson::Value payload;
    payload["accountID"] = accountID;
    payload["username"] = username;

    std::string jsonData = payload.dump(matjson::NO_INDENTATION);

    HttpClient::get().postWithAuth("/api/profile-music/delete", jsonData, [this, token, accountID, callback](bool success, std::string const& response) {
        if (!alive(token)) {
            return;
        }
        Loader::get()->queueInMainThread([this, token, accountID, callback, success, response]() {
            if (!alive(token)) {
                return;
            }
            if (success) {
                invalidateCache(accountID);
                callback(true, "Music deleted successfully");
            } else {
                callback(false, response);
            }
        });
    }, 25);
}

bool ProfileMusicManager::canUploadCustomMusic() const {
    return true;
}

void ProfileMusicManager::uploadCustomProfileMusic(int accountID, std::string const& username,
    std::string const& filePath, ProfileMusicConfig const& config, UploadCallback callback) {

    auto token = m_lifetimeToken;

    if (!canUploadCustomMusic()) {
        Loader::get()->queueInMainThread([token, callback]() {
            if (!alive(token)) return;
            callback(false, "You don't have permission to upload custom music. Requires Moderator, VIP, or Whitelist.");
        });
        return;
    }

    uploadFragment(accountID, username, filePath, config, true, callback);
}

void ProfileMusicManager::getLocalSongInfo(std::string const& filePath, SongInfoCallback callback) {
    auto token = m_lifetimeToken;
    paimon::ThreadTracker::get().spawn([token, filePath, callback]() {
        geode::utils::thread::setName("PaimonProfileMusic");
        if (!alive(token)) return;

        auto engine = FMODAudioEngine::sharedEngine();
        if (!engine || !engine->m_system) {
            Loader::get()->queueInMainThread([token, callback]() {
                if (!alive(token)) return;
                callback(false, "", "", 0);
            });
            return;
        }

        FMOD::Sound* sound = nullptr;
        FMOD_RESULT res = engine->m_system->createSound(filePath.c_str(), FMOD_OPENONLY | FMOD_ACCURATETIME, nullptr, &sound);
        if (res != FMOD_OK || !sound) {
            log::warn("[ProfileMusic] getLocalSongInfo: FMOD createSound failed (err {}) for '{}'",
                static_cast<int>(res), filePath);
            Loader::get()->queueInMainThread([token, callback]() {
                if (!alive(token)) return;
                callback(false, "", "", 0);
            });
            return;
        }

        unsigned int lengthMs = 0;
        sound->getLength(&lengthMs, FMOD_TIMEUNIT_MS);
        sound->release();

        int durationMs = static_cast<int>(lengthMs);

        std::filesystem::path p(filePath);
        std::string songName = paimon::paths::toUtf8(p.stem());
        std::string artistName = "Local File";

        Loader::get()->queueInMainThread([token, callback, songName, artistName, durationMs]() {
            if (!alive(token)) return;
            callback(true, songName, artistName, durationMs);
        });
    });
}

void ProfileMusicManager::getWaveformPeaksForFile(std::string const& filePath, WaveformCallback callback) {
    auto token = m_lifetimeToken;
    paimon::ThreadTracker::get().spawn([this, token, filePath, callback]() {
        geode::utils::thread::setName("PaimonProfileMusic");
        if (!alive(token)) return;

        int durationMs = 0;
        auto peaks = analyzeWaveform(filePath, 200, durationMs);

        if (!alive(token)) return;

        Loader::get()->queueInMainThread([token, callback, peaks, durationMs]() {
            if (!alive(token)) return;
            callback(!peaks.empty(), peaks, durationMs);
        });
    });
}

void ProfileMusicManager::downloadMusicFragment(int accountID, std::string const& version,
    PlaybackRequest::Token request, DownloadCallback callback) {
    auto token = m_lifetimeToken;
    std::string url = fmt::format("{}/api/profile-music/{}/audio", HttpClient::get().getServerURL(), accountID);
    std::string verToken;
    verToken.reserve(version.size());
    for (char c : version) {
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
            verToken.push_back(c);
        }
    }
    if (!verToken.empty()) {
        url += "?v=" + verToken;
    }

    log::info("[ProfileMusic] Downloading music from: {}", url);

    HttpClient::get().downloadFromUrlRaw(url, [this, token, accountID, request, callback](bool success, std::vector<uint8_t> const& data, int, int) {
        if (!alive(token)) {
            return;
        }
        if (!isCurrentProfileRequest(request)) return;
        if (!success || data.empty()) {
            log::error("[ProfileMusic] Failed to download music for account {}", accountID);
            Loader::get()->queueInMainThread([token, callback]() {
                if (!alive(token)) return;
                callback(false, "");
            });
            return;
        }

        auto cachePath = getCachePath(accountID);
        auto bytes = std::make_shared<std::vector<uint8_t>>(data);
        auto work = [accountID, cachePath, bytes, token, callback]() {
            if (!alive(token) || paimon::isRuntimeShuttingDown()) return;
            std::error_code ec;
            std::filesystem::create_directories(cachePath.parent_path(), ec);
            auto writeRes = geode::utils::file::writeBinary(paimon::paths::toSdkPath(cachePath), *bytes);
            if (writeRes.isOk()) {
                pruneProfileMusicCache();
                log::info("[ProfileMusic] Downloaded and cached music for account {} ({} bytes)",
                    accountID, bytes->size());
                Loader::get()->queueInMainThread([token, callback, cachePath]() {
                    if (!alive(token)) return;
                    callback(true, paimon::paths::toUtf8(cachePath));
                });
            } else {
                auto err = writeRes.unwrapErr();
                log::error("[ProfileMusic] Failed to write cache file for account {}: {}", accountID, err);
                Loader::get()->queueInMainThread([token, callback]() {
                    if (!alive(token)) return;
                    callback(false, "");
                });
            }
        };
        if (!paimon::ThreadTracker::get().spawn(work)) {
            work();
        }
    });
}

void ProfileMusicManager::playProfileMusic(int accountID) {
    log::info("[ProfileMusic] playProfileMusic called for account {}", accountID);

    if (!isEnabled()) {
        log::info("[ProfileMusic] Profile music is disabled in settings");
        return;
    }

    if (paimon::isVideoAudioInteropActive()) {
        log::info("[ProfileMusic] Video audio is active, skipping");
        return;
    }

    if (GameManager::get()->getGameVariable("0122")) {
        log::info("[ProfileMusic] Menu music is toggled off (0122), skipping");
        return;
    }

    auto engineCheck = FMODAudioEngine::sharedEngine();
    if (engineCheck && engineCheck->m_musicVolume <= 0.0f) {
        log::info("[ProfileMusic] Music volume is 0, skipping");
        return;
    }

    if (m_isPlaying && m_currentProfileID == accountID && !m_isPaused && !m_isFadingOut
        && AudioContextCoordinator::get().isCurrentProfileSession(m_profileSessionToken)) {
        log::info("[ProfileMusic] Already playing music for this account");
        return;
    }

    forceStop();
    m_currentProfileID = accountID;
    m_profileSessionToken = AudioContextCoordinator::get().getCurrentProfileSessionToken();
    auto request = m_profileRequest.begin(accountID, m_profileSessionToken);

    getProfileMusicConfig(accountID, [this, accountID, request](bool success, ProfileMusicConfig const& config) {
        if (!isCurrentProfileRequest(request)) return;
        if (!success || (!config.enabled) || (config.songID <= 0 && !config.isCustom && !config.useVideoAudio)) {
            log::info("[ProfileMusic] No valid config from server for account {}", accountID);
            return;
        }
        if (m_currentProfileID != accountID) {
            log::info("[ProfileMusic] Profile changed while fetching config, aborting");
            return;
        }
        playProfileMusicWithConfig(accountID, config, request);
    });
}

void ProfileMusicManager::playProfileMusic(int accountID, ProfileMusicConfig const& config) {
    log::info("[ProfileMusic] playProfileMusic (with config) called for account {}", accountID);

    if (!isEnabled()) {
        log::info("[ProfileMusic] Profile music is disabled in settings");
        return;
    }

    if (paimon::isVideoAudioInteropActive()) {
        log::info("[ProfileMusic] Video audio is active, skipping");
        return;
    }

    if (GameManager::get()->getGameVariable("0122")) {
        log::info("[ProfileMusic] Menu music is toggled off (0122), skipping");
        return;
    }

    auto engineCheck = FMODAudioEngine::sharedEngine();
    if (engineCheck && engineCheck->m_musicVolume <= 0.0f) {
        log::info("[ProfileMusic] Music volume is 0, skipping");
        return;
    }

    if (m_isPlaying && m_currentProfileID == accountID && !m_isPaused && !m_isFadingOut
        && AudioContextCoordinator::get().isCurrentProfileSession(m_profileSessionToken)) {
        log::info("[ProfileMusic] Already playing music for this account");
        return;
    }

    forceStop();
    m_currentProfileID = accountID;
    m_profileSessionToken = AudioContextCoordinator::get().getCurrentProfileSessionToken();
    auto request = m_profileRequest.begin(accountID, m_profileSessionToken);
    playProfileMusicWithConfig(accountID, config, request);
}

bool ProfileMusicManager::isCurrentProfileRequest(PlaybackRequest::Token request) const {
    auto& context = AudioContextCoordinator::get();
    return !paimon::isRuntimeShuttingDown()
        && m_profileRequest.current(request, context.getCurrentProfileSessionToken(), context.isProfileOpen());
}

void ProfileMusicManager::cancelPendingProfilePlayback() {
    m_profileRequest.cancel();
    if (!m_isPlaying && !m_isPaused && !m_isFadingIn && !m_isFadingOut) {
        m_currentProfileID = 0;
    }
}

void ProfileMusicManager::playProfileMusicWithConfig(int accountID, ProfileMusicConfig const& config,
    PlaybackRequest::Token request) {
    if (!isCurrentProfileRequest(request)) return;
    if (config.useVideoAudio) {
        std::string videoPath = config.videoAudioPath;
        if (videoPath.empty()) {
            auto videoKey = fmt::format("profileimg_video_{}", accountID);
            videoPath = VideoThumbnailSprite::getCachedPathForKey(videoKey);
            if (videoPath.empty()) {
                auto legacyKey = fmt::format("profile_video_{}", accountID);
                videoPath = VideoThumbnailSprite::getCachedPathForKey(legacyKey);
            }
        }

        if (videoPath.empty()) {
            log::warn("[ProfileMusic] useVideoAudio=true but no cached video for account {}", accountID);
            paimon::setProfileMusicInteropActive(false);
            return;
        }

        std::string wavPath = paimon::video::getCachedWavPath(videoPath);
        if (!wavPath.empty()) {
            log::info("[ProfileMusic] Playing cached video-audio WAV for account {}: {}", accountID, wavPath);
            playAudioFile(wavPath, true, 0, 0, request);
            return;
        }

        // no cached wav yet; extract in the background so we don't block profile render.
        // capture the lifetime token to avoid post-shutdown callbacks.
        log::info("[ProfileMusic] Extracting video-audio in background for account {}: {}", accountID, videoPath);
        auto lifetime = m_lifetimeToken;
        paimon::ThreadTracker::get().spawn(
            [this, accountID, videoPath, lifetime, request]() {
                geode::utils::thread::setName("PaimonProfileMusic");
                std::string extracted = paimon::video::extractAudioToWav(videoPath);
                Loader::get()->queueInMainThread([this, accountID, extracted, lifetime, request]() {
                    if (!lifetime->load(std::memory_order_acquire)) return;
                    if (paimon::isRuntimeShuttingDown()) return;
                    if (!isCurrentProfileRequest(request)) return;
                    if (m_currentProfileID != accountID) {
                        log::info("[ProfileMusic] Profile changed during video-audio extraction, dropping");
                        return;
                    }
                    if (extracted.empty()) {
                        log::warn("[ProfileMusic] Failed to extract audio from video for account {}", accountID);
                        paimon::setProfileMusicInteropActive(false);
                        return;
                    }
                    log::info("[ProfileMusic] Background extraction complete, playing: {}", extracted);
                    playAudioFile(extracted, true, 0, 0, request);
                });
            }
        );
        return;
    }

    auto cachePath = getCachePath(accountID);
    std::error_code cacheEc;
    bool cacheExists = std::filesystem::exists(cachePath, cacheEc) && !cacheEc;

    if (cacheExists && isCacheValid(accountID, config)) {
        log::info("[ProfileMusic] Cache is valid and up-to-date, playing from cache: {}",
            paimon::paths::toUtf8(cachePath));
        playAudioFile(paimon::paths::toUtf8(cachePath), true, 0, 0, request);
        return;
    }

    if (cacheExists) {
        log::info("[ProfileMusic] Cache is stale (config changed), removing old file");
        std::filesystem::remove(cachePath, cacheEc);
    }

    log::info("[ProfileMusic] Downloading fresh music fragment...");
    downloadMusicFragment(accountID, config.updatedAt, request, [this, accountID, config, request](bool dlSuccess, std::string const& path) {
        if (!isCurrentProfileRequest(request)) return;
        if (dlSuccess && m_currentProfileID == accountID) {
            saveMetaFile(accountID, config);
            log::info("[ProfileMusic] Download successful, playing: {}", path);
            playAudioFile(path, true, 0, 0, request);
        } else {
            log::error("[ProfileMusic] Download failed for account {}", accountID);
        }
    });
}

void ProfileMusicManager::playAudioFile(std::string const& path, bool loop, int startMs, int endMs,
    PlaybackRequest::Token request) {
    if (!isCurrentProfileRequest(request)) return;
    auto generation = ++m_fadeGeneration;
    m_profileSessionToken = request.session;
    m_playbackKind = PlaybackKind::Profile;

    m_isFadingIn = false;
    m_isFadingOut = false;
    m_isPlaying = false;
    m_isPaused = false;
    m_pausedChannel = nullptr;

    forceRemoveCaveEffect();

    auto engine = FMODAudioEngine::sharedEngine();
    if (!engine || !engine->m_system) {
        paimon::setProfileMusicInteropActive(false);
        return;
    }

    float gameVolume = engine->m_musicVolume;
    m_bgVolumeBeforeFade = gameVolume;
    m_currentAudioPath = path;
    m_pendingStartMs = startMs;
    m_pendingEndMs = endMs;
    m_pendingLoop = loop;

    bool useCrossfade = isCrossfadeEnabled();
    bool dynamicNeedsSuspension = AudioContextCoordinator::get().shouldSuspendDynamicForProfileMusic();

    if (useCrossfade || dynamicNeedsSuspension) {
        float currentVol = 0.0f;
        if (engine->m_backgroundMusicChannel) {
            engine->m_backgroundMusicChannel->getVolume(&currentVol);
        }

        if (currentVol > 0.001f) {
            m_isFadingOut = true;
            executeDipFadeOut(0, FADE_STEPS, currentVol, 0.0f, false, generation);
        } else {
            AudioContextCoordinator::get().suspendDynamicForProfileMusicIfNeeded();
            loadProfileOnMainChannel(path, loop, startMs, endMs, 0.0f);
            if (paimon::isProfileMusicInteropActive()) {
                m_isPlaying = true;
                m_isFadingIn = true;
                executeDipFadeIn(0, FADE_STEPS, 0.0f, gameVolume, generation);
            }
        }
    } else {
        if (engine->m_backgroundMusicChannel) {
            engine->m_backgroundMusicChannel->stop();
        }
        loadProfileOnMainChannel(path, loop, startMs, endMs, gameVolume);
        if (paimon::isProfileMusicInteropActive()) {
            m_isPlaying = true;
        }
    }
}

void ProfileMusicManager::loadProfileOnMainChannel(const std::string& path, bool loop, int startMs, int endMs, float volume) {
    auto engine = FMODAudioEngine::sharedEngine();
    if (!engine || !engine->m_system) return;

    paimon::audio::clearMusicGroupPause();

    DynamicSongManager::s_selfPlayMusic = true;
    engine->playMusic(path, loop, 0.0f, 0);
    DynamicSongManager::s_selfPlayMusic = false;

    if (engine->m_backgroundMusicChannel) {
        engine->m_backgroundMusicChannel->setVolume(volume);
    }

    auto* bgCh = getMainBgChannel(engine);
    if (!bgCh) {
        paimon::setProfileMusicInteropActive(false);
        return;
    }

    FMOD::Sound* sound = nullptr;
    bgCh->getCurrentSound(&sound);
    if (!sound) {
        paimon::setProfileMusicInteropActive(false);
        return;
    }

    paimon::setProfileMusicInteropActive(true);
    if (m_playbackKind == PlaybackKind::Preview) {
        AudioContextCoordinator::get().claimPreviewAudio(m_profileSessionToken);
    } else {
        AudioContextCoordinator::get().claimProfileAudio(m_profileSessionToken);
    }

    unsigned int lengthMs = 0;
    sound->getLength(&lengthMs, FMOD_TIMEUNIT_MS);

    if (startMs == 0 && endMs == 0) {
        endMs = static_cast<int>(lengthMs);
    }
    if (endMs > static_cast<int>(lengthMs) || endMs <= 0) endMs = static_cast<int>(lengthMs);
    if (startMs >= endMs) startMs = 0;

    sound->setLoopPoints(
        static_cast<unsigned int>(startMs), FMOD_TIMEUNIT_MS,
        static_cast<unsigned int>(endMs), FMOD_TIMEUNIT_MS
    );

    if (startMs > 0) {
        bgCh->setPosition(static_cast<unsigned int>(startMs), FMOD_TIMEUNIT_MS);
    }

    log::info("[ProfileMusic] Loaded on main channel: {} ({}ms-{}ms, vol:{:.2f})", path, startMs, endMs, volume);
}

void ProfileMusicManager::fadeOutAndStop() {
    auto generation = ++m_fadeGeneration;
    m_isFadingOut = true;
    m_isFadingIn = false;

    auto engine = FMODAudioEngine::sharedEngine();
    if (!engine) return;

    float currentVol = 0.0f;
    if (engine->m_backgroundMusicChannel) {
        engine->m_backgroundMusicChannel->getVolume(&currentVol);
    }

    m_bgVolumeBeforeFade = engine->m_musicVolume;

    log::info("[ProfileMusic] Starting dip fade-out (vol: {:.2f}, bg target: {:.2f})",
        currentVol, m_bgVolumeBeforeFade);

    executeDipFadeOut(0, FADE_STEPS, currentVol, 0.0f, true, generation);
}

void ProfileMusicManager::executeDipFadeOut(int step, int totalSteps,
    float volFrom, float volTo, bool restoreAfter, uint32_t generation) {
    if (generation != m_fadeGeneration) {
        return;
    }

    if (step > totalSteps || !m_isFadingOut) {
        auto engine = FMODAudioEngine::sharedEngine();
        if (engine && engine->m_backgroundMusicChannel) {
            engine->m_backgroundMusicChannel->setVolume(0.0f);
        }

        if (restoreAfter) {
            auto sessionToken = m_profileSessionToken;
            stopOwnedAudioPlayback();
            m_isFadingOut = false;
            AudioContextCoordinator::get().restoreAfterProfileMusicStop(true, sessionToken);
            log::info("[ProfileMusic] Fade-out complete, context restored by coordinator");
        } else {
            AudioContextCoordinator::get().suspendDynamicForProfileMusicIfNeeded();
            loadProfileOnMainChannel(m_currentAudioPath, m_pendingLoop,
                                     m_pendingStartMs, m_pendingEndMs, 0.0f);
            m_isPlaying = true;
            m_isFadingOut = false;
            m_isFadingIn = true;
            float gameVolume = engine ? engine->m_musicVolume : 1.0f;
            executeDipFadeIn(0, totalSteps, 0.0f, gameVolume, generation);
        }
        return;
    }

    float t = static_cast<float>(step) / static_cast<float>(totalSteps);
    float eT = (t < 0.5f) ? (2.f*t*t) : (1.f - std::pow(-2.f*t+2.f, 2.f)/2.f);
    float vol = volFrom + (volTo - volFrom) * eT;

    auto engine = FMODAudioEngine::sharedEngine();
    if (engine && engine->m_backgroundMusicChannel) {
        engine->m_backgroundMusicChannel->setVolume(std::max(0.f, std::min(1.f, vol)));
    }

    float stepDelay = getFadeDurationMs() / static_cast<float>(totalSteps) / 1000.f;
    int next = step + 1;

    auto lt = m_lifetimeToken;
    paimon::scheduleMainThreadDelay(stepDelay, [lt, this, next, totalSteps, volFrom, volTo, restoreAfter, generation]() {
        if (!lt || !lt->load(std::memory_order_acquire)) return;
        if (generation != m_fadeGeneration || !m_isFadingOut) return;
        auto engine = FMODAudioEngine::sharedEngine();
        if (!engine || !engine->m_backgroundMusicChannel) return;
        executeDipFadeOut(next, totalSteps, volFrom, volTo, restoreAfter, generation);
    });
}

void ProfileMusicManager::executeDipFadeIn(int step, int totalSteps,
    float volFrom, float volTo, uint32_t generation) {
    if (generation != m_fadeGeneration) {
        return;
    }

    if (step > totalSteps || !m_isFadingIn) {
        auto engine = FMODAudioEngine::sharedEngine();
        if (engine && engine->m_backgroundMusicChannel) {
            engine->m_backgroundMusicChannel->setVolume(volTo);
        }
        m_isFadingIn = false;
        return;
    }

    float t = static_cast<float>(step) / static_cast<float>(totalSteps);
    float eT = (t < 0.5f) ? (2.f*t*t) : (1.f - std::pow(-2.f*t+2.f, 2.f)/2.f);
    float vol = volFrom + (volTo - volFrom) * eT;

    auto engine = FMODAudioEngine::sharedEngine();
    if (engine && engine->m_backgroundMusicChannel) {
        engine->m_backgroundMusicChannel->setVolume(std::max(0.f, std::min(1.f, vol)));
    }

    float stepDelay = getFadeDurationMs() / static_cast<float>(totalSteps) / 1000.f;
    int next = step + 1;

    auto lt = m_lifetimeToken;
    paimon::scheduleMainThreadDelay(stepDelay, [lt, this, next, totalSteps, volFrom, volTo, generation]() {
        if (!lt || !lt->load(std::memory_order_acquire)) return;
        if (generation != m_fadeGeneration || !m_isFadingIn) return;
        auto engine = FMODAudioEngine::sharedEngine();
        if (!engine || !engine->m_backgroundMusicChannel) return;
        executeDipFadeIn(next, totalSteps, volFrom, volTo, generation);
    });
}

void ProfileMusicManager::stopOwnedAudioPlayback() {
    m_profileRequest.cancel();
    ++m_fadeGeneration;
    ++m_caveGeneration;

    m_isFadingIn = false;
    m_isFadingOut = false;
    m_caveTransitioning = false;

    forceRemoveCaveEffect();

    // stopping the shared group during exit notifies stale gd editor delegates.
    if (!paimon::isRuntimeShuttingDown()) {
        auto engine = FMODAudioEngine::sharedEngine();
        if (engine && engine->m_backgroundMusicChannel) {
            engine->m_backgroundMusicChannel->stop();
        }
    }

    m_isPlaying = false;
    m_isPaused = false;
    m_pausedChannel = nullptr;
    m_currentProfileID = 0;
    m_currentAudioPath.clear();
    m_pendingStartMs = 0;
    m_pendingEndMs = 0;
    m_pendingLoop = true;
    m_bgVolumeBeforeFade = 1.0f;
    m_playbackKind = PlaybackKind::None;
    paimon::setProfileMusicInteropActive(false);
    AudioContextCoordinator::get().releaseProfileLikeAudio(m_profileSessionToken);
}

void ProfileMusicManager::stopCurrentAudio(bool restoreContext) {
    auto sessionToken = m_profileSessionToken;
    stopOwnedAudioPlayback();
    if (restoreContext) {
        AudioContextCoordinator::get().restoreAfterProfileMusicStop(true, sessionToken);
    }
}

void ProfileMusicManager::pauseProfileMusic() {
    if (m_playbackKind == PlaybackKind::Profile && m_isPlaying) {
        // only the profile song channel: the shared group would mute the level too.
        m_pausedChannel = paimon::audio::mainMusicChannel(FMODAudioEngine::sharedEngine());
        paimon::audio::setMusicChannelPaused(m_pausedChannel, true);
        m_isPaused = true;
        log::info("[ProfileMusic] Paused");
    }
}

void ProfileMusicManager::resumeProfileMusic() {
    if (m_playbackKind == PlaybackKind::Profile && m_isPaused) {
        paimon::audio::setMusicChannelPaused(m_pausedChannel, false);
        m_pausedChannel = nullptr;
        m_isPaused = false;
        log::info("[ProfileMusic] Resumed");
    }
}

void ProfileMusicManager::stopProfileMusic() {
    if (m_playbackKind == PlaybackKind::Preview) {
        stopPreview();
        return;
    }
    cancelPendingProfilePlayback();

    if (!m_isPlaying && !m_isPaused && !m_isFadingOut && !m_isFadingIn) {
        return;
    }

    if (m_isFadingOut) {
        log::info("[ProfileMusic] Fade-out in progress, forcing immediate stop");
        forceStop();
        AudioContextCoordinator::get().restoreAfterProfileMusicStop(true, m_profileSessionToken);
        return;
    }

    if (m_isPlaying && isCrossfadeEnabled()) {
        log::info("[ProfileMusic] Starting fade-out transition");
        fadeOutAndStop();
    } else {
        stopCurrentAudio(true);
        log::info("[ProfileMusic] Stopped immediately");
    }
}

namespace {
struct SongInfoPollState {
    int attempts = 0;
    bool active = true;
    ProfileMusicManager::SongInfoCallback callback;
};

void pollSongInfo(std::shared_ptr<SongInfoPollState> state, int songID) {
    if (!state || !state->active) return;
    auto finish = [&](bool ok, std::string name = {}, std::string artist = {}, int durationMs = 0) {
        state->active = false;
        if (paimon::isRuntimeShuttingDown()) return;
        if (state->callback) state->callback(ok, name, artist, durationMs);
    };
    auto mdm = MusicDownloadManager::sharedState();
    if (!mdm) { finish(false); return; }
    if (auto songInfo = mdm->getSongInfoObject(songID)) {
        finish(true, songInfo->m_songName, songInfo->m_artistName, 0);
        return;
    }
    if (++state->attempts >= 20) { finish(false); return; }
    paimon::scheduleMainThreadDelay(0.5f, [state, songID] {
        if (state && state->active) pollSongInfo(state, songID);
    });
}

struct SongDownloadPollState {
    int attempts = 0;
    bool active = true;
    ProfileMusicManager::DownloadCallback callback;
};

void pollSongDownload(std::shared_ptr<SongDownloadPollState> state, int songID) {
    if (!state || !state->active) return;
    auto finish = [&](bool ok, std::string path = {}) {
        state->active = false;
        if (paimon::isRuntimeShuttingDown()) return;
        if (state->callback) state->callback(ok, path);
    };
    auto mdm = MusicDownloadManager::sharedState();
    if (!mdm) { finish(false); return; }
    if (mdm->isSongDownloaded(songID)) {
        finish(true, mdm->pathForSong(songID));
        return;
    }
    if (++state->attempts >= 30) { finish(false); return; }
    paimon::scheduleMainThreadDelay(1.0f, [state, songID] {
        if (state && state->active) pollSongDownload(state, songID);
    });
}
} // namespace

void ProfileMusicManager::getSongInfo(int songID, SongInfoCallback callback) {
    auto mdm = MusicDownloadManager::sharedState();
    if (!mdm) {
        if (callback) callback(false, "", "", 0);
        return;
    }

    auto songInfo = mdm->getSongInfoObject(songID);
    if (songInfo) {
        std::string name = songInfo->m_songName;
        std::string artist = songInfo->m_artistName;
        if (callback) callback(true, name, artist, 0);
        return;
    }

    mdm->getSongInfo(songID, true);

    auto state = std::make_shared<SongInfoPollState>();
    state->callback = std::move(callback);
    pollSongInfo(state, songID);
}

void ProfileMusicManager::downloadSongForPreview(int songID, DownloadCallback callback) {
    auto mdm = MusicDownloadManager::sharedState();
    if (!mdm) {
        if (callback) callback(false, "");
        return;
    }

    if (mdm->isSongDownloaded(songID)) {
        std::string path = mdm->pathForSong(songID);
        if (callback) callback(true, path);
        return;
    }

    mdm->downloadSong(songID);

    auto state = std::make_shared<SongDownloadPollState>();
    state->callback = std::move(callback);
    pollSongDownload(state, songID);
}

void ProfileMusicManager::getWaveformPeaks(int songID, WaveformCallback callback) {
    auto token = m_lifetimeToken;
    downloadSongForPreview(songID, [this, token, callback](bool success, std::string const& path) {
        if (!success || path.empty()) {
            callback(false, {}, 0);
            return;
        }

        paimon::ThreadTracker::get().spawn([this, token, path, callback]() {
            geode::utils::thread::setName("PaimonProfileMusic");
            if (!alive(token)) {
                return;
            }

            int durationMs = 0;
            auto peaks = analyzeWaveform(path, 200, durationMs);

            if (!alive(token)) {
                return;
            }

            Loader::get()->queueInMainThread([token, callback, peaks, durationMs]() {
                if (!alive(token)) {
                    return;
                }

                callback(!peaks.empty(), peaks, durationMs);
            });
        });
    });
}

std::vector<float> ProfileMusicManager::analyzeWaveform(std::string const& filePath, int numPeaks, int& outDurationMs) {
    outDurationMs = 0;
    if (numPeaks <= 0 || numPeaks > 10000) return {};

    auto* engine = FMODAudioEngine::sharedEngine();
    if (!engine || !engine->m_system) return {};

    FMOD::Sound* sound = nullptr;
    auto result = engine->m_system->createSound(filePath.c_str(), FMOD_DEFAULT | FMOD_OPENONLY, nullptr, &sound);
    if (result != FMOD_OK || !sound) return {};
    std::unique_ptr<FMOD::Sound, decltype(&releaseSound)> heldSound(sound, &releaseSound);

    unsigned int lengthMs = 0;
    unsigned int length = 0;
    FMOD_SOUND_FORMAT format = FMOD_SOUND_FORMAT_NONE;
    int channels = 0;
    int bits = 0;
    if (sound->getLength(&lengthMs, FMOD_TIMEUNIT_MS) != FMOD_OK
        || sound->getLength(&length, FMOD_TIMEUNIT_PCMBYTES) != FMOD_OK
        || sound->getFormat(nullptr, &format, &channels, &bits) != FMOD_OK
        || length == 0 || channels <= 0 || channels > 32) return {};

    int const expectedBits = pcmBits(format);
    if (!expectedBits || bits != expectedBits) return {};
    size_t const bytesPerSample = static_cast<size_t>(bits / 8);
    size_t const frameBytes = bytesPerSample * static_cast<size_t>(channels);
    uint64_t const totalSamples = length / frameBytes;
    if (!totalSamples) return {};

    std::vector<float> peaks(static_cast<size_t>(numPeaks), 0.f);
    std::vector<uint8_t> buffer(65536 / frameBytes * frameBytes);
    uint64_t sampleIndex = 0;
    while (sampleIndex < totalSamples) {
        unsigned int read = 0;
        result = sound->readData(buffer.data(), static_cast<unsigned int>(buffer.size()), &read);
        if (result != FMOD_OK && result != FMOD_ERR_FILE_EOF) return {};
        if (!read) break;
        if (read > buffer.size() || read % frameBytes != 0) return {};

        for (size_t offset = 0; offset < read && sampleIndex < totalSamples; offset += frameBytes, ++sampleIndex) {
            auto peakIndex = static_cast<size_t>(sampleIndex * static_cast<uint64_t>(numPeaks) / totalSamples);
            for (int channel = 0; channel < channels; ++channel) {
                auto const* source = buffer.data() + offset + static_cast<size_t>(channel) * bytesPerSample;
                float sample = 0.f;
                switch (format) {
                    case FMOD_SOUND_FORMAT_PCM8:
                        sample = static_cast<float>(static_cast<int8_t>(*source)) / 128.f;
                        break;
                    case FMOD_SOUND_FORMAT_PCM16: {
                        int16_t value = readPcm16(source);
                        sample = static_cast<float>(value) / 32768.f;
                        break;
                    }
                    case FMOD_SOUND_FORMAT_PCM24: {
                        int32_t value = source[0] | (static_cast<int32_t>(source[1]) << 8)
                            | (static_cast<int32_t>(source[2]) << 16);
                        if (value & 0x800000) value -= 0x1000000;
                        sample = static_cast<float>(value) / 8388608.f;
                        break;
                    }
                    case FMOD_SOUND_FORMAT_PCM32: {
                        int32_t value = std::bit_cast<int32_t>(readPcm32(source));
                        sample = static_cast<float>(value) / 2147483648.f;
                        break;
                    }
                    case FMOD_SOUND_FORMAT_PCMFLOAT:
                        sample = std::bit_cast<float>(readPcm32(source));
                        break;
                    default: break;
                }
                if (std::isfinite(sample)) peaks[peakIndex] = std::max(peaks[peakIndex], std::abs(sample));
            }
        }
        if (result == FMOD_ERR_FILE_EOF) break;
    }
    if (!sampleIndex) return {};
    outDurationMs = static_cast<int>(std::min<unsigned int>(lengthMs, std::numeric_limits<int>::max()));
    float const maxPeak = *std::max_element(peaks.begin(), peaks.end());
    if (maxPeak > 0.f) {
        for (float& peak : peaks) peak /= maxPeak;
    }
    return peaks;
}

void ProfileMusicManager::playPreview(std::string const& filePath, int startMs, int endMs) {
    forceStop();
    m_profileSessionToken = AudioContextCoordinator::get().getCurrentProfileSessionToken();
    m_playbackKind = PlaybackKind::Preview;

    auto engine = FMODAudioEngine::sharedEngine();
    if (!engine || !engine->m_system) return;

    if (GameManager::get()->getGameVariable("0122")) return;
    if (engine->m_musicVolume <= 0.0f) return;

    float gameVolume = engine->m_musicVolume;

    loadProfileOnMainChannel(filePath, true, startMs, endMs, gameVolume);
    m_isPlaying = true;
    m_isPaused = false;
    m_pausedChannel = nullptr;
}

void ProfileMusicManager::stopPreview() {
    if (m_playbackKind != PlaybackKind::Preview) {
        return;
    }
    stopCurrentAudio(true);
}

void ProfileMusicManager::clearCache() {
    std::error_code ec;
    auto cacheDir = getCacheDir();

    if (std::filesystem::exists(cacheDir, ec) && !ec) {
        for (std::filesystem::directory_iterator paimonDirIt(cacheDir, ec), paimonDirEnd; !ec && paimonDirIt != paimonDirEnd; paimonDirIt.increment(ec)) {
            auto const& entry = *paimonDirIt;
            std::error_code rmEc;
            std::filesystem::remove(entry.path(), rmEc);
        }
    }

    m_configCache.clear();
    log::info("[ProfileMusic] Cache cleared");
}

void ProfileMusicManager::invalidateCache(int accountID) {
    m_configCache.erase(accountID);

    std::error_code ec;

    auto cachePath = getCachePath(accountID);
    if (std::filesystem::exists(cachePath, ec)) {
        std::filesystem::remove(cachePath, ec);
    }

    auto metaPath = getMetaPath(accountID);
    if (std::filesystem::exists(metaPath, ec)) {
        std::filesystem::remove(metaPath, ec);
    }

    log::info("[ProfileMusic] Cache invalidated for account {}", accountID);
}

std::filesystem::path ProfileMusicManager::getMetaPath(int accountID) {
    return getCacheDir() / fmt::format("{}.meta", accountID);
}

void ProfileMusicManager::saveMetaFile(int accountID, ProfileMusicConfig const& config) {
    auto metaPath = getMetaPath(accountID);
    std::error_code ec;
    std::filesystem::create_directories(metaPath.parent_path(), ec);

    std::string content = fmt::format("{}|{}|{}|{}|{}",
        config.songID, config.startMs, config.endMs, config.updatedAt,
        config.isCustom ? "1" : "0");
    auto writeRes = geode::utils::file::writeString(paimon::paths::toSdkPath(metaPath), content);
    if (writeRes.isOk()) {
        pruneProfileMusicCacheAsync();
        log::info("[ProfileMusic] Saved meta for account {}: songID={}, {}ms-{}ms, updatedAt={}, isCustom={}",
            accountID, config.songID, config.startMs, config.endMs, config.updatedAt, config.isCustom);
    }
}

bool ProfileMusicManager::isCacheValid(int accountID, ProfileMusicConfig const& config) {
    auto metaPath = getMetaPath(accountID);
    std::error_code ec;
    if (!std::filesystem::exists(metaPath, ec)) {
        log::info("[ProfileMusic] No meta file for account {}, cache is invalid", accountID);
        return false;
    }

    auto metaReadRes = geode::utils::file::readString(paimon::paths::toSdkPath(metaPath));
    if (metaReadRes.isErr()) return false;

    std::string content = metaReadRes.unwrap();
    auto nlPos = content.find('\n');
    if (nlPos != std::string::npos) content = content.substr(0, nlPos);

    std::string expected = fmt::format("{}|{}|{}|{}|{}",
        config.songID, config.startMs, config.endMs, config.updatedAt,
        config.isCustom ? "1" : "0");

    std::string legacyExpected = fmt::format("{}|{}|{}|{}",
        config.songID, config.startMs, config.endMs, config.updatedAt);

    if (config.updatedAt.empty()) {
        log::info("[ProfileMusic] Server does not provide updatedAt, cache considered invalid (safe fallback)");
        return false;
    }

    bool valid = (content == expected) || (content == legacyExpected);
    if (!valid) {
        log::info("[ProfileMusic] Cache meta mismatch for account {}: cached='{}', server='{}'",
            accountID, content, expected);
    }
    return valid;
}

void ProfileMusicManager::applyCaveEffect() {
    // no reentrancy: toggling one dsp mid-transition destabilizes fmod on fast layer changes.
    if (m_caveEffectActive || m_caveTransitioning) return;
    if (!m_isPlaying) return;

    auto engine = FMODAudioEngine::sharedEngine();
    if (!engine || !engine->m_system || !engine->m_backgroundMusicChannel) return;

    if (!m_lowpassDSP) {
        FMOD_RESULT res = engine->m_system->createDSPByType(FMOD_DSP_TYPE_LOWPASS, &m_lowpassDSP);
        if (res != FMOD_OK || !m_lowpassDSP) {
            log::error("[ProfileMusic] Failed to create lowpass DSP");
            return;
        }
    }

    m_lowpassDSP->setParameterFloat(FMOD_DSP_LOWPASS_CUTOFF, 22000.0f);
    m_lowpassDSP->setParameterFloat(FMOD_DSP_LOWPASS_RESONANCE, 1.0f);
    engine->m_backgroundMusicChannel->addDSP(0, m_lowpassDSP);

    auto* bgCh = getMainBgChannel(engine);
    if (bgCh) {
        bgCh->getFrequency(&m_originalFrequency);
    }
    engine->m_backgroundMusicChannel->getVolume(&m_originalVolume);

    m_caveEffectActive = true;
    m_caveTransitioning = true;
    auto generation = ++m_caveGeneration;

    log::info("[ProfileMusic] Cave effect: starting smooth transition IN (freq:{:.0f}, vol:{:.2f})",
        m_originalFrequency, m_originalVolume);

    static constexpr int CAVE_STEPS = 15;
    executeCaveTransitionStep(0, CAVE_STEPS,
        22000.0f, 800.0f,
        m_originalFrequency, m_originalFrequency * 0.92f,
        m_originalVolume, m_originalVolume * 0.6f,
        true, generation);
}

void ProfileMusicManager::forceRemoveCaveEffect() {
    if (!m_caveEffectActive && !m_caveTransitioning && !m_lowpassDSP) return;

    ++m_caveGeneration;
    m_caveTransitioning = false;
    m_caveEffectActive = false;

    auto engine = FMODAudioEngine::sharedEngine();
    if (engine && engine->m_backgroundMusicChannel && m_lowpassDSP) {
        engine->m_backgroundMusicChannel->removeDSP(m_lowpassDSP);
        float targetVol = engine->m_musicVolume;
        if (targetVol <= 0.0f && m_originalVolume > 0.0f) targetVol = m_originalVolume;
        engine->m_backgroundMusicChannel->setVolume(std::max(0.0f, std::min(1.0f, targetVol)));

        auto* bgCh = getMainBgChannel(engine);
        if (bgCh && m_originalFrequency > 0.0f) {
            bgCh->setFrequency(m_originalFrequency);
        }
    }
    if (m_lowpassDSP) {
        m_lowpassDSP->release();
        m_lowpassDSP = nullptr;
    }
    m_originalFrequency = 0.0f;
    m_originalVolume = 0.0f;
    log::info("[ProfileMusic] Cave effect force-removed");
}

void ProfileMusicManager::removeCaveEffect() {
    if (!m_caveEffectActive) return;

    auto engine = FMODAudioEngine::sharedEngine();
    if (!engine || !engine->m_backgroundMusicChannel) {
        if (m_lowpassDSP) {
            m_lowpassDSP->release();
            m_lowpassDSP = nullptr;
        }
        m_caveEffectActive = false;
        m_caveTransitioning = false;
        return;
    }

    m_caveTransitioning = true;
    auto generation = ++m_caveGeneration;

    float currentVol = 0.0f;
    engine->m_backgroundMusicChannel->getVolume(&currentVol);

    float currentFreq = 0.0f;
    auto* bgCh = getMainBgChannel(engine);
    if (bgCh) {
        bgCh->getFrequency(&currentFreq);
    }

    float targetVol = engine->m_musicVolume;
    if (targetVol <= 0.0f && m_originalVolume > 0.0f) targetVol = m_originalVolume;
    float targetFreq = (m_originalFrequency > 0.0f) ? m_originalFrequency : (currentFreq > 0.0f ? currentFreq / 0.92f : 0.0f);

    log::info("[ProfileMusic] Cave effect: starting smooth transition OUT (freq:{:.0f}->{:.0f}, vol:{:.2f}->{:.2f})",
        currentFreq, targetFreq, currentVol, targetVol);

    static constexpr int CAVE_STEPS = 15;
    executeCaveTransitionStep(0, CAVE_STEPS,
        800.0f, 22000.0f,
        currentFreq, targetFreq,
        currentVol, targetVol,
        false, generation);
}

void ProfileMusicManager::executeCaveTransitionStep(int step, int totalSteps,
    float cutoffFrom, float cutoffTo,
    float freqFrom, float freqTo,
    float volFrom, float volTo, bool applying, uint32_t generation) {

    if (generation != m_caveGeneration) {
        return;
    }

    auto engine = FMODAudioEngine::sharedEngine();
    if (!m_caveTransitioning || !engine || !engine->m_backgroundMusicChannel) {
        if (!applying && m_lowpassDSP && engine && engine->m_backgroundMusicChannel) {
            engine->m_backgroundMusicChannel->removeDSP(m_lowpassDSP);
        }
        m_caveTransitioning = false;
        if (!applying) m_caveEffectActive = false;
        return;
    }

    auto* bgCh = getMainBgChannel(engine);

    if (step > totalSteps) {
        m_caveTransitioning = false;
        if (!applying) {
            if (m_lowpassDSP) {
                engine->m_backgroundMusicChannel->removeDSP(m_lowpassDSP);
            }
            if (bgCh) {
                bgCh->setFrequency(freqTo);
            }
            engine->m_backgroundMusicChannel->setVolume(volTo);
            m_caveEffectActive = false;
            m_originalFrequency = 0.0f;
            m_originalVolume = 0.0f;
            log::info("[ProfileMusic] Cave effect fully removed");
        } else {
            if (m_lowpassDSP) {
                m_lowpassDSP->setParameterFloat(FMOD_DSP_LOWPASS_CUTOFF, cutoffTo);
                m_lowpassDSP->setParameterFloat(FMOD_DSP_LOWPASS_RESONANCE, 2.0f);
            }
            if (bgCh) {
                bgCh->setFrequency(freqTo);
            }
            engine->m_backgroundMusicChannel->setVolume(volTo);
            log::info("[ProfileMusic] Cave effect fully applied");
        }
        return;
    }

    float t = static_cast<float>(step) / static_cast<float>(totalSteps);
    float eT = (t < 0.5f) ? (2.0f * t * t) : (1.0f - std::pow(-2.0f * t + 2.0f, 2.0f) / 2.0f);

    float cutoff = cutoffFrom + (cutoffTo - cutoffFrom) * eT;
    float freq = freqFrom + (freqTo - freqFrom) * eT;
    float vol = volFrom + (volTo - volFrom) * eT;

    if (m_lowpassDSP) {
        m_lowpassDSP->setParameterFloat(FMOD_DSP_LOWPASS_CUTOFF, cutoff);
        float resonance = applying ? (1.0f + eT * 1.0f) : (2.0f - eT * 1.0f);
        m_lowpassDSP->setParameterFloat(FMOD_DSP_LOWPASS_RESONANCE, resonance);
    }
    if (bgCh) {
        bgCh->setFrequency(freq);
    }
    engine->m_backgroundMusicChannel->setVolume(std::max(0.0f, std::min(1.0f, vol)));

    int next = step + 1;
    float stepDelay = 400.0f / static_cast<float>(totalSteps) / 1000.f;
    auto lt = m_lifetimeToken;
    paimon::scheduleMainThreadDelay(stepDelay, [lt, this, next, totalSteps, cutoffFrom, cutoffTo,
                                                freqFrom, freqTo, volFrom, volTo, applying, generation]() {
        if (!lt || !lt->load(std::memory_order_acquire)) return;
        if (generation != m_caveGeneration) return;
        auto engine = FMODAudioEngine::sharedEngine();
        if (!engine || !engine->m_backgroundMusicChannel) return;
        executeCaveTransitionStep(next, totalSteps, cutoffFrom, cutoffTo,
            freqFrom, freqTo, volFrom, volTo, applying, generation);
    });
}

void ProfileMusicManager::forceStop() {
    log::info("[ProfileMusic] forceStop called (fadingOut:{}, fadingIn:{}, playing:{})",
        m_isFadingOut, m_isFadingIn, m_isPlaying);
    stopOwnedAudioPlayback();
    log::info("[ProfileMusic] forceStop complete, all state cleared");
}
