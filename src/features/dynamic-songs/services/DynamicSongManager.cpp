#include "../../../utils/MusicChannel.hpp"
#include "DynamicSongManager.hpp"
#include "DynamicSongConfig.hpp"
#include "DynamicSongCore.hpp"
#include "DynamicSongSubmerge.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../utils/AudioInterop.hpp"
#include "../../../utils/EditorContext.hpp"
#include "../../../utils/SafeNodeHandle.hpp"
#include "../../../framework/HookInterceptor.hpp"
#include "../../audio/services/AudioContextCoordinator.hpp"
#include "../../menu-music/services/MenuMusicPlayer.hpp"
#include <Geode/binding/EditLevelLayer.hpp>
#include <Geode/binding/FLAlertLayer.hpp>
#include <Geode/binding/FMODAudioEngine.hpp>
#include <Geode/binding/LevelEditorLayer.hpp>
#include <Geode/binding/LevelInfoLayer.hpp>
#include <Geode/binding/LevelSelectLayer.hpp>
#include <Geode/binding/LoadingCircle.hpp>
#include <Geode/binding/MusicDownloadManager.hpp>
#include <Geode/binding/GameManager.hpp>
#include <Geode/binding/LevelTools.hpp>
#include <Geode/binding/PlayLayer.hpp>
#include <Geode/binding/SongInfoObject.hpp>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <random>
#include <set>
#include <sstream>
#include <utility>

using namespace geode::prelude;

namespace dynsong = paimon::dynsong;
using dynsong::SubmergeEffect;

namespace {

using dynsong::core::fileName;
using dynsong::core::sameAudioFile;

template <typename T>
T nextRandomIn(T lo, T hi) {
    static std::random_device rd;
    static std::mt19937 gen(rd());
    return std::uniform_int_distribution<T>(lo, hi)(gen);
}

cocos2d::CCScheduler* safeScheduler() {
    if (paimon::isRuntimeShuttingDown()) return nullptr;
    auto* director = cocos2d::CCDirector::get();
    return director ? director->getScheduler() : nullptr;
}

bool isInGameplayOrEditor() {
    auto const& coordinator = AudioContextCoordinator::get();
    return coordinator.isGameplayActive()
        || coordinator.isEditorActive()
        || PlayLayer::get() != nullptr
        || LevelEditorLayer::get() != nullptr
        || paimon::isEditorScene();
}

} // namespace

DynamicSongManager::SelfPlayMusicScope::SelfPlayMusicScope()
    : prev(DynamicSongManager::s_selfPlayMusic) {
    DynamicSongManager::s_selfPlayMusic = true;
}

DynamicSongManager::SelfPlayMusicScope::~SelfPlayMusicScope() {
    DynamicSongManager::s_selfPlayMusic = prev;
}

static FMOD::Channel* getMainBgChannel(FMODAudioEngine* engine) {
    return paimon::audio::mainMusicChannel(engine);
}

