#include <Geode/modify/LevelPage.hpp>
#include <Geode/ui/NodeEvent.hpp>
#include <Geode/binding/GJGameLevel.hpp>
#include <Geode/utils/cocos.hpp>
#include "../features/thumbnails/services/ThumbnailLoader.hpp"
#include "../features/official-slots/services/SlotLevels.hpp"
#include "../features/audio/services/AudioContextCoordinator.hpp"
#include "../core/modules/ModuleRegistry.hpp"
#include "../managers/ThumbnailAPI.hpp"
#include "../utils/Assets.hpp"
#include "../utils/SpriteHelper.hpp"
#include <algorithm>
#include <vector>
#include <cmath>
#include "../framework/HookConventions.hpp"

using namespace geode::prelude;

class $modify(PaimonLevelPage, LevelPage) {
    static void onModify(auto& self) {
        paimon::hooks::afterNodeIdsOrLate(self, "LevelPage::updateDynamicPage");
    }

    struct Fields {
        Ref<CCNode> m_thumbClipper = nullptr;
        Ref<CCSprite> m_thumbSprite = nullptr;
        int m_levelID = 0;
        std::vector<ThumbnailAPI::ThumbnailInfo> m_thumbnails;
        int m_currentThumbnailIndex = 0;
        float m_cycleTimer = 0.f;
        int m_cycleToken = 0;
        int m_invalidationListenerId = 0;
        int m_galleryMisses = 0;
    };

    $override
    bool init(GJGameLevel* level) {
        if (!LevelPage::init(level)) return false;
        this->addOnExitCallback([this] {
            this->handleExit();
            return true;
        });
        return true;
    }

#if !defined(GEODE_IS_IOS)
    $override
    void playStep2() {
        // officials and custom pages release the preview before loadMusic;
        // doing this only in PlayLayer::init can stop an already preloaded song.
        AudioContextCoordinator::get().prepareGameplayAudio(m_level);
        LevelPage::playStep2();
    }
#endif

    $override
    void updateDynamicPage(GJGameLevel* level) {
        LevelPage::updateDynamicPage(level);
        
        if (!level) return;
        
        int const thumbnailId = paimon::officialslots::pageSourceLevelId(level);
        if (m_fields->m_levelID > 0 && m_fields->m_levelID != thumbnailId) {
            ThumbnailLoader::get().cancelLoad(m_fields->m_levelID);
        }
        
        m_fields->m_levelID = thumbnailId;
        ++m_fields->m_cycleToken;
        m_fields->m_cycleTimer = 0.f;
        m_fields->m_currentThumbnailIndex = 0;
        this->unschedule(schedule_selector(PaimonLevelPage::updateGalleryCycle));

        if (m_fields->m_invalidationListenerId == 0) {
            WeakRef<PaimonLevelPage> safeRef = this;
            m_fields->m_invalidationListenerId = ThumbnailLoader::get().addInvalidationListener([safeRef](int invalidLevelID) {
                auto ref = safeRef.lock();
                auto* self = static_cast<PaimonLevelPage*>(ref.data());
                if (!self || !self->getParent()) return;
                if (paimon::officialslots::pageSourceLevelId(self->m_level) != invalidLevelID) return;
                self->updateDynamicPage(self->m_level);
            });
        }
        
        if (this->m_levelDisplay) {
            // reset to vanilla preview first; replacement fades in when ready
            if (m_fields->m_thumbClipper) {
                m_fields->m_thumbClipper->removeFromParent();
                m_fields->m_thumbClipper = nullptr;
                m_fields->m_thumbSprite = nullptr;
            }
            if (auto* children = m_levelDisplay->getChildren()) {
                for (auto* child : CCArrayExt<CCNode*>(children)) {
                    if (child && child->getID() != "paimbnails-clipper"_spr) {
                        child->setVisible(true);
                    }
                }
            }

            if (thumbnailId <= 0 || !paimon::modules::isEnabled("paimbnails.thumbnails.browser")) return;

            int capturedLevelID = thumbnailId;
            int token = ++m_fields->m_cycleToken;
            WeakRef<PaimonLevelPage> safeRef = this;
            ThumbnailAPI::get().getThumbnails(capturedLevelID, [safeRef, capturedLevelID, token](bool success, std::vector<ThumbnailAPI::ThumbnailInfo> const& thumbs) {
                auto ref = safeRef.lock();
                auto* self = static_cast<PaimonLevelPage*>(ref.data());
                if (!self || !self->getParent() || self->m_fields->m_cycleToken != token || self->m_fields->m_levelID != capturedLevelID) return;

                if (success && !thumbs.empty()) {
                    self->m_fields->m_thumbnails = thumbs;
                    self->m_fields->m_galleryMisses = 0;
                    self->loadThumbnailAt(0);
                    if (thumbs.size() >= 2 && Mod::get()->getSavedValue<bool>("levelcell-gallery-autocycle", true)) {
                        self->schedule(schedule_selector(PaimonLevelPage::updateGalleryCycle), 0.f);
                    }
                    return;
                }

                std::string fileName = fmt::format("{}.png", capturedLevelID);
                ThumbnailLoader::get().requestLoad(capturedLevelID, fileName, [safeRef, capturedLevelID](CCTexture2D* tex, bool loadSuccess) {
                    auto ref = safeRef.lock();
                    auto* self = static_cast<PaimonLevelPage*>(ref.data());
                    if (!self || !self->getParent() || self->m_fields->m_levelID != capturedLevelID) return;
                    if (loadSuccess && tex) self->applyThumbnail(tex);
                }, ThumbnailLoader::PriorityHero, false, ThumbnailLoader::Quality::High);
            });
        }
    }

