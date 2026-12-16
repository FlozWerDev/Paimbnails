#include <Geode/modify/EditLevelLayer.hpp>
#include <Geode/ui/NodeEvent.hpp>
#include <Geode/loader/Mod.hpp>

#include "../../audio/services/AudioContextCoordinator.hpp"

using namespace geode::prelude;

// reuse levelinfo audio context for dynamic song.
class $modify(PaimonDynamicSongEditLevelLayer, EditLevelLayer) {
    struct Fields {
        bool m_audioActivated = false;
    };

    $override
    bool init(GJGameLevel* level) {
        if (!EditLevelLayer::init(level)) return false;
        this->scheduleOnce(schedule_selector(PaimonDynamicSongEditLevelLayer::forcePlayDynamic), 0.f);
        this->addOnExitCallback([this] {
            auto& audio = AudioContextCoordinator::get();
            if (!audio.isGameplayActive() && !audio.isEditorActive()) {
                deactivateDynamic();
            }
        });
        return true;
    }

    void forcePlayDynamic(float) {
        if (m_fields->m_audioActivated || !this->getParent() || !m_level) return;
        if (!Mod::get()->getSettingValue<bool>("dynamic-song")) return;

        m_fields->m_audioActivated = true;
        AudioContextCoordinator::get().activateLevelInfo(m_level, true);
    }

    void deactivateDynamic() {
        this->unschedule(schedule_selector(PaimonDynamicSongEditLevelLayer::forcePlayDynamic));
        if (m_fields->m_audioActivated) {
            m_fields->m_audioActivated = false;
            AudioContextCoordinator::get().deactivateLevelInfo(false);
        }
    }

#if !defined(GEODE_IS_IOS)
    $override
    void onBack(CCObject* sender) {
        deactivateDynamic();
        EditLevelLayer::onBack(sender);
    }
#endif

#if !defined(GEODE_IS_ARM_MAC) && !defined(GEODE_IS_IOS) && !defined(GEODE_IS_ANDROID64)
    $override
    void keyBackClicked() {
        deactivateDynamic();
        EditLevelLayer::keyBackClicked();
    }
#endif

    $override
    void onEdit(CCObject* sender) {
        this->unschedule(schedule_selector(PaimonDynamicSongEditLevelLayer::forcePlayDynamic));
        m_fields->m_audioActivated = false;
        AudioContextCoordinator::get().beginEditorTransition();
        EditLevelLayer::onEdit(sender);
    }

    $override
    void onPlay(CCObject* sender) {
        this->unschedule(schedule_selector(PaimonDynamicSongEditLevelLayer::forcePlayDynamic));
        m_fields->m_audioActivated = false;
        AudioContextCoordinator::get().beginGameplayTransition();
        EditLevelLayer::onPlay(sender);
    }
};