class DynSongFadeNode : public cocos2d::CCNode {
public:
    static DynSongFadeNode* create() {
        auto* ret = new DynSongFadeNode();
        if (ret && ret->init()) { ret->autorelease(); return ret; }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

    void startFade(float fromVol, float toVol, float durationSec) {
        if (m_active) cancel();

        auto* scheduler = safeScheduler();
        if (!scheduler) return;

        m_fromVol = fromVol;
        m_toVol = toVol;
        m_duration = std::max(durationSec, 0.016f);
        m_elapsed = 0.0f;
        m_active = true;

        scheduler->scheduleSelector(
            schedule_selector(DynSongFadeNode::onFadeTick),
            this, 0.0f, kCCRepeatForever, 0.0f, false
        );
    }

    void cancel() {
        if (!m_active) return;
        m_active = false;
        if (auto* scheduler = safeScheduler()) {
            scheduler->unscheduleSelector(schedule_selector(DynSongFadeNode::onFadeTick), this);
        }
    }

    bool isActive() const { return m_active; }

private:
    float m_fromVol = 0.f, m_toVol = 0.f;
    float m_duration = 0.f, m_elapsed = 0.f;
    bool m_active = false;

    void onFadeTick(float dt) {
        if (!m_active) return;
        if (paimon::isRuntimeShuttingDown()) {
            cancel();
            return;
        }

        float const clampedDt = std::clamp(dt, 0.f, 0.05f);
        m_elapsed += clampedDt;
        float t = std::clamp(m_elapsed / m_duration, 0.0f, 1.0f);

        float eT = dynsong::core::easeInOutQuad(t);
        float vol = m_fromVol + (m_toVol - m_fromVol) * eT;

        DynamicSongManager::get()->setDynamicVolume(std::clamp(vol, 0.0f, 1.0f));

        if (t >= 1.0f) {
            m_active = false;
            if (auto* sched = safeScheduler()) {
                sched->unscheduleSelector(schedule_selector(DynSongFadeNode::onFadeTick), this);
            }
            DynamicSongManager::get()->onFadeComplete();
        }
    }
};

DynamicSongManager* DynamicSongManager::get() {
    static auto* instance = new DynamicSongManager();
    return instance;
}

DynamicSongManager::~DynamicSongManager() {
    if (paimon::isRuntimeShuttingDown()) {
        m_fadeNode = nullptr;
        m_streamPollNode = nullptr;
        m_streamRetireNode = nullptr;
        m_handoffWatchNode = nullptr;
        m_retiringStreamSounds.clear();
        return;
    }

    if (m_fadeNode) {
        m_fadeNode->cancel();
        m_fadeNode->release();
        m_fadeNode = nullptr;
    }

    stopStreamingPreview();

    for (auto* sound : m_retiringStreamSounds) {
        if (sound) sound->release();
    }
    m_retiringStreamSounds.clear();

    if (m_streamPollNode) {
        m_streamPollNode->unscheduleAllSelectors();
        m_streamPollNode->release();
        m_streamPollNode = nullptr;
    }

    if (m_streamRetireNode) {
        m_streamRetireNode->unscheduleAllSelectors();
        m_streamRetireNode->release();
        m_streamRetireNode = nullptr;
    }

    if (m_handoffWatchNode) {
        m_handoffWatchNode->unscheduleAllSelectors();
        m_handoffWatchNode->release();
        m_handoffWatchNode = nullptr;
    }
}

void DynamicSongManager::enterLayer(DynSongLayer layer) {
    m_currentLayer = layer;
}

void DynamicSongManager::exitLayer(DynSongLayer layer) {
    if (m_currentLayer == layer) {
        m_currentLayer = DynSongLayer::None;
    }
}

float DynamicSongManager::getFadeDurationSec() const {
    return dynsong::config().fadeSeconds;
}

float DynamicSongManager::dynamicTargetVolume() const {
    auto* engine = FMODAudioEngine::sharedEngine();
    float const base = engine ? engine->m_musicVolume : 1.0f;
    return std::clamp(base * (dynsong::config().volumePct / 100.f), 0.0f, 1.0f);
}

// streaming previews use their own channel; local songs use the shared group.
FMOD::ChannelControl* DynamicSongManager::currentChannelControl() const {
    if (m_streamingPreview && m_previewChannel) {
        return static_cast<FMOD::ChannelControl*>(m_previewChannel);
    }
    auto* engine = FMODAudioEngine::sharedEngine();
    if (!engine) return nullptr;
    return static_cast<FMOD::ChannelControl*>(engine->m_backgroundMusicChannel);
}

void DynamicSongManager::fadeVolume(float from, float to, float durationSec, PostFadeAction action) {
    if (!m_fadeNode) {
        m_fadeNode = DynSongFadeNode::create();
        if (!m_fadeNode) return;
        m_fadeNode->retain();
    }
    m_postFadeAction = action;
    m_fadeNode->startFade(from, to, durationSec);
}

void DynamicSongManager::cancelFade() {
    if (m_fadeNode && m_fadeNode->isActive()) {
        m_fadeNode->cancel();
    }
    m_postFadeAction = PostFadeAction::None;
}

int DynamicSongManager::resolveLevelKey(GJGameLevel* level) {
    if (!level) return 0;
    int id = level->m_levelID.value();
    if (id > 0) return id;
    return dynsong::core::resolveLocalLevelKey(
        level->m_levelName, level->m_songID, level->m_audioTrack);
}

std::string DynamicSongManager::resolveSongDisplayName(GJGameLevel* level, std::string const& songPath) {
    if (songPath.rfind("[stream:", 0) == 0) {
        int sid = level ? level->m_songID : 0;
        return sid > 0 ? fmt::format("Stream #{}", sid) : std::string("Stream");
    }
    if (level) {
        int sid = level->m_songID;
        if (sid > 0) {
            if (auto* mdm = MusicDownloadManager::sharedState()) {
                if (auto* info = mdm->getSongInfoObject(sid); info && !info->m_songName.empty()) {
                    return info->m_songName;
                }
            }
        } else {
            std::string title = LevelTools::getAudioTitle(level->m_audioTrack);
            if (!title.empty()) return title;
        }
    }
    return fileName(songPath);
}

void DynamicSongManager::captureMenuPositionIfNeeded(FMODAudioEngine* engine) {
    auto* gm = GameManager::get();
    if (!engine || !gm) return;
    std::string menuTrack = gm->getMenuMusicFile();
    if (engine->isMusicPlaying(0) && !menuTrack.empty() && engine->getActiveMusic(0) == menuTrack) {
        m_savedMenuPos = engine->getMusicTimeMS(0);
        m_savedMenuTrack = std::move(menuTrack);
    }
}

void DynamicSongManager::onFadeComplete() {
    auto* engine = FMODAudioEngine::sharedEngine();
    float menuVol = engine ? engine->m_musicVolume : 1.0f;
    auto const action = std::exchange(m_postFadeAction, PostFadeAction::None);

    switch (action) {
    case PostFadeAction::PlayPending: {
        stopStreamingPreview();
        std::string nextPath = std::move(m_pendingSongPath);
        m_pendingSongPath.clear();
        int const nextLevelID = std::exchange(m_pendingLevelID, 0);
        std::string nextLevelName = std::move(m_pendingLevelName);
        m_pendingLevelName.clear();
        std::string nextSongDisplay = std::move(m_pendingSongDisplay);
        m_pendingSongDisplay.clear();

        if (nextPath.empty()) {
            goIdle();
            break;
        }

        playOnMainChannel(nextPath, 0.0f);
        applyStartPosition(nextLevelID);
        m_activeSongPath = std::move(nextPath);
        m_currentPlayingLevelID = nextLevelID;
        m_currentLevelName = std::move(nextLevelName);
        m_currentSongDisplayName = std::move(nextSongDisplay);
        m_state = DynState::FadingIn;
        m_lastFadeCompleteTime = std::chrono::steady_clock::now();

        auto const& sub = dynsong::config().submerge;
        auto const sinceGameplay = std::chrono::steady_clock::now() - m_surfaceRequestTime;
        bool const surface = m_surfaceLevelID != 0 && m_surfaceLevelID == nextLevelID
                          && sinceGameplay < std::chrono::seconds(15)
                          && sub.enabled && sub.onLevelExit;
        m_surfaceLevelID = 0;
        if (surface) {
            SubmergeEffect::get().bindTarget(currentChannelControl());
            SubmergeEffect::get().snapTo(1.0f);
            SubmergeEffect::get().rampTo(0.0f, sub.surfaceSeconds);
        } else {
            SubmergeEffect::get().release();
        }

        fadeVolume(0.0f, dynamicTargetVolume(), getFadeDurationSec(), PostFadeAction::None);
        break;
    }
    case PostFadeAction::RestoreMenu: {
        stopStreamingPreview();
        SubmergeEffect::get().release();
        m_activeSongPath.clear();
        m_currentPlayingLevelID = 0;
        m_currentLevelName.clear();
        m_currentSongDisplayName.clear();
        m_pendingSongPath.clear();
        m_pendingLevelID = 0;
        m_pendingLevelName.clear();
        m_pendingSongDisplay.clear();
        m_currentLayer = DynSongLayer::None;
        m_state = DynState::Idle;
        paimon::setDynamicSongInteropActive(false);
        AudioContextCoordinator::get().clearDynamicAudio();
        bool const loaded = loadMenuTrack(0.0f);
        if (loaded) {
            fadeVolume(0.0f, menuVol, getFadeDurationSec(), PostFadeAction::None);
        }
        break;
    }
    case PostFadeAction::Cleanup:
        stopStreamingPreview();
        SubmergeEffect::get().release();
        m_state = DynState::Idle;
        break;

    case PostFadeAction::None:
        if (m_state == DynState::FadingIn) {
            m_state = DynState::Playing;
            m_lastFadeCompleteTime = std::chrono::steady_clock::now();
        }
        break;
    }
}

void DynamicSongManager::playOnMainChannel(const std::string& songPath, float startVolume) {
    auto engine = FMODAudioEngine::sharedEngine();
    if (!engine) return;

    paimon::audio::clearMusicGroupPause();
    {
        SelfPlayMusicScope scope;
        engine->playMusic(songPath, true, 0.0f, 0);
    }

    if (engine->m_backgroundMusicChannel) {
        engine->m_backgroundMusicChannel->setVolume(startVolume);
    }

    AudioContextCoordinator::get().claimDynamicAudio();
}

bool DynamicSongManager::loadMenuTrack(float startVolume) {
    if (isInGameplayOrEditor()) return false;
    auto engine = FMODAudioEngine::sharedEngine();
    auto gm = GameManager::get();
    if (!engine || !gm) return false;
    if (gm->getGameVariable("0122")) return false;
    if (engine->m_musicVolume <= 0.0f) return false;
    if (paimon::isVideoAudioInteropActive()) return false;

    auto const& menuPlayer = paimon::menumusic::MenuMusicPlayer::get();
    if (menuPlayer.isManagingPlayback() &&
        (menuPlayer.isPaused() || menuPlayer.state().currentTrackId.rfind("spotify_", 0) == 0)) {
        m_savedMenuPos = 0;
        m_savedMenuTrack.clear();
        return false;
    }

    paimon::audio::clearMusicGroupPause();
    std::string menuTrack = gm->getMenuMusicFile();
    {
        SelfPlayMusicScope scope;
        engine->playMusic(menuTrack, true, 0.0f, 0);
    }

    if (engine->m_backgroundMusicChannel) {
        engine->m_backgroundMusicChannel->setVolume(startVolume);
    }

    if (m_savedMenuPos > 0 && !m_savedMenuTrack.empty() && m_savedMenuTrack == menuTrack) {
        unsigned int lengthMs = 0;
        if (auto* bgCh = getMainBgChannel(engine)) {
            FMOD::Sound* sound = nullptr;
            if (bgCh->getCurrentSound(&sound) == FMOD_OK && sound) {
                sound->getLength(&lengthMs, FMOD_TIMEUNIT_MS);
            }
        }
        if (lengthMs == 0 || m_savedMenuPos < lengthMs) {
            engine->setMusicTimeMS(m_savedMenuPos, true, 0);
        }
    }
    m_savedMenuPos = 0;
    m_savedMenuTrack.clear();
    AudioContextCoordinator::get().markMenuAudioOwner();
    return true;
}

void DynamicSongManager::applyRandomSeek(FMOD::Channel* existingCh) {
    auto engine = FMODAudioEngine::sharedEngine();
    auto* bgCh = existingCh ? existingCh : getMainBgChannel(engine);
    if (!bgCh) return;

    FMOD::Sound* currentSound = nullptr;
    bgCh->getCurrentSound(&currentSound);
    if (!currentSound) return;

    unsigned int lengthMs = 0;
    currentSound->getLength(&lengthMs, FMOD_TIMEUNIT_MS);
    if (lengthMs <= 10000) return;

    auto const& cfg = dynsong::config();
    unsigned int minStart = static_cast<unsigned int>(lengthMs * (cfg.randomMinPct / 100.f));
    unsigned int maxStart = static_cast<unsigned int>(lengthMs * (cfg.randomMaxPct / 100.f));
    if (maxStart <= minStart) return;

    bgCh->setPosition(nextRandomIn(minStart, maxStart), FMOD_TIMEUNIT_MS);
}

void DynamicSongManager::applyStartPosition(int levelID, FMOD::Channel* existingCh) {
    auto const& cfg = dynsong::config();

    switch (cfg.startMode) {
    case dynsong::StartMode::Beginning: {
        auto engine = FMODAudioEngine::sharedEngine();
        auto* bgCh = existingCh ? existingCh : getMainBgChannel(engine);
        if (bgCh) bgCh->setPosition(0, FMOD_TIMEUNIT_MS);
        return;
    }
    case dynsong::StartMode::Resume: {
        auto it = m_resumePositions.find(levelID);
        if (it == m_resumePositions.end() || it->second == 0) {
            applyRandomSeek(existingCh);
            return;
        }
        auto engine = FMODAudioEngine::sharedEngine();
        auto* bgCh = existingCh ? existingCh : getMainBgChannel(engine);
        if (!bgCh) return;

        FMOD::Sound* currentSound = nullptr;
        bgCh->getCurrentSound(&currentSound);
        unsigned int lengthMs = 0;
        if (currentSound) currentSound->getLength(&lengthMs, FMOD_TIMEUNIT_MS);

        // clamp positions saved by older versions.
        if (lengthMs > 0 && it->second < lengthMs) {
            bgCh->setPosition(it->second, FMOD_TIMEUNIT_MS);
        } else {
            applyRandomSeek(existingCh);
        }
        return;
    }
    case dynsong::StartMode::Random:
    case dynsong::StartMode::Count:
        break;
    }
    applyRandomSeek(existingCh);
}

void DynamicSongManager::rememberPosition() {
    if (dynsong::config().startMode != dynsong::StartMode::Resume) return;
    if (m_currentPlayingLevelID == 0 || m_streamingPreview) return;

    auto* bgCh = getMainBgChannel(FMODAudioEngine::sharedEngine());
    if (!bgCh) return;

    unsigned int posMs = 0;
    if (bgCh->getPosition(&posMs, FMOD_TIMEUNIT_MS) != FMOD_OK || posMs == 0) return;

    if (m_resumePositions.size() >= MAX_RESUME_LEVELS
        && !m_resumePositions.count(m_currentPlayingLevelID)) {
        m_resumePositions.erase(m_resumePositions.begin());
    }
    m_resumePositions[m_currentPlayingLevelID] = posMs;
}

std::vector<std::string> DynamicSongManager::getAllSongPaths(GJGameLevel* level) {
    std::vector<std::string> paths;
    if (!level) return paths;

    std::set<int> seenIds;
    auto mdm = MusicDownloadManager::sharedState();

    if (level->m_songID > 0) {
        if (mdm && mdm->isSongDownloaded(level->m_songID)) {
            std::string p = mdm->pathForSong(level->m_songID);
            if (!p.empty()) paths.push_back(std::move(p));
            seenIds.insert(level->m_songID);
        }
    } else {
        std::string filename = LevelTools::getAudioFileName(level->m_audioTrack);
        std::string fullPath = CCFileUtils::sharedFileUtils()->fullPathForFilename(filename.c_str(), false);
        if (fullPath.empty()) fullPath = filename;
        if (!fullPath.empty()) paths.push_back(std::move(fullPath));
    }

    std::string songIdsStr = level->m_songIDs;
    if (!songIdsStr.empty() && mdm) {
        std::stringstream ss(songIdsStr);
        std::string token;
        while (std::getline(ss, token, ',')) {
            auto start = token.find_first_not_of(" \t");
            auto end = token.find_last_not_of(" \t");
            if (start == std::string::npos) continue;
            token = token.substr(start, end - start + 1);
            if (token.empty()) continue;

            auto songIdResult = geode::utils::numFromString<int>(token);
            if (!songIdResult) continue;
            int songId = songIdResult.unwrap();
            if (songId <= 0 || seenIds.count(songId)) continue;
            seenIds.insert(songId);

            if (mdm->isSongDownloaded(songId)) {
                std::string p = mdm->pathForSong(songId);
                if (!p.empty()) paths.push_back(std::move(p));
            }
        }
    }

    return paths;
}

std::string DynamicSongManager::getNextRotationSong(GJGameLevel* level) {
    auto allPaths = getAllSongPaths(level);
    if (allPaths.size() <= 1) {
        return allPaths.empty() ? "" : allPaths[0];
    }

    switch (dynsong::config().rotationMode) {
    case dynsong::RotationMode::First:
        return allPaths[0];
    case dynsong::RotationMode::Random: {
        std::vector<std::string> candidates;
        candidates.reserve(allPaths.size());
        for (auto const& p : allPaths) {
            if (!sameAudioFile(p, m_activeSongPath)) {
                candidates.push_back(p);
            }
        }
        auto const& pool = candidates.empty() ? allPaths : candidates;
        return pool[nextRandomIn<size_t>(0, pool.size() - 1)];
    }
    case dynsong::RotationMode::Rotate:
    case dynsong::RotationMode::Count:
        break;
    }

    int levelKey = resolveLevelKey(level);
    auto it = m_songRotationCache.find(levelKey);
    if (it == m_songRotationCache.end()) {
        if (m_songRotationCache.size() >= MAX_ROTATION_CACHE_LEVELS) {
            m_songRotationCache.erase(m_songRotationCache.begin());
        }
        it = m_songRotationCache.emplace(levelKey, std::vector<std::string>{}).first;
    }
    return dynsong::core::popNextRotationSong(it->second, allPaths, m_activeSongPath);
}

void DynamicSongManager::playSong(GJGameLevel* level) {
    if (!Mod::get()->getSettingValue<bool>("dynamic-song")) return;
    if (!level) return;
    if (!isInValidLayer()) return;
    if (AudioContextCoordinator::get().isEditorActive()
        || LevelEditorLayer::get() != nullptr
        || paimon::isEditorScene()) {
        return;
    }
    if (m_currentLayer == DynSongLayer::LevelSelect && !dynsong::config().inLevelSelect) return;
    if (GameManager::get()->getGameVariable("0122")) return;
    if (paimon::isVideoAudioInteropActive()) return;
    auto* engine = FMODAudioEngine::sharedEngine();
    if (!engine || engine->m_musicVolume <= 0.0f) {
        // the stream never joined the music group, so slider silence can't stop
        // it: tear it down instead of leaving it buffering.
        if (m_streamingPreview || isStreamingPreviewPending() || m_awaitingDownloadOnly) {
            cancelFade();
            goIdle();
        }
        return;
    }

    int const levelKey = resolveLevelKey(level);
    {
        auto now = std::chrono::steady_clock::now();
        auto elapsed = now - m_lastPlaySongTime;
        if (levelKey == m_lastPlaySongLevelKey && elapsed < std::chrono::milliseconds(200)) return;
        m_lastPlaySongTime = now;
        m_lastPlaySongLevelKey = levelKey;
    }
    {
        paimon::HookContext ctx;
        ctx.action = "dynamic-play";
        ctx.levelID = level->m_levelID.value();
        auto result = paimon::HookInterceptor::get().runPreHooks(ctx);
        if (!result.isAllowed()) return;
    }

    float const targetVol = dynamicTargetVolume();

    if (isHandingOff()) {
        if (levelKey == m_currentPlayingLevelID || levelKey == m_handoffLevelID) {
            cancelGameplayHandoff();
            return;
        }
        finishGameplayHandoff();
    }

    if (levelKey != m_currentPlayingLevelID && (m_streamingPreview || isStreamingPreviewPending() || m_awaitingDownloadOnly)) {
        cancelFade();
        goIdle();
    }

    if (isActive() && levelKey == m_currentPlayingLevelID && !m_activeSongPath.empty()) {
        if (m_state == DynState::Playing || m_state == DynState::FadingIn) {
            paimon::setDynamicSongInteropActive(true);
            return;
        }
    }

    std::string songPath;
    if (m_state != DynState::Idle && levelKey == m_currentPlayingLevelID && !m_activeSongPath.empty()) {
        songPath = m_activeSongPath;
    } else {
        songPath = getNextRotationSong(level);
    }
    if (songPath.empty()) {
        if (m_state != DynState::Idle) {
            rememberPosition();
            cancelFade();
            SubmergeEffect::get().release();
            bool const wasSuspended = hasSuspendedPlayback();
            goIdle();
            if (!wasSuspended && !dynsong::config().streamPreview) {
                loadMenuTrack(engine->m_musicVolume);
            }
        }
        startStreamingPreview(level);
        return;
    }

    bool const wasSuspended = hasSuspendedPlayback();
    if (wasSuspended) {
        m_state = DynState::Idle;
    }

    cancelFade();

    std::string const levelName = level->m_levelName;
    std::string const songDisplay = resolveSongDisplayName(level, songPath);

    if (m_state == DynState::Idle) {
        if (!wasSuspended) {
            captureMenuPositionIfNeeded(engine);
        }
        m_activeSongPath = songPath;
        m_currentPlayingLevelID = levelKey;
        m_currentLevelName = levelName;
        m_currentSongDisplayName = songDisplay;
        m_pendingSongPath.clear();
        m_pendingLevelID = 0;
        m_pendingLevelName.clear();
        m_pendingSongDisplay.clear();
        paimon::setDynamicSongInteropActive(true);

        playOnMainChannel(songPath, 0.0f);
        applyStartPosition(levelKey);
        m_state = DynState::FadingIn;

        auto const& sub = dynsong::config().submerge;
        auto const sinceGameplay = std::chrono::steady_clock::now() - m_surfaceRequestTime;
        bool const surface = m_surfaceLevelID != 0 && m_surfaceLevelID == levelKey
                          && sinceGameplay < std::chrono::seconds(15)
                          && sub.enabled && sub.onLevelExit;
        m_surfaceLevelID = 0;
        if (surface) {
            SubmergeEffect::get().bindTarget(currentChannelControl());
            SubmergeEffect::get().snapTo(1.0f);
            SubmergeEffect::get().rampTo(0.0f, sub.surfaceSeconds);
        } else {
            SubmergeEffect::get().release();
        }

        fadeVolume(0.0f, targetVol, getFadeDurationSec(), PostFadeAction::None);
    } else if (m_state == DynState::FadingOut && sameAudioFile(songPath, m_activeSongPath) && isOurSoundPlaying()) {
        float const currentVol = getDynamicVolume();
        m_currentPlayingLevelID = levelKey;
        m_currentLevelName = levelName;
        m_currentSongDisplayName = songDisplay;
        m_pendingSongPath.clear();
        m_pendingLevelID = 0;
        m_pendingLevelName.clear();
        m_pendingSongDisplay.clear();
        paimon::setDynamicSongInteropActive(true);
        m_state = DynState::FadingIn;
        if (SubmergeEffect::get().isEngaged()) {
            SubmergeEffect::get().rampTo(0.0f, getFadeDurationSec());
        }
        float const ratio = std::clamp(
            (targetVol - currentVol) / std::max(targetVol, 0.01f), 0.15f, 1.0f);
        fadeVolume(currentVol, targetVol, getFadeDurationSec() * ratio, PostFadeAction::None);
    } else {
        rememberPosition();
        float const currentVol = getDynamicVolume();
        if (currentVol <= 0.01f) {
            stopStreamingPreview();
            SubmergeEffect::get().release();
            m_activeSongPath = songPath;
            m_currentPlayingLevelID = levelKey;
            m_currentLevelName = levelName;
            m_currentSongDisplayName = songDisplay;
            m_pendingSongPath.clear();
            m_pendingLevelID = 0;
            m_pendingLevelName.clear();
            m_pendingSongDisplay.clear();
            paimon::setDynamicSongInteropActive(true);
            playOnMainChannel(songPath, 0.0f);
            applyStartPosition(levelKey);
            m_state = DynState::FadingIn;
            fadeVolume(0.0f, targetVol, getFadeDurationSec(), PostFadeAction::None);
        } else {
            m_pendingSongPath = songPath;
            m_pendingLevelID = levelKey;
            m_pendingLevelName = levelName;
            m_pendingSongDisplay = songDisplay;
            paimon::setDynamicSongInteropActive(true);
            m_state = DynState::FadingOut;
            float const ratio = std::clamp(
                currentVol / std::max(targetVol, 0.01f), 0.15f, 1.0f);
            fadeVolume(currentVol, 0.0f, getFadeDurationSec() * ratio, PostFadeAction::PlayPending);
        }
    }

    AudioContextCoordinator::get().claimDynamicAudio();
}

void DynamicSongManager::goIdle() {
    stopStreamingPreview();
    m_activeSongPath.clear();
    m_currentPlayingLevelID = 0;
    m_currentLevelName.clear();
    m_currentSongDisplayName.clear();
    m_pendingSongPath.clear();
    m_pendingLevelID = 0;
    m_pendingLevelName.clear();
    m_pendingSongDisplay.clear();
    m_state = DynState::Idle;
    paimon::setDynamicSongInteropActive(false);
    AudioContextCoordinator::get().clearDynamicAudio();
}

void DynamicSongManager::stopSong() {
    if (!isActive()) return;

    cancelFade();
    stopHandoffWatch();
    rememberPosition();
    m_surfaceLevelID = 0;
    m_handoffLayer = DynSongLayer::None;
    m_handoffLevelID = 0;
    m_pendingSongPath.clear();
    m_pendingLevelID = 0;
    m_pendingLevelName.clear();
    m_pendingSongDisplay.clear();

    // download-watch mode has no local channel to fade; stop polling and go idle.
    if (m_awaitingDownloadOnly) {
        goIdle();
        m_currentLayer = DynSongLayer::None;
        return;
    }

    if (isStreamingPreviewPending() && !m_streamingPreview) {
        goIdle();
        m_currentLayer = DynSongLayer::None;
        return;
    }

    if (hasSuspendedPlayback()) {
        goIdle();
        m_currentLayer = DynSongLayer::None;
        SubmergeEffect::get().release();
        auto* fmod = FMODAudioEngine::sharedEngine();
        loadMenuTrack(fmod ? fmod->m_musicVolume : 1.0f);
        return;
    }

    m_activeSongPath.clear();
    m_currentPlayingLevelID = 0;
    m_currentLevelName.clear();
    m_currentSongDisplayName.clear();
    m_currentLayer = DynSongLayer::None;
    paimon::setDynamicSongInteropActive(false);
    AudioContextCoordinator::get().clearDynamicAudio();

    float currentVol = getDynamicVolume();
    m_state = DynState::FadingOut;
    if (SubmergeEffect::get().isEngaged()) {
        SubmergeEffect::get().rampTo(0.0f, getFadeDurationSec());
    }
    fadeVolume(std::max(currentVol, 0.01f), 0.0f, getFadeDurationSec(), PostFadeAction::RestoreMenu);
}

void DynamicSongManager::fadeOutForLevelStart() {
    if (!isActive()) return;

    cancelFade();
    stopHandoffWatch();
    rememberPosition();
    m_surfaceLevelID = 0;
    m_handoffLayer = DynSongLayer::None;
    m_handoffLevelID = 0;
    m_pendingSongPath.clear();
    m_pendingLevelID = 0;
    m_pendingLevelName.clear();
    m_pendingSongDisplay.clear();

    if (hasSuspendedPlayback()) {
        goIdle();
        SubmergeEffect::get().release();
        m_currentLayer = DynSongLayer::None;
        return;
    }

    // no local channel in download-watch mode; stop polling.
    if (m_awaitingDownloadOnly) {
        goIdle();
        m_currentLayer = DynSongLayer::None;
        return;
    }

    if (isStreamingPreviewPending() && !m_streamingPreview) {
        goIdle();
        m_currentLayer = DynSongLayer::None;
        return;
    }

    m_activeSongPath.clear();
    m_currentPlayingLevelID = 0;
    m_currentLevelName.clear();
    m_currentSongDisplayName.clear();
    m_currentLayer = DynSongLayer::None;
    paimon::setDynamicSongInteropActive(false);
    AudioContextCoordinator::get().clearDynamicAudio();

    float currentVol = getDynamicVolume();

    if (currentVol <= 0.01f) {
        stopStreamingPreview();
        SubmergeEffect::get().release();
        m_state = DynState::Idle;
        return;
    }

    m_state = DynState::FadingOut;
    if (SubmergeEffect::get().isEngaged()) {
        SubmergeEffect::get().rampTo(0.0f, getFadeDurationSec());
    }
    fadeVolume(currentVol, 0.0f, getFadeDurationSec(), PostFadeAction::Cleanup);
}

namespace {

// watch for the level to start, cancellation, or leaving the screen.
class DynHandoffWatchNode : public CCNode {
public:
    static DynHandoffWatchNode* create() {
        auto* node = new DynHandoffWatchNode();
        if (node && node->init()) { node->autorelease(); return node; }
        CC_SAFE_DELETE(node);
        return nullptr;
    }