    void handleExit() {
        this->unschedule(schedule_selector(PaimonLevelPage::updateGalleryCycle));
        if (m_fields->m_invalidationListenerId != 0) {
            ThumbnailLoader::get().removeInvalidationListener(m_fields->m_invalidationListenerId);
            m_fields->m_invalidationListenerId = 0;
        }
        m_fields->m_cycleToken++;
    }

    void updateGalleryCycle(float dt) {
        if (m_fields->m_thumbnails.size() < 2) return;
        m_fields->m_cycleTimer += dt;
        if (m_fields->m_cycleTimer < 3.0f) return;
        m_fields->m_cycleTimer = 0.f;
        int next = (m_fields->m_currentThumbnailIndex + 1) % static_cast<int>(m_fields->m_thumbnails.size());
        loadThumbnailAt(next);
    }

    void loadThumbnailAt(int index) {
        if (index < 0 || index >= static_cast<int>(m_fields->m_thumbnails.size())) return;
        m_fields->m_currentThumbnailIndex = index;
        int capturedLevelID = m_fields->m_levelID;
        int token = ++m_fields->m_cycleToken;
        std::string url = m_fields->m_thumbnails[index].url;
        if (!m_fields->m_thumbnails[index].id.empty()) {
            auto sep = (url.find('?') == std::string::npos) ? "?" : "&";
            url += fmt::format("{}_pv={}", sep, m_fields->m_thumbnails[index].id);
        }
        int attemptIndex = index;
        WeakRef<PaimonLevelPage> safeRef = this;
        ThumbnailLoader::get().requestUrlLoad(url, [safeRef, capturedLevelID, token, attemptIndex](CCTexture2D* tex, bool success) {
            auto ref = safeRef.lock();
            auto* self = static_cast<PaimonLevelPage*>(ref.data());
            if (!self || !self->getParent() || self->m_fields->m_cycleToken != token || self->m_fields->m_levelID != capturedLevelID) return;
            if (success && tex) {
                self->m_fields->m_galleryMisses = 0;
                self->applyThumbnail(tex);
            } else if (self->m_fields->m_thumbnails.size() > 1
                && ++self->m_fields->m_galleryMisses < 3) {
                self->loadThumbnailAt((attemptIndex + 1) % static_cast<int>(self->m_fields->m_thumbnails.size()));
            }
        });
    }
    
    void applyThumbnail(CCTexture2D* tex) {
        if (!tex || !m_levelDisplay) return;

        // keep the previous clipper until the new one fades in
        Ref<CCNode> oldClipper = m_fields->m_thumbClipper;

        auto sprite = CCSprite::createWithTexture(tex);
        if (!sprite) return;

        CCSize boxSize = m_levelDisplay->getContentSize();

        float cornerRadius = std::clamp(boxSize.height * 0.11f, 6.f, 14.f);
        auto stencil = paimon::SpriteHelper::createRoundedRectStencil(boxSize.width, boxSize.height, cornerRadius);
        if (!stencil) return;

        auto clipper = CCClippingNode::create(stencil);
        clipper->setContentSize(boxSize);
        clipper->setAnchorPoint({0.5f, 0.5f});
        clipper->setPosition(boxSize / 2);

        // a 0-size texture would make the scale inf and poison the transform.
        if (sprite->getContentSize().width <= 0.f || sprite->getContentSize().height <= 0.f) return;
        float scaleX = boxSize.width / sprite->getContentSize().width;
        float scaleY = boxSize.height / sprite->getContentSize().height;
        float scale = std::max(scaleX, scaleY);

        sprite->setScaleX(scale);
        sprite->setScaleY(scale * 0.985f); // no one-pixel vertical overflow
        sprite->setPosition(boxSize / 2);
        sprite->setColor({255, 255, 255});
        sprite->setOpacity(0);

        clipper->addChild(sprite);

        auto darkOverlay = CCSprite::create();
        if (darkOverlay) {
            darkOverlay->setTextureRect(CCRect(0, 0, boxSize.width, boxSize.height + 2.f)); // cover edge pixels
            darkOverlay->setColor({0, 0, 0});
            darkOverlay->setOpacity(0);
            darkOverlay->setPosition(boxSize / 2);
            clipper->addChild(darkOverlay, 2);
        }

        // negative z-order (-1) keeps thumbnail and dark overlay behind vanilla level title, difficulty face, and star labels.
        clipper->setID("paimbnails-clipper"_spr);
        m_levelDisplay->addChild(clipper, -1);

        constexpr float kFadeDur = 0.35f;
        sprite->runAction(CCFadeIn::create(kFadeDur));
        if (darkOverlay) darkOverlay->runAction(CCFadeTo::create(kFadeDur, 45));

        m_fields->m_thumbClipper = clipper;
        m_fields->m_thumbSprite = sprite;

        if (oldClipper) {
            clipper->runAction(CCSequence::create(
                CCDelayTime::create(kFadeDur + 0.02f),
                CallFuncExt::create([oldClipper]() {
                    if (oldClipper && oldClipper->getParent()) {
                        oldClipper->removeFromParent();
                    }
                }),
                nullptr
            ));
        }
    }
};
