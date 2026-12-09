#include <Geode/Geode.hpp>
#if !defined(GEODE_IS_IOS)
#include <Geode/modify/CustomSongWidget.hpp>
#include <Geode/binding/FMODAudioEngine.hpp>
#include <Geode/binding/SongInfoObject.hpp>
#include <Geode/ui/NodeEvent.hpp>

#include "../services/DynamicSongManager.hpp"
#include "../../../utils/EditorContext.hpp"

using namespace geode::prelude;

class $modify(PaimonDynamicSongCustomSongWidget, CustomSongWidget) {
    struct Fields {
        bool m_suspendedByUs = false;
        bool m_exitHooked = false;
    };

    void ensureExitHook() {
        if (m_fields->m_exitHooked) return;
        m_fields->m_exitHooked = true;
        this->addOnExitCallback([this] {
            if (!m_fields->m_suspendedByUs) return;
            m_fields->m_suspendedByUs = false;
            auto* dsm = DynamicSongManager::get();
            if (dsm->hasSuspendedPlayback() && dsm->isInValidLayer()) {
                dsm->resumeSuspendedPlayback();
            }
        });
    }

    int resolveWidgetSongID() const {
        if (m_customSongID > 0) return m_customSongID;
        if (m_songInfoObject) return m_songInfoObject->m_songID;
        return 0;
    }

    $override
    void onPlayback(CCObject* sender) {
        if (paimon::isEditorScene() || m_isMusicLibrary) {
            CustomSongWidget::onPlayback(sender);
            return;
        }

        ensureExitHook();

        auto* dsm = DynamicSongManager::get();
        if (dsm->isActive() && !dsm->hasSuspendedPlayback() && dsm->isInValidLayer()) {
            dsm->suspendPlaybackForExternalAudio();
            if (dsm->hasSuspendedPlayback()) {
                m_fields->m_suspendedByUs = true;
            }
        }

        CustomSongWidget::onPlayback(sender);

        if (dsm->hasSuspendedPlayback()) {
            auto* engine = FMODAudioEngine::sharedEngine();
            bool const playing = engine && engine->isMusicPlaying(0);
            if (!playing) {
                m_fields->m_suspendedByUs = false;
                dsm->resumeSuspendedPlayback();
            }
        }
    }

    $override
    void deleteSong() {
        int const songID = resolveWidgetSongID();
        if (songID > 0) {
            DynamicSongManager::get()->onSongDeleted(songID);
        }
        CustomSongWidget::deleteSong();
    }
};
#endif