    void start() {
        auto* scheduler = safeScheduler();
        if (!scheduler) return;
        scheduler->unscheduleSelector(schedule_selector(DynHandoffWatchNode::onTick), this);
        scheduler->scheduleSelector(
            schedule_selector(DynHandoffWatchNode::onTick),
            this, 0.1f, kCCRepeatForever, 0.0f, false
        );
    }

    void stop() {
        if (auto* scheduler = safeScheduler()) {
            scheduler->unscheduleSelector(schedule_selector(DynHandoffWatchNode::onTick), this);
        }
    }

private:
    void onTick(float dt) {
        if (paimon::isRuntimeShuttingDown()) {
            stop();
            return;
        }
        DynamicSongManager::get()->handoffWatchTick(dt);
    }
};

bool levelScreenStillShowing() {
    auto* director = CCDirector::get();
    if (!director) return false;
    auto* scene = director->getRunningScene();
    if (!scene) return false;
    return paimon::safeGetChildByType<LevelInfoLayer>(scene, 0) != nullptr
        || paimon::safeGetChildByType<LevelSelectLayer>(scene, 0) != nullptr
        || paimon::safeGetChildByType<EditLevelLayer>(scene, 0) != nullptr;
}

bool sceneIsTransitioningOrBlocked() {
    auto* director = CCDirector::get();
    if (!director) return false;
    auto* scene = director->getRunningScene();
    if (!scene) return false;

    if (auto* lil = paimon::safeGetChildByType<LevelInfoLayer>(scene, 0)) {
        if (lil->m_isBusy || lil->m_playScene != nullptr) return true;
    }
    if (auto* ell = paimon::safeGetChildByType<EditLevelLayer>(scene, 0)) {
        if (ell->m_exiting) return true;
    }

    auto isBlocker = [](CCNode* node) {
        if (!node->isVisible()) return false;
        return typeinfo_cast<FLAlertLayer*>(node) != nullptr
            || typeinfo_cast<LoadingCircle*>(node) != nullptr;
    };

    bool blocked = false;
    paimon::forEachChild(scene, [&](CCNode* child) -> bool {
        if (isBlocker(child)) { blocked = true; return false; }
        paimon::forEachChild(child, [&](CCNode* grandChild) -> bool {
            if (isBlocker(grandChild)) { blocked = true; return false; }
            return true;
        });
        return !blocked;
    });
    return blocked;
}

}

void DynamicSongManager::startHandoffWatch() {
    if (paimon::isRuntimeShuttingDown()) return;
    if (!m_handoffWatchNode) {
        m_handoffWatchNode = DynHandoffWatchNode::create();
        if (!m_handoffWatchNode) return;
        m_handoffWatchNode->retain();
    }
    static_cast<DynHandoffWatchNode*>(m_handoffWatchNode)->start();
}

void DynamicSongManager::stopHandoffWatch() {
    if (!m_handoffWatchNode) return;
    if (paimon::isRuntimeShuttingDown()) return;
    static_cast<DynHandoffWatchNode*>(m_handoffWatchNode)->stop();
}

void DynamicSongManager::handoffWatchTick(float dt) {
    if (paimon::isRuntimeShuttingDown() || m_state != DynState::Handoff) {
        stopHandoffWatch();
        return;
    }

    if (PlayLayer::get() || LevelEditorLayer::get()) {
        finishGameplayHandoff();
        return;
    }

    m_handoffClock += dt;
    if (m_handoffClock < dynsong::config().submerge.holdSeconds) return;

    auto* director = CCDirector::get();
    if (!director || director->getNextScene() || director->isSendCleanupToScene()) return;

    if (!levelScreenStillShowing()) {
        finishGameplayHandoff();
        return;
    }

    if (!sceneIsTransitioningOrBlocked()) {
        cancelGameplayHandoff();
    }
}

void DynamicSongManager::submergeForLevelStart() {
    auto const& sub = dynsong::config().submerge;

    bool const audible = (m_state == DynState::Playing
                          || m_state == DynState::FadingIn
                          || (m_state == DynState::FadingOut && m_postFadeAction == PostFadeAction::PlayPending))
                      && !m_activeSongPath.empty();
    if (!sub.enabled || !isActive() || !audible) {
        fadeOutForLevelStart();
        return;
    }

    float const currentVol = getDynamicVolume();
    cancelFade();
    rememberPosition();

    m_handoffLayer = m_currentLayer;
    m_handoffLevelID = m_currentPlayingLevelID;
    m_handoffClock = 0.f;
    m_currentLayer = DynSongLayer::None;
    m_pendingSongPath.clear();
    m_pendingLevelID = 0;
    m_pendingLevelName.clear();
    m_pendingSongDisplay.clear();
    paimon::setDynamicSongInteropActive(false);
    AudioContextCoordinator::get().clearDynamicAudio();

    m_state = DynState::Handoff;

    float const targetVol = dynamicTargetVolume();
    if (currentVol < targetVol - 0.02f) {
        fadeVolume(currentVol, targetVol, std::min(sub.diveSeconds, getFadeDurationSec()), PostFadeAction::None);
    } else {
        setDynamicVolume(targetVol);
    }

    SubmergeEffect::get().bindTarget(currentChannelControl());
    SubmergeEffect::get().rampTo(1.0f, sub.diveSeconds);
    startHandoffWatch();

    log::info("[DynSong] submergeForLevelStart: levelID={} dive={}s",
              m_handoffLevelID, sub.diveSeconds);
}

void DynamicSongManager::finishGameplayHandoff(int levelID) {
    stopHandoffWatch();

    int const surfaceID = levelID != 0 ? levelID : m_handoffLevelID;
    rememberPosition();

    resetToIdle(true);

    auto const& sub = dynsong::config().submerge;
    m_surfaceLevelID = (sub.enabled && sub.onLevelExit) ? surfaceID : 0;
    m_surfaceRequestTime = std::chrono::steady_clock::now();
}

void DynamicSongManager::finishGameplayHandoff(GJGameLevel* level) {
    finishGameplayHandoff(level ? resolveLevelKey(level) : 0);
}

void DynamicSongManager::cancelGameplayHandoff() {
    if (m_state != DynState::Handoff) return;
    stopHandoffWatch();

    auto const& cfg = dynsong::config();

    m_currentLayer = m_handoffLayer;
    m_handoffLayer = DynSongLayer::None;
    m_handoffLevelID = 0;
    m_surfaceLevelID = 0;
    m_state = m_activeSongPath.empty() ? DynState::Idle : DynState::Playing;

    AudioContextCoordinator::get().abortGameplayTransition(m_currentLayer);

    if (m_state == DynState::Idle) {
        SubmergeEffect::get().release();
        return;
    }

    paimon::setDynamicSongInteropActive(true);
    AudioContextCoordinator::get().claimDynamicAudio();
    m_lastFadeCompleteTime = std::chrono::steady_clock::now();

    setDynamicVolume(dynamicTargetVolume());
    SubmergeEffect::get().bindTarget(currentChannelControl());
    SubmergeEffect::get().rampTo(0.0f, cfg.submerge.surfaceSeconds);

    log::info("[DynSong] cancelGameplayHandoff: surfacing levelID={}", m_currentPlayingLevelID);
}

void DynamicSongManager::forceKill() {
    resetToIdle(false);
    m_surfaceLevelID = 0;
}

void DynamicSongManager::stopForEditor() {
    resetToIdle(true);
    m_surfaceLevelID = 0;
}

void DynamicSongManager::resetToIdle(bool stopOwnSound) {
    cancelFade();
    stopStreamingPreview();
    stopHandoffWatch();
    SubmergeEffect::get().release();

    bool const shuttingDown = paimon::isRuntimeShuttingDown();
    auto* sched = safeScheduler();

    if (m_fadeNode) {
        m_fadeNode->cancel();
        if (!shuttingDown || sched) m_fadeNode->release();
        m_fadeNode = nullptr;
    }

    if (shuttingDown) {
        if (m_streamPollNode) {
            if (sched) m_streamPollNode->unscheduleAllSelectors();
            if (sched) m_streamPollNode->release();
            m_streamPollNode = nullptr;
        }
        if (m_streamRetireNode) {
            if (sched) m_streamRetireNode->unscheduleAllSelectors();
            if (sched) m_streamRetireNode->release();
            m_streamRetireNode = nullptr;
        }
        if (m_handoffWatchNode) {
            if (sched) m_handoffWatchNode->unscheduleAllSelectors();
            if (sched) m_handoffWatchNode->release();
            m_handoffWatchNode = nullptr;
        }
        m_retiringStreamSounds.clear();
    }

    bool const ourSound = !shuttingDown && stopOwnSound && isOurSoundPlaying();

    m_state = DynState::Idle;
    m_currentLayer = DynSongLayer::None;
    m_handoffLayer = DynSongLayer::None;
    m_handoffLevelID = 0;
    m_activeSongPath.clear();
    m_pendingSongPath.clear();
    m_pendingLevelID = 0;
    m_pendingLevelName.clear();
    m_pendingSongDisplay.clear();
    m_currentPlayingLevelID = 0;
    m_currentLevelName.clear();
    m_currentSongDisplayName.clear();
    m_savedMenuPos = 0;
    m_savedMenuTrack.clear();
    m_savedDynamicPosMs = 0;
    paimon::setDynamicSongInteropActive(false);
    AudioContextCoordinator::get().clearDynamicAudio();

    if (!shuttingDown) {
        auto engine = FMODAudioEngine::sharedEngine();
        if (engine && engine->m_backgroundMusicChannel) {
            if (ourSound) engine->m_backgroundMusicChannel->stop();
            engine->m_backgroundMusicChannel->setVolume(engine->m_musicVolume);
        }
    }
}

bool DynamicSongManager::isOurSoundPlaying() const {
    if (m_activeSongPath.empty()) return false;
    if (m_streamingPreview) return m_previewChannel != nullptr;

    auto* engine = FMODAudioEngine::sharedEngine();
    if (!engine) return false;

    if (engine->isMusicPlaying(m_activeSongPath, 0)) {
        return true;
    }

    std::string active = engine->getActiveMusic(0);
    if (!active.empty()) {
        return sameAudioFile(m_activeSongPath, active);
    }

    auto* bgCh = getMainBgChannel(engine);
    if (!bgCh) return false;

    FMOD::Sound* currentSound = nullptr;
    bgCh->getCurrentSound(&currentSound);
    if (!currentSound) return false;

    char nameBuffer[512] = {};
    currentSound->getName(nameBuffer, sizeof(nameBuffer));
    std::string currentName(nameBuffer);
    if (currentName.empty()) return false;

    return sameAudioFile(m_activeSongPath, currentName);
}

void DynamicSongManager::suspendPlaybackForExternalAudio() {
    cancelFade();
    stopHandoffWatch();
    rememberPosition();
    SubmergeEffect::get().release();

    if (m_streamingPreview || isStreamingPreviewPending() || m_awaitingDownloadOnly) {
        goIdle();
        return;
    }

    auto engine = FMODAudioEngine::sharedEngine();
    if (engine && engine->m_backgroundMusicChannel) {
        auto* bgCh = getMainBgChannel(engine);
        if (bgCh) {
            unsigned int posMs = 0;
            if (bgCh->getPosition(&posMs, FMOD_TIMEUNIT_MS) == FMOD_OK) {
                m_savedDynamicPosMs = posMs;
            }
        }
        engine->m_backgroundMusicChannel->stop();
    }

    m_state = DynState::Suspended;
    paimon::setDynamicSongInteropActive(false);
    AudioContextCoordinator::get().clearDynamicAudio();
}

void DynamicSongManager::resumeSuspendedPlayback() {
    if (m_state != DynState::Suspended) return;

    log::info("[DynSong] resumeSuspendedPlayback: path='{}' layer={} posMs={}",
              m_activeSongPath, static_cast<int>(m_currentLayer), m_savedDynamicPosMs);

    if (!Mod::get()->getSettingValue<bool>("dynamic-song")
        || isInGameplayOrEditor()
        || GameManager::get()->getGameVariable("0122")
        || paimon::isVideoAudioInteropActive()
        || paimon::isProfileMusicInteropActive()) {
        log::info("[DynSong] resumeSuspendedPlayback: gated, idle");
        goIdle();
        return;
    }

    auto* engine = FMODAudioEngine::sharedEngine();
    if (!engine || engine->m_musicVolume <= 0.0f) {
        log::info("[DynSong] resumeSuspendedPlayback: volume 0 or no engine, idle");
        goIdle();
        return;
    }

    if (m_activeSongPath.empty() || !isInValidLayer()) {
        log::info("[DynSong] resumeSuspendedPlayback: path empty={} validLayer={}, fallback to menu",
                  m_activeSongPath.empty(), isInValidLayer());
        goIdle();
        loadMenuTrack(engine->m_musicVolume);
        return;
    }

    log::info("[DynSong] resumeSuspendedPlayback: restaurando '{}'", m_activeSongPath);
    playOnMainChannel(m_activeSongPath, 0.0f);

    auto* bgCh = getMainBgChannel(engine);
    if (bgCh) {
        bgCh->setPaused(true);
    }

    paimon::setDynamicSongInteropActive(true);
    AudioContextCoordinator::get().claimDynamicAudio();
    m_lastFadeCompleteTime = std::chrono::steady_clock::now();

    if (bgCh) {
        FMOD::Sound* currentSound = nullptr;
        bgCh->getCurrentSound(&currentSound);
        unsigned int lengthMs = 0;
        if (currentSound) currentSound->getLength(&lengthMs, FMOD_TIMEUNIT_MS);

        if (m_savedDynamicPosMs > 0 && (lengthMs == 0 || m_savedDynamicPosMs < lengthMs)) {
            bgCh->setPosition(m_savedDynamicPosMs, FMOD_TIMEUNIT_MS);
        } else {
            applyStartPosition(m_currentPlayingLevelID, bgCh);
        }

        bgCh->setPaused(false);
    }
    m_savedDynamicPosMs = 0;

    m_state = DynState::FadingIn;
    fadeVolume(0.0f, dynamicTargetVolume(), getFadeDurationSec(), PostFadeAction::None);
}

float DynamicSongManager::getDynamicVolume() const {
    if (m_streamingPreview && m_previewChannel) {
        float vol = 0.0f;
        m_previewChannel->getVolume(&vol);
        return vol;
    }
    auto engine = FMODAudioEngine::sharedEngine();
    if (!engine || !engine->m_backgroundMusicChannel) return 0.0f;
    float vol = 0.0f;
    engine->m_backgroundMusicChannel->getVolume(&vol);
    return vol;
}

void DynamicSongManager::setDynamicVolume(float vol) {
    if (m_streamingPreview && m_previewChannel) {
        m_previewChannel->setVolume(std::clamp(vol, 0.0f, 1.0f));
        return;
    }
    auto engine = FMODAudioEngine::sharedEngine();
    if (engine && engine->m_backgroundMusicChannel) {
        engine->m_backgroundMusicChannel->setVolume(std::clamp(vol, 0.0f, 1.0f));
    }
}

bool DynamicSongManager::verifyPlayback() {
    if (!isInValidLayer()) return false;
    if (m_awaitingDownloadOnly || isStreamingPreviewPending() || m_streamingPreview) return true;
    if (!isActive() || m_activeSongPath.empty()) return false;

    // suspension is intentional external audio, not a hijack.
    if (hasSuspendedPlayback()) {
        return true;
    }

    // gameplay handoff temporarily gives ownership up while audio remains audible.
    if (isHandingOff()) {
        return true;
    }

    // fmod metadata is transient during crossfades.
    if (m_state == DynState::FadingIn || m_state == DynState::FadingOut) {
        return true;
    }

    // allow fmod time to propagate metadata after a fade.
    auto elapsed = std::chrono::steady_clock::now() - m_lastFadeCompleteTime;
    if (elapsed < std::chrono::milliseconds(500)) {
        return true;
    }

    auto engine = FMODAudioEngine::sharedEngine();
    if (!engine || !engine->m_backgroundMusicChannel) return false;

    bool isPlaying = false;
    engine->m_backgroundMusicChannel->isPlaying(&isPlaying);
    if (!isPlaying) return false;

    return isOurSoundPlaying();
}

// poll for the local download and swap to it when ready.
class DynStreamPollNode : public CCNode {
public:
    static DynStreamPollNode* create() {
        auto* node = new DynStreamPollNode();
        if (node && node->init()) {
            node->autorelease();
            return node;
        }
        CC_SAFE_DELETE(node);
        return nullptr;
    }

