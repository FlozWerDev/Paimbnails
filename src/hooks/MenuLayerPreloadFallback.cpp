// claim the deferred preload on first menu entry and show its progress;
// bootstrap shares the claim, so re-entry never duplicates the work

#include <Geode/modify/MenuLayer.hpp>
#include <Geode/ui/NodeEvent.hpp>

#include <fmt/format.h>

#include "../core/PreloadProgress.hpp"
#include "../core/PreloadActions.hpp"
#include "../core/MainLevels.hpp"
#include "../core/MainLevelPrefetch.hpp"
#include "../utils/MainThreadDelay.hpp"
#include "../core/RuntimeLifecycle.hpp"
#include "../features/thumbnails/services/ThumbnailLoader.hpp"
#include "../features/emotes/services/EmoteService.hpp"
#include "../features/emotes/services/EmoteCache.hpp"
#include "../utils/HttpClient.hpp"
#include "../utils/Localization.hpp"
#include "../framework/HookConventions.hpp"

using namespace geode::prelude;

namespace {

constexpr float kProgressUpdateInterval = 0.1f;

} // namespace

class $modify(PaimonMenuLayerPreload, MenuLayer) {
    static void onModify(auto& self) {
        paimon::hooks::afterNodeIdsOrLate(self, "MenuLayer::init");
    }

    struct Fields {
        cocos2d::CCLabelBMFont* progressLabel = nullptr;
        bool updateScheduled = false;
    };

    bool init() {
        if (!MenuLayer::init()) return false;

        if (paimon::preload::tryClaimPreload()) {
            paimon::preload::startFullPreload();
        }

        // only when the preload started and hasn't finished
        if (paimon::preload::getTotalCount() > 0 && !paimon::preload::isFinished()) {
            this->createPreloadLabel();
            this->updatePreloadLabel(0.f);
            this->schedulePreloadLabelUpdates();
        }

        this->addOnExitCallback([this] {
            this->handleExit();
            return true;
        });

        return true;
    }

    void handleExit() {
        this->unschedule(schedule_selector(PaimonMenuLayerPreload::updatePreloadLabel));
        this->unschedule(schedule_selector(PaimonMenuLayerPreload::removePreloadLabel));
        m_fields->progressLabel = nullptr;
        m_fields->updateScheduled = false;
    }

    void createPreloadLabel() {
        if (m_fields->progressLabel) return;
        // another instance may have added it already
        if (this->getChildByID("paimbnails-menu-preload-progress"_spr)) return;

        auto label = cocos2d::CCLabelBMFont::create("Paimbnails: 0/0", "chatFont.fnt");
        label->setScale(0.45f);
        label->setOpacity(180);
        label->setID("paimbnails-menu-preload-progress"_spr);
        label->setAnchorPoint({0.f, 1.f});

        auto winSize = cocos2d::CCDirector::get()->getWinSize();
        // top-left, clear of the username/control buttons
        label->setPosition({6.f, winSize.height - 6.f});
        this->addChild(label, 1000);
        m_fields->progressLabel = label;
    }

    void schedulePreloadLabelUpdates() {
        if (m_fields->updateScheduled) return;
        m_fields->updateScheduled = true;
        this->schedule(
            schedule_selector(PaimonMenuLayerPreload::updatePreloadLabel),
            kProgressUpdateInterval
        );
    }

    void updatePreloadLabel(float /*dt*/) {
        if (!m_fields->progressLabel) return;
        using namespace paimon::preload;

        int loaded = getTotalLoaded();
        int total = getTotalCount();

        std::string text;
        if (total == 0) {
            text = paimon::loc::tx("Paimbnails: cargando...", "Paimbnails: loading...");
        } else if (loaded < total) {
            text = fmt::format("Paimbnails: {}/{}", loaded, total);
        } else {
            text = fmt::format(
                fmt::runtime(paimon::loc::tx("Paimbnails: {}/{} listo!", "Paimbnails: {}/{} ready!")),
                loaded, total
            );
            this->unschedule(schedule_selector(PaimonMenuLayerPreload::updatePreloadLabel));
            m_fields->updateScheduled = false;
            // remove 2s after done so it doesn't linger
            this->scheduleOnce(
                schedule_selector(PaimonMenuLayerPreload::removePreloadLabel),
                2.0f
            );
        }
        m_fields->progressLabel->setString(text.c_str());
    }

    void removePreloadLabel(float /*dt*/) {
        if (m_fields->progressLabel) {
            m_fields->progressLabel->removeFromParent();
            m_fields->progressLabel = nullptr;
        }
    }
};