    void startPolling() {
        // the detached node would be paused by ccnode::schedule(); register it
        // directly with paused=false.
        auto* scheduler = safeScheduler();
        if (!scheduler) return;
        scheduler->unscheduleSelector(schedule_selector(DynStreamPollNode::pollTick), this);
        scheduler->scheduleSelector(
            schedule_selector(DynStreamPollNode::pollTick),
            this, 0.1f, kCCRepeatForever, 0.0f, false
        );
    }

    void stopPolling() {
        if (auto* scheduler = safeScheduler()) {
            scheduler->unscheduleSelector(schedule_selector(DynStreamPollNode::pollTick), this);
        }
    }

private:
    void pollTick(float /*dt*/) {
        if (paimon::isRuntimeShuttingDown()) {
            stopPolling();
            return;
        }
        DynamicSongManager::get()->checkPreviewSwap();
    }
};

// Reclaims FMOD non-blocking stream sounds only after FMOD finishes opening/errored,
// so releasing a mid-handshake HTTP stream never freezes the main thread for 4-6s.
class DynStreamRetireNode : public CCNode {
public:
    static DynStreamRetireNode* create() {
        auto* node = new DynStreamRetireNode();
        if (node && node->init()) {
            node->autorelease();
            return node;
        }
        CC_SAFE_DELETE(node);
        return nullptr;
    }

    void startReclaiming() {
        auto* scheduler = safeScheduler();
        if (!scheduler) return;
        scheduler->unscheduleSelector(schedule_selector(DynStreamRetireNode::retireTick), this);
        scheduler->scheduleSelector(
            schedule_selector(DynStreamRetireNode::retireTick),
            this, 0.25f, kCCRepeatForever, 0.0f, false
        );
    }

    void stopReclaiming() {
        if (auto* scheduler = safeScheduler()) {
            scheduler->unscheduleSelector(schedule_selector(DynStreamRetireNode::retireTick), this);
        }
    }

private:
    void retireTick(float dt) {
        if (paimon::isRuntimeShuttingDown()) {
            stopReclaiming();
            return;
        }
        DynamicSongManager::get()->pumpRetiringStreamSounds(dt);
    }
};

void DynamicSongManager::retirePreviewSound(FMOD::Sound* sound) {
    if (!sound) return;

    FMOD_OPENSTATE openState = FMOD_OPENSTATE_READY;
    bool diskBusy = false;
    FMOD_RESULT res = sound->getOpenState(&openState, nullptr, nullptr, &diskBusy);
    bool const safeNow = (res != FMOD_OK) ||
        (!diskBusy && (openState == FMOD_OPENSTATE_READY || openState == FMOD_OPENSTATE_ERROR));
    if (safeNow) {
        sound->release();
        return;
    }

    m_retiringStreamSounds.push_back(sound);
    if (!m_streamRetireNode) {
        m_streamRetireNode = DynStreamRetireNode::create();
        if (m_streamRetireNode) m_streamRetireNode->retain();
    }
    if (m_streamRetireNode) {
        static_cast<DynStreamRetireNode*>(m_streamRetireNode)->startReclaiming();
    }
}

void DynamicSongManager::pumpRetiringStreamSounds(float /*dt*/) {
    if (m_retiringStreamSounds.empty()) {
        if (m_streamRetireNode) {
            static_cast<DynStreamRetireNode*>(m_streamRetireNode)->stopReclaiming();
        }
        return;
    }

    auto it = m_retiringStreamSounds.begin();
    while (it != m_retiringStreamSounds.end()) {
        FMOD::Sound* sound = *it;
        if (!sound) {
            it = m_retiringStreamSounds.erase(it);
            continue;
        }
        FMOD_OPENSTATE openState = FMOD_OPENSTATE_READY;
        bool diskBusy = false;
        FMOD_RESULT res = sound->getOpenState(&openState, nullptr, nullptr, &diskBusy);
        bool const readyToRelease = (res != FMOD_OK) ||
            (!diskBusy && (openState == FMOD_OPENSTATE_READY || openState == FMOD_OPENSTATE_ERROR));
        if (readyToRelease) {
            sound->release();
            it = m_retiringStreamSounds.erase(it);
        } else {
            ++it;
        }
    }

    if (m_retiringStreamSounds.empty() && m_streamRetireNode) {
        static_cast<DynStreamRetireNode*>(m_streamRetireNode)->stopReclaiming();
    }
}

void DynamicSongManager::startStreamingPreview(GJGameLevel* level) {
    if (!level) return;
    if (m_streamingPreview || isStreamingPreviewPending() || m_awaitingDownloadOnly) return;

    int songID = level->m_songID;
    if (songID <= 0) return;

    auto* mdm = MusicDownloadManager::sharedState();
    auto* engine = FMODAudioEngine::sharedEngine();
    if (!mdm || !engine || !engine->m_system) return;
    if (engine->m_musicVolume <= 0.0f) return;

    int const levelKey = resolveLevelKey(level);
    std::string const levelName = level->m_levelName;

    auto ensurePollNode = [this]() -> bool {
        if (!m_streamPollNode) {
            m_streamPollNode = DynStreamPollNode::create();
            if (!m_streamPollNode) return false;
            m_streamPollNode->retain();
        }
        static_cast<DynStreamPollNode*>(m_streamPollNode)->startPolling();
        return true;
    };

    // watch for the local download even when streaming is disabled.
    if (!dynsong::config().streamPreview) {
        m_previewSongID = songID;
        m_currentPlayingLevelID = levelKey;
        m_currentLevelName = levelName;
        m_currentSongDisplayName.clear();
        m_awaitingDownloadOnly = true;

        if (!ensurePollNode()) {
            m_awaitingDownloadOnly = false;
            m_previewSongID = 0;
            m_currentPlayingLevelID = 0;
            m_currentLevelName.clear();
            return;
        }

        log::info("[DynSong] startStreamingPreview: preview disabled, awaiting download for songID={}", songID);
        return;
    }

    m_previewSongID = songID;
    m_currentPlayingLevelID = levelKey;
    m_currentLevelName = levelName;
    m_activeSongPath = "[stream:" + std::to_string(songID) + "]";
    m_currentSongDisplayName = resolveSongDisplayName(level, m_activeSongPath);

    auto* songInfo = mdm->getSongInfoObject(songID);
    if (!songInfo || songInfo->m_songUrl.empty()) {
        mdm->getSongInfo(songID, true);
        m_previewAwaitingSongInfo = true;
        m_previewRequestStartTime = std::chrono::steady_clock::now();

        if (!ensurePollNode()) {
            goIdle();
            return;
        }

        log::info("[DynSong] startStreamingPreview: waiting for song info for songID={}", songID);
        return;
    }

    std::string url = songInfo->m_songUrl;
    if (!(url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0)) {
        log::warn("[DynSong] startStreamingPreview: invalid url for songID={}", songID);
        goIdle();
        return;
    }

    log::info("[DynSong] startStreamingPreview: songID={} url='{}'", songID, url);

    FMOD::Sound* sound = nullptr;
    FMOD_RESULT result = engine->m_system->createSound(
        url.c_str(),
        FMOD_CREATESTREAM | FMOD_NONBLOCKING | FMOD_LOOP_NORMAL | FMOD_2D,
        nullptr,
        &sound
    );
    if (result != FMOD_OK || !sound) {
        log::warn("[DynSong] startStreamingPreview: createSound failed ({})", static_cast<int>(result));
        goIdle();
        return;
    }

    m_previewStreamSound = sound;
    m_previewAwaitingSongInfo = false;
    m_streamingPreviewPending = true;
    m_previewRequestStartTime = std::chrono::steady_clock::now();

    if (!ensurePollNode()) {
        goIdle();
        return;
    }

    log::info("[DynSong] startStreamingPreview: non-blocking open started for songID={}", songID);
}

void DynamicSongManager::stopStreamingPreview() {
    if (!m_streamingPreview && !isStreamingPreviewPending() && !m_awaitingDownloadOnly) return;

    log::info("[DynSong] stopStreamingPreview: cleaning up songID={}", m_previewSongID);

    if (m_streamPollNode) {
        static_cast<DynStreamPollNode*>(m_streamPollNode)->stopPolling();
    }

    if (m_previewChannel) {
        if (SubmergeEffect::get().isEngaged()) SubmergeEffect::get().release();
        SubmergeEffect::get().bindTarget(nullptr);
        m_previewChannel->stop();
        m_previewChannel = nullptr;
    }
    if (m_previewStreamSound) {
        FMOD::Sound* retiring = m_previewStreamSound;
        m_previewStreamSound = nullptr;
        retirePreviewSound(retiring);
    }
    pumpRetiringStreamSounds(0.f);

    m_previewAwaitingSongInfo = false;
    m_streamingPreviewPending = false;
    m_streamingPreview = false;
    m_awaitingDownloadOnly = false;
    m_previewSongID = 0;
    m_previewRequestStartTime = {};
    m_previewPlayAttemptSince = {};
}

// the stream owns a channel outside m_backgroundmusicchannel, so slider moves
// never reach it; re-apply the target whenever the fade isn't driving it.
void DynamicSongManager::syncPreviewVolume() {
    if (!m_streamingPreview || !m_previewChannel) return;

    auto* engine = FMODAudioEngine::sharedEngine();
    auto* gm = GameManager::get();
    bool isPlaying = false;
    if (m_previewChannel->isPlaying(&isPlaying) != FMOD_OK || !isPlaying) {
        FMOD_OPENSTATE openState = FMOD_OPENSTATE_READY;
        bool starving = false;
        if (!m_previewStreamSound ||
            m_previewStreamSound->getOpenState(&openState, nullptr, &starving, nullptr) != FMOD_OK ||
            openState == FMOD_OPENSTATE_ERROR || !starving) {
            log::warn("[DynSong] syncPreviewVolume: stream ended or errored for songID={}", m_previewSongID);
            DynSongLayer const layer = m_currentLayer;
            cancelFade();
            goIdle();
            m_currentLayer = layer;
            if (isInValidLayer()) {
                loadMenuTrack(engine ? engine->m_musicVolume : 1.0f);
            }
            return;
        }
    }

    bool const muted = !engine || engine->m_musicVolume <= 0.0f || (gm && gm->getGameVariable("0122"));
    if (muted) {
        m_previewChannel->setPaused(true);
        return;
    }

    bool paused = false;
    if (m_previewChannel->getPaused(&paused) == FMOD_OK && paused) {
        m_previewChannel->setPaused(false);
    }

    if (m_fadeNode && m_fadeNode->isActive()) return;
    m_previewChannel->setVolume(dynamicTargetVolume());
}

void DynamicSongManager::checkSongInfoSwap(MusicDownloadManager* mdm, FMODAudioEngine* engine) {
    auto* songInfo = mdm->getSongInfoObject(m_previewSongID);
    if (!songInfo || songInfo->m_songUrl.empty()) {
        auto elapsed = std::chrono::steady_clock::now() - m_previewRequestStartTime;
        if (elapsed > std::chrono::seconds(10)) {
            log::warn("[DynSong] checkPreviewSwap: timeout waiting for song info for songID={}", m_previewSongID);
            goIdle();
        }
        return;
    }

    if (!songInfo->m_songName.empty()) {
        m_currentSongDisplayName = songInfo->m_songName;
    }

    std::string const& url = songInfo->m_songUrl;
    if (!(url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0)) {
        log::warn("[DynSong] checkPreviewSwap: invalid stream url for songID={}", m_previewSongID);
        goIdle();
        return;
    }

    FMOD::Sound* sound = nullptr;
    FMOD_RESULT result = engine->m_system->createSound(
        url.c_str(),
        FMOD_CREATESTREAM | FMOD_NONBLOCKING | FMOD_LOOP_NORMAL | FMOD_2D,
        nullptr,
        &sound
    );
    if (result != FMOD_OK || !sound) {
        log::warn("[DynSong] checkPreviewSwap: createSound failed after song info ({})", static_cast<int>(result));
        goIdle();
        return;
    }

    m_previewStreamSound = sound;
    m_previewAwaitingSongInfo = false;
    m_streamingPreviewPending = true;
    m_previewRequestStartTime = std::chrono::steady_clock::now();
    log::info("[DynSong] checkPreviewSwap: song info resolved, non-blocking open started for songID={}", m_previewSongID);
}

void DynamicSongManager::checkPendingStream(FMODAudioEngine* engine) {
    if (!m_previewStreamSound) {
        goIdle();
        return;
    }

    FMOD_OPENSTATE openState = FMOD_OPENSTATE_READY;
    unsigned int percentBuffered = 0;
    bool starving = false;
    bool diskBusy = false;
    auto openResult = m_previewStreamSound->getOpenState(&openState, &percentBuffered, &starving, &diskBusy);
    if (openResult != FMOD_OK) {
        log::warn("[DynSong] checkPreviewSwap: getOpenState failed ({})", static_cast<int>(openResult));
        goIdle();
        return;
    }

    if (openState == FMOD_OPENSTATE_ERROR) {
        log::warn("[DynSong] checkPreviewSwap: stream open state error for songID={}", m_previewSongID);
        goIdle();
        return;
    }

    if (openState != FMOD_OPENSTATE_READY) {
        m_previewPlayAttemptSince = {};
        auto elapsed = std::chrono::steady_clock::now() - m_previewRequestStartTime;
        if (elapsed > std::chrono::seconds(15)) {
            log::warn("[DynSong] checkPreviewSwap: timeout opening stream for songID={}", m_previewSongID);
            goIdle();
        }
        return;
    }

    if (m_previewPlayAttemptSince.time_since_epoch().count() == 0) {
        m_previewPlayAttemptSince = std::chrono::steady_clock::now();
    }

    // Acquire the paused stream channel BEFORE stopping menu music so a transient
    // FMOD_ERR_NOTREADY never leaves silence.
    FMOD::Channel* ch = nullptr;
    auto playResult = engine->m_system->playSound(m_previewStreamSound, nullptr, true, &ch);
    if (playResult == FMOD_ERR_NOTREADY) {
        auto elapsed = std::chrono::steady_clock::now() - m_previewPlayAttemptSince;
        if (elapsed > std::chrono::seconds(10)) {
            log::warn("[DynSong] checkPreviewSwap: timeout FMOD_ERR_NOTREADY for songID={}", m_previewSongID);
            goIdle();
        }
        return;
    }
    m_previewPlayAttemptSince = {};
    if (playResult != FMOD_OK || !ch) {
        log::warn("[DynSong] checkPreviewSwap: playSound failed ({})", static_cast<int>(playResult));
        goIdle();
        return;
    }

    captureMenuPositionIfNeeded(engine);
    if (auto* currentCh = getMainBgChannel(engine)) {
        currentCh->stop();
    }

    ch->setVolume(0.0f);
    ch->setPriority(0);
    ch->setPaused(false);

    m_previewChannel = ch;
    m_streamingPreviewPending = false;
    m_streamingPreview = true;

    paimon::setDynamicSongInteropActive(true);
    AudioContextCoordinator::get().claimDynamicAudio();

    m_state = DynState::FadingIn;
    fadeVolume(0.0f, dynamicTargetVolume(), getFadeDurationSec(), PostFadeAction::None);

    log::info("[DynSong] checkPreviewSwap: streaming started for songID={} buffered={} starving={} diskBusy={}",
              m_previewSongID, percentBuffered, starving, diskBusy);
}

void DynamicSongManager::checkDownloadSwap(MusicDownloadManager* mdm, FMODAudioEngine* engine) {
    if (!isInValidLayer()) {
        goIdle();
        return;
    }
    if (!mdm->isSongDownloaded(m_previewSongID)) return;

    std::string localPath = mdm->pathForSong(m_previewSongID);
    if (localPath.empty()) return;

    log::info("[DynSong] checkPreviewSwap: songID={} downloaded, starting playback", m_previewSongID);

    int const levelID = m_currentPlayingLevelID;
    std::string const levelName = m_currentLevelName;
    int const songID = m_previewSongID;
    std::string songDisplay = fileName(localPath);
    if (auto* info = mdm->getSongInfoObject(songID); info && !info->m_songName.empty()) {
        songDisplay = info->m_songName;
    }

    stopStreamingPreview();

    m_activeSongPath = localPath;
    m_currentPlayingLevelID = levelID;
    m_currentLevelName = levelName;
    m_currentSongDisplayName = songDisplay;

    captureMenuPositionIfNeeded(engine);

    playOnMainChannel(localPath, 0.0f);
    applyStartPosition(levelID);

    paimon::setDynamicSongInteropActive(true);

    m_state = DynState::FadingIn;
    fadeVolume(0.0f, dynamicTargetVolume(), getFadeDurationSec(), PostFadeAction::None);
}

void DynamicSongManager::checkPreviewSwap() {
    if (paimon::isRuntimeShuttingDown()) {
        stopStreamingPreview();
        return;
    }
    if (!m_streamingPreview && !isStreamingPreviewPending() && !m_awaitingDownloadOnly) return;
    if (m_previewSongID <= 0) return;

    if (m_state == DynState::Handoff || m_state == DynState::Suspended || m_state == DynState::FadingOut) {
        if (m_state == DynState::Handoff && m_streamingPreview) {
            syncPreviewVolume();
        }
        return;
    }

    auto* gm = GameManager::get();
    if (!Mod::get()->getSettingValue<bool>("dynamic-song")
        || !isInValidLayer()
        || (m_currentLayer == DynSongLayer::LevelSelect && !dynsong::config().inLevelSelect)
        || (gm && gm->getGameVariable("0122"))
        || paimon::isVideoAudioInteropActive()
        || paimon::isProfileMusicInteropActive()
        || AudioContextCoordinator::get().isGameplayActive()
        || AudioContextCoordinator::get().isEditorActive()
        || LevelEditorLayer::get() != nullptr
        || paimon::isEditorScene()) {
        cancelFade();
        goIdle();
        return;
    }

    auto* mdm = MusicDownloadManager::sharedState();
    auto* engine = FMODAudioEngine::sharedEngine();
    if (!mdm || !engine || !engine->m_system) {
        goIdle();
        return;
    }

    // If the song finished downloading while we were still fetching info or
    // opening the HTTP stream, switch straight to the local file.
    if ((m_awaitingDownloadOnly || isStreamingPreviewPending()) && mdm->isSongDownloaded(m_previewSongID)) {
        checkDownloadSwap(mdm, engine);
        return;
    }

    if (m_awaitingDownloadOnly) {
        return;
    }

    if (m_previewAwaitingSongInfo) {
        checkSongInfoSwap(mdm, engine);
        return;
    }

    if (m_streamingPreviewPending) {
        checkPendingStream(engine);
        return;
    }

    syncPreviewVolume();
    if (!m_streamingPreview) return;

    if (!mdm->isSongDownloaded(m_previewSongID)) return;

    log::info("[DynSong] checkPreviewSwap: songID={} now downloaded, swapping to local", m_previewSongID);

    std::string localPath = mdm->pathForSong(m_previewSongID);
    if (localPath.empty()) return;

    unsigned int streamPosMs = 0;
    if (m_previewChannel) {
        m_previewChannel->getPosition(&streamPosMs, FMOD_TIMEUNIT_MS);
    }

    int const songID = m_previewSongID;
    std::string songDisplay = fileName(localPath);
    if (auto* info = mdm->getSongInfoObject(songID); info && !info->m_songName.empty()) {
        songDisplay = info->m_songName;
    }

    stopStreamingPreview();

    m_activeSongPath = localPath;
    m_currentSongDisplayName = songDisplay;
    playOnMainChannel(localPath, 0.0f);

    bool soughtStreamPos = false;
    if (streamPosMs > 0) {
        if (auto* bgCh = getMainBgChannel(engine)) {
            FMOD::Sound* sound = nullptr;
            unsigned int lengthMs = 0;
            if (bgCh->getCurrentSound(&sound) == FMOD_OK && sound) {
                sound->getLength(&lengthMs, FMOD_TIMEUNIT_MS);
            }
            if (lengthMs == 0 || streamPosMs < lengthMs) {
                bgCh->setPosition(streamPosMs, FMOD_TIMEUNIT_MS);
                soughtStreamPos = true;
            }
        }
    }
    if (!soughtStreamPos) {
        applyStartPosition(m_currentPlayingLevelID);
    }

    m_state = DynState::FadingIn;
    fadeVolume(0.0f, dynamicTargetVolume(), getFadeDurationSec(), PostFadeAction::None);
}

void DynamicSongManager::refreshLiveVolume() {
    if (m_state != DynState::Playing) return;
    if (m_fadeNode && m_fadeNode->isActive()) return;
    setDynamicVolume(dynamicTargetVolume());
}

void DynamicSongManager::onSettingChanged(bool enabled) {
    if (paimon::isRuntimeShuttingDown()) return;
    if (!enabled) {
        if (isActive()) {
            stopSong();
        }
        return;
    }
    AudioContextCoordinator::get().retryPlayDynamicForCurrentContext();
}

void DynamicSongManager::onConfigChanged() {
    if (paimon::isRuntimeShuttingDown()) return;
    auto const& cfg = dynsong::config();

    if (m_currentLayer == DynSongLayer::LevelSelect) {
        if (!cfg.inLevelSelect && isActive()) {
            stopSong();
            return;
        }
        if (cfg.inLevelSelect && !isActive()) {
            AudioContextCoordinator::get().retryPlayDynamicForCurrentContext();
        }
    }

    if (!cfg.streamPreview && (m_streamingPreview || isStreamingPreviewPending())) {
        int const songID = m_previewSongID;
        int const levelKey = m_currentPlayingLevelID;
        std::string const levelName = m_currentLevelName;
        DynSongLayer const layer = m_currentLayer;
        cancelFade();
        goIdle();
        m_currentLayer = layer;
        if (layer != DynSongLayer::None) {
            auto* engine = FMODAudioEngine::sharedEngine();
            loadMenuTrack(engine ? engine->m_musicVolume : 1.0f);
            if (songID > 0) {
                m_previewSongID = songID;
                m_currentPlayingLevelID = levelKey;
                m_currentLevelName = levelName;
                m_awaitingDownloadOnly = true;
                if (!m_streamPollNode) {
                    m_streamPollNode = DynStreamPollNode::create();
                    if (m_streamPollNode) m_streamPollNode->retain();
                }
                if (m_streamPollNode) {
                    static_cast<DynStreamPollNode*>(m_streamPollNode)->startPolling();
                }
            }
        }
        return;
    }

    refreshLiveVolume();
}

void DynamicSongManager::onSongDeleted(int songID) {
    if (paimon::isRuntimeShuttingDown() || songID <= 0) return;

    std::string deletedPath;
    if (auto* mdm = MusicDownloadManager::sharedState()) {
        deletedPath = mdm->pathForSong(songID);
    }

    std::string const idStr = std::to_string(songID);
    auto matchesSong = [&](std::string const& path) {
        if (path.empty()) return false;
        if (!deletedPath.empty() && sameAudioFile(path, deletedPath)) return true;
        std::string base = fileName(path);
        auto dot = base.find_last_of('.');
        if (dot != std::string::npos) base = base.substr(0, dot);
        return base == idStr;
    };

    for (auto it = m_songRotationCache.begin(); it != m_songRotationCache.end(); ) {
        std::erase_if(it->second, matchesSong);
        if (it->second.empty()) it = m_songRotationCache.erase(it);
        else ++it;
    }

    if (matchesSong(m_pendingSongPath)) {
        m_pendingSongPath.clear();
        m_pendingLevelID = 0;
        m_pendingLevelName.clear();
        m_pendingSongDisplay.clear();
        if (m_postFadeAction == PostFadeAction::PlayPending) {
            m_postFadeAction = PostFadeAction::RestoreMenu;
        }
    }

    if (!isActive() || m_streamingPreview || !matchesSong(m_activeSongPath)) return;

    cancelFade();
    stopHandoffWatch();
    SubmergeEffect::get().release();

    auto* engine = FMODAudioEngine::sharedEngine();
    if (engine && engine->m_backgroundMusicChannel && isOurSoundPlaying()) {
        engine->m_backgroundMusicChannel->stop();
    }

    DynSongLayer const layer = m_currentLayer;
    int const levelKey = m_currentPlayingLevelID;
    std::string const levelName = m_currentLevelName;
    goIdle();
    m_currentLayer = layer;

    if (layer != DynSongLayer::None) {
        loadMenuTrack(engine ? engine->m_musicVolume : 1.0f);
        m_previewSongID = songID;
        m_currentPlayingLevelID = levelKey;
        m_currentLevelName = levelName;
        m_awaitingDownloadOnly = true;
        if (!m_streamPollNode) {
            m_streamPollNode = DynStreamPollNode::create();
            if (m_streamPollNode) m_streamPollNode->retain();
        }
        if (m_streamPollNode) {
            static_cast<DynStreamPollNode*>(m_streamPollNode)->startPolling();
        }
    }
}

$on_mod(Loaded) {
    listenForSettingChanges<bool>("dynamic-song", [](bool enabled) {
        if (paimon::isRuntimeShuttingDown()) return;
        DynamicSongManager::get()->onSettingChanged(enabled);
    });
}
