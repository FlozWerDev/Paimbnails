#include <Geode/binding/InfoLayer.hpp>
#include <Geode/modify/InfoLayer.hpp>
#include <Geode/ui/NodeEvent.hpp>
#include "../framework/HookConventions.hpp"
#include <Geode/binding/GJUserScore.hpp>
#include <Geode/binding/GJGameLevel.hpp>
#include <Geode/binding/GJLevelList.hpp>
#include <Geode/binding/GJCommentListLayer.hpp>
#include <Geode/binding/CommentCell.hpp>
#include <Geode/binding/TextArea.hpp>
#include <Geode/utils/cocos.hpp>
#include <Geode/loader/Mod.hpp>
#include "../utils/Shaders.hpp"
#include "../blur/BlurSystem.hpp"
#include "../utils/SpriteHelper.hpp"
#include "../utils/SafeNodeHandle.hpp"
#include "../utils/CommentBgHider.hpp"
#include "../managers/ThumbnailAPI.hpp"
#include "../features/thumbnails/services/ThumbnailLoader.hpp"
#include "../features/profile-music/services/ProfileMusicManager.hpp"
#include "../features/profiles/services/ProfileImageService.hpp"
#include "../features/profiles/services/ProfileImageCache.hpp"
#include "../utils/AnimatedGIFSprite.hpp"
#include "../framework/EventBus.hpp"
#include "../framework/ModEvents.hpp"
#include "../core/RuntimeLifecycle.hpp"
#include "../features/translator/TranslatorConfig.hpp"
#include "../features/translator/ui/TextSwapAnimation.hpp"
#include "../features/translator/ui/TranslateToggle.hpp"
#include <algorithm>
#include <tuple>

using namespace geode::prelude;

class $modify(PaimonInfoLayer, InfoLayer) {
    static void onModify(auto& self) {
        paimon::hooks::afterNodeIdsOrLate(self, "InfoLayer::init");
    }

    struct Fields {
        Ref<CCClippingNode> m_bgClip = nullptr;
        bool m_hasCaveEffect = false;
        int m_levelID = 0;
        paimon::SubscriptionHandle m_bgEventHandle = 0;
        int m_bgRequestToken = 0;
        int m_styleTickCount = 0;
        bool m_bgSettled = false;
        uintptr_t m_lastBgTex = 0;
        paimon::SafeNodeHandle<cocos2d::CCNode> m_descToggle;

        ~Fields() {
            if (paimon::isRuntimeShuttingDown()) return;
            if (m_bgEventHandle != 0) {
                paimon::EventBus::get().unsubscribe(m_bgEventHandle);
                m_bgEventHandle = 0;
            }
        }
    };

    std::tuple<CCNode*, CCSize, CCPoint> resolvePopupBackgroundLayout() {
        auto layer = this->m_mainLayer;
        if (!layer) return {nullptr, CCSizeZero, CCPointZero};

        auto layerSize = layer->getContentSize();
        auto layout = paimon::SpriteHelper::resolveBgLayout(
            layer, CCSize(440.f, 290.f), ccp(layerSize.width * 0.5f, layerSize.height * 0.5f));
        return {layer, layout.size, layout.position};
    }

    CCClippingNode* buildBlurBackgroundClip(CCSprite* backgroundSprite, CCSize const& imgArea, CCPoint popupCenter) {
        if (!backgroundSprite || imgArea.width <= 0.f || imgArea.height <= 0.f) return nullptr;

        backgroundSprite->setPosition(ccp(imgArea.width * 0.5f, imgArea.height * 0.5f));

        // same corner radius as the level leaderboard popup background
        auto stencil = paimon::SpriteHelper::createRoundedRectStencil(imgArea.width, imgArea.height, 8.f);
        auto clip = CCClippingNode::create();
        if (!stencil || !clip) return nullptr;

        clip->setStencil(stencil);
        clip->setContentSize(imgArea);
        clip->setAnchorPoint(ccp(0.5f, 0.5f));
        clip->setPosition(popupCenter);
        clip->setID("paimon-infolayer-bg-clip"_spr);
        clip->addChild(backgroundSprite);

        auto dark = CCLayerColor::create(ccc4(0, 0, 0, 120));
        dark->setContentSize(imgArea);
        dark->setAnchorPoint(ccp(0, 0));
        dark->setPosition(ccp(0, 0));
        dark->setID("paimon-infolayer-dark-overlay"_spr);
        clip->addChild(dark);
        return clip;
    }

    void removeAllInfoLayerBgClips() {
        auto layer = this->m_mainLayer;
        if (!layer) return;
        // remove every bg clip; delayed single-id cleanup could leak duplicates
        auto* children = layer->getChildren();
        if (!children) return;
        std::vector<CCNode*> toRemove;
        for (auto* child : CCArrayExt<CCNode*>(children)) {
            if (!child) continue;
            auto id = child->getID();
            if (id == "paimon-infolayer-bg-clip"_spr ||
                id == "paimon-infolayer-bg-clip-old"_spr) {
                toRemove.push_back(child);
            }
        }
        for (auto* n : toRemove) {
            n->stopAllActions();
            n->removeFromParent();
        }
        m_fields->m_bgClip = nullptr;
    }

    void installBackgroundClip(CCClippingNode* clip, bool fadeIn) {
        auto layer = this->m_mainLayer;
        if (!layer || !clip) return;

        this->unschedule(schedule_selector(PaimonInfoLayer::cleanupOldBgClip));
        removeAllInfoLayerBgClips();

        if (fadeIn) {
            if (auto bgSprite = clip->getChildByType<CCSprite>(0)) {
                bgSprite->setOpacity(0);
                bgSprite->runAction(CCFadeTo::create(0.3f, 255));
            }
        }

        layer->addChild(clip, -1);
        m_fields->m_bgClip = clip;

        styleInfoLayerBgs(layer);
        addInfoAreaPanel();
        ensureDescriptionTranslator();
        this->unschedule(schedule_selector(PaimonInfoLayer::tickStyleBgs));
        // short catch-up for cells that finish loading after clip setup
        m_fields->m_styleTickCount = 0;
        this->schedule(schedule_selector(PaimonInfoLayer::tickStyleBgs), 0.8f);
    }

    $override
    bool init(GJGameLevel* level, GJUserScore* score, GJLevelList* list, GJEditorSoundConfig* soundConfig) {
        if (!InfoLayer::init(level, score, list, soundConfig)) return false;
        this->addOnExitCallback([this] {
            this->handleExit();
            return true;
        });

        // the description text area is created by GD after init returns
        this->scheduleOnce(schedule_selector(PaimonInfoLayer::onDescriptionTranslatorDelay), 0.25f);

        if (score) {
            int accountID = score->m_accountID;
            if (accountID <= 0) return true;

            auto gifKey = ProfileImageService::get().getProfileImgGifKey(accountID);
            if (!gifKey.empty() && AnimatedGIFSprite::isCached(gifKey)) {
                applyBlurredBackgroundGif(gifKey);
            }

            CCTexture2D* tex = getProfileImgCachedTexture(accountID);
            bool needsAnimatedFetch = !gifKey.empty() && !AnimatedGIFSprite::isCached(gifKey);
            if (needsAnimatedFetch || !tex) {
                Ref<InfoLayer> safeRef = this;
                ThumbnailAPI::get().downloadProfileImg(accountID, [safeRef, accountID](bool success, CCTexture2D* texture) {
                    if (success && texture) {
                        // retain the autoreleased texture across the second main-thread hop
                        Ref<CCTexture2D> texRef = texture;
                        Loader::get()->queueInMainThread([safeRef, accountID, texRef]() {
                            if (paimon::isRuntimeShuttingDown()) return;
                            auto* self = static_cast<PaimonInfoLayer*>(safeRef.data());
                            if (self && self->getParent()) {
                                auto liveGifKey = ProfileImageService::get().getProfileImgGifKey(accountID);
                                if (!liveGifKey.empty() && AnimatedGIFSprite::isCached(liveGifKey)) {
                                    self->applyBlurredBackgroundGif(liveGifKey);
                                } else {
                                    self->applyBlurredBackground(texRef);
                                }
                            }
                        });
                    }
                }, false);
                if (tex && !m_fields->m_bgClip) {
                    applyBlurredBackground(tex);
                }
                return true;
            }

            if (!m_fields->m_bgClip) {
                applyBlurredBackground(tex);
            }

            if (ProfileMusicManager::get().isPlaying()) {
                ProfileMusicManager::get().applyCaveEffect();
                m_fields->m_hasCaveEffect = true;
            }
        } else if (level && level->m_levelID.value() > 0) {
            int levelID = level->m_levelID.value();
            m_fields->m_levelID = levelID;

            if (paimon::ThumbnailBackgroundChangedEvent::s_lastLevelID == levelID &&
                paimon::ThumbnailBackgroundChangedEvent::getLastTexture()) {
                applyBlurredBackground(paimon::ThumbnailBackgroundChangedEvent::getLastTexture());
            } else {
                std::string fileName = fmt::format("{}.png", levelID);
                Ref<InfoLayer> safeRef = this;
                ThumbnailLoader::get().requestLoad(levelID, fileName,
                    [safeRef](CCTexture2D* tex, bool) {
                        auto* self = static_cast<PaimonInfoLayer*>(safeRef.data());
                        if (self->getParent() && tex) {
                            self->applyBlurredBackground(tex);
                        }
                    }, 12, false, ThumbnailLoader::Quality::High);
            }

            WeakRef<PaimonInfoLayer> weakSelf = this;
            m_fields->m_bgEventHandle = paimon::EventBus::get().subscribe<paimon::ThumbnailBackgroundChangedEvent>(
                [weakSelf](paimon::ThumbnailBackgroundChangedEvent const& e) {
                    auto ref = weakSelf.lock();
                    auto* self = static_cast<PaimonInfoLayer*>(ref.data());
                    if (!self) return;
                    if (!self->getParent()) return;
                    if (self->m_fields->m_levelID <= 0 || self->m_fields->m_levelID != e.levelID) return;
                    if (!e.texture) return;
                    // follow gallery changes; blur dedups textures
                    self->applyBlurredBackground(e.texture);
                });
        }

        return true;
    }

    void applyBlurredBackground(CCTexture2D* tex) {
        if (!tex) return;

        auto texKey = reinterpret_cast<uintptr_t>(tex);
        if (m_fields->m_bgSettled && m_fields->m_lastBgTex == texKey && m_fields->m_bgClip) {
            return;
        }
        m_fields->m_lastBgTex = texKey;

        auto [layer, popupSize, popupCenter] = resolvePopupBackgroundLayout();
        if (!layer) return;

        float padding = 3.f;
        CCSize imgArea = CCSize(popupSize.width - padding * 2.f, popupSize.height - padding * 2.f);

        int requestToken = ++m_fields->m_bgRequestToken;

        if (!m_fields->m_bgClip) {
            if (auto* blurred = Shaders::createPopupPaimonBlurredSprite(tex, imgArea, 4.0f)) {
                if (auto* clip = buildBlurBackgroundClip(blurred, imgArea, popupCenter)) {
                    installBackgroundClip(clip, false);
                    m_fields->m_bgSettled = true;
                    m_fields->m_lastBgTex = texKey;
                    return;
                }
            }
        }

        m_fields->m_bgSettled = false;

        WeakRef<PaimonInfoLayer> safeRef = this;
// use an empty key so blursystem keys by texture pointer; level-based keys
// collided when gallery textures changed.
        BlurSystem::getInstance()->buildPaimonBlurPriority(
            tex,
            imgArea,
            4.0f,
            std::string{},
            [safeRef, requestToken, imgArea, popupCenter, texKey](CCSprite* blurredSprite) {
                auto ref = safeRef.lock();
                auto* self = static_cast<PaimonInfoLayer*>(ref.data());
                if (!self || !self->getParent()) return;
                if (self->m_fields->m_bgRequestToken != requestToken) return;
                if (!blurredSprite) {
                    self->m_fields->m_bgSettled = false;
                    return;
                }

                if (auto clip = self->buildBlurBackgroundClip(blurredSprite, imgArea, popupCenter)) {
                    self->installBackgroundClip(clip, true);
                }
                self->m_fields->m_bgSettled = true;
                self->m_fields->m_lastBgTex = texKey;
            }
        );
    }

    void applyBlurredBackgroundGif(std::string const& gifKey) {
        auto gif = AnimatedGIFSprite::createFromCache(gifKey);
        if (!gif) return;

        auto [layer, popupSize, popupCenter] = resolvePopupBackgroundLayout();
        if (!layer) return;

        float padding = 3.f;
        CCSize imgArea = CCSize(popupSize.width - padding * 2.f, popupSize.height - padding * 2.f);

        float scaleX = imgArea.width / std::max(1.0f, gif->getContentWidth());
        float scaleY = imgArea.height / std::max(1.0f, gif->getContentHeight());
        gif->setScale(std::max(scaleX, scaleY));
        gif->setAnchorPoint(ccp(0.5f, 0.5f));
        gif->setPosition(ccp(imgArea.width * 0.5f, imgArea.height * 0.5f));
        // static first frame for the full popup background
        gif->stop();

        if (auto clip = buildBlurBackgroundClip(gif, imgArea, popupCenter)) {
            ++m_fields->m_bgRequestToken;
            installBackgroundClip(clip, false);
            m_fields->m_bgSettled = true;
        }
    }

    void addInfoAreaPanel() {
        auto* layer = this->m_mainLayer;
        if (!layer) return;
        if (layer->getChildByID("paimon-info-area-bg"_spr)) return;

        TextArea* descText = nullptr;
        GJCommentListLayer* commentList = nullptr;
        auto findNodes = [&](auto const& self, CCNode* node) -> void {
            if (!node || (descText && commentList)) return;
            if (!descText) {
                auto* area = typeinfo_cast<TextArea*>(node);
                // comment text areas live inside cells, not the level description
                bool inCell = false;
                for (auto* p = node->getParent(); p && !inCell; p = p->getParent()) {
                    inCell = typeinfo_cast<CommentCell*>(p) != nullptr;
                }
                if (area && !inCell) descText = area;
            }
            if (!commentList) commentList = typeinfo_cast<GJCommentListLayer*>(node);
            if (auto* children = node->getChildren()) {
                for (auto* child : CCArrayExt<CCNode*>(children)) {
                    self(self, child);
                }
            }
        };
        findNodes(findNodes, layer);
        if (!descText || !commentList) return;

        CCSize clSize = commentList->getScaledContentSize();
        CCPoint clBL = commentList->convertToWorldSpace(ccp(0.f, 0.f));
        CCPoint clBLinLayer = layer->convertToNodeSpace(clBL);

        CCSize descSz = descText->getScaledContentSize();
        CCPoint descBL = descText->convertToWorldSpace(ccp(0.f, 0.f));
        CCPoint descTR = descText->convertToWorldSpace(ccp(descSz.width, descSz.height));
        CCPoint blInLayer = layer->convertToNodeSpace(descBL);
        CCPoint trInLayer = layer->convertToNodeSpace(descTR);

        float padding = 6.f;
        float panelW = clSize.width;
        float panelH = (trInLayer.y - blInLayer.y) + padding * 2.f + 30.f;
        float panelCenterX = clBLinLayer.x + clSize.width * 0.5f;
        float panelCenterY = (blInLayer.y + trInLayer.y) * 0.5f;

        if (panelH < 10.f || panelW < 10.f) return;

        auto panel = paimon::SpriteHelper::createDarkPanel(panelW, panelH, 150, 6.f);
        panel->setAnchorPoint(ccp(0.5f, 0.5f));
        panel->setPosition(ccp(panelCenterX, panelCenterY));
        panel->setID("paimon-info-area-bg"_spr);
        layer->addChild(panel, 0);
    }

    // level descriptions live in a TextArea outside the comment cells.
    void ensureDescriptionTranslator() {
        if (paimon::isRuntimeShuttingDown()) return;
        auto* layer = this->m_mainLayer;
        if (!layer || !this->m_level) return;
        if (layer->getChildByID("paimon-desc-translator"_spr)) return;

        std::string original = this->m_level->m_levelDesc;
        if (original.empty()) return;

        TextArea* descText = nullptr;
        std::function<void(CCNode*)> walk = [&](CCNode* node) {
            if (!node || descText) return;
            if (auto* area = typeinfo_cast<TextArea*>(node)) {
                bool inCell = false;
                for (auto* p = node->getParent(); p && !inCell; p = p->getParent()) {
                    inCell = typeinfo_cast<CommentCell*>(p) != nullptr;
                }
                if (!inCell) {
                    descText = area;
                    return;
                }
            }
            if (auto* children = node->getChildren()) {
                for (auto* child : CCArrayExt<CCNode*>(children)) walk(child);
            }
        };
        walk(layer);
        if (!descText) return;

        WeakRef<TextArea> weakDesc = descText;
        auto* toggle = paimon::translate::TranslateToggle::create(original,
            [weakDesc](std::string const& text) {
                auto desc = weakDesc.lock();
                if (!desc) return;
                desc->setString(text);
                paimon::translate::ui::animateTextSwap(desc.data());
            });
        if (!toggle) return;

        toggle->setID("paimon-desc-translator"_spr);
        auto const size = descText->getScaledContentSize();
        auto const bottomLeft = layer->convertToNodeSpace(descText->convertToWorldSpace({0.f, 0.f}));
        float x = bottomLeft.x - 20.f;
        if (x < 22.f) x = bottomLeft.x + size.width + 20.f;
        toggle->setPosition({x, bottomLeft.y + 12.f});
        toggle->setVisible(paimon::translate::loadSettings().enabled);
        layer->addChild(toggle, 6);
        m_fields->m_descToggle = toggle;

        if (paimon::translate::loadSettings().autoTranslate) {
            static_cast<paimon::translate::TranslateToggle*>(toggle)->translate(true);
        }
    }

    void onDescriptionTranslatorDelay(float) {
        ensureDescriptionTranslator();
    }

    void styleInfoLayerBgs(CCNode* root) {
        if (!root) return;

        auto walk = [&](auto const& self, CCNode* parent) -> void {
            if (!parent) return;
            auto* children = parent->getChildren();
            if (!children) return;
            for (auto* child : CCArrayExt<CCNode*>(children)) {
                if (!child) continue;

                if (child->getID() == "alphalaneous.happy_textures/special-border") {
                    child->setVisible(false);
                }

                if (auto* commentList = typeinfo_cast<GJCommentListLayer*>(child)) {
                    commentList->setOpacity(0);

                    auto* listChildren = commentList->getChildren();
                    if (listChildren) {
                        for (auto* lc : CCArrayExt<CCNode*>(listChildren)) {
                            if (!lc) continue;
                            auto id = lc->getID();
                            if (id == "left-border" || id == "right-border" ||
                                id == "top-border" || id == "bottom-border") {
                                lc->setVisible(false);
                            }
                        }
                    }

                    paimon::commentbg::hideCommentCellBgs(commentList);
                }

                self(self, child);
            }
        };

        walk(walk, root);
    }

    void cleanupOldBgClip(float) {        auto* layer = this->m_mainLayer;
        if (!layer) return;
        if (auto* old = layer->getChildByID("paimon-infolayer-bg-clip-old"_spr)) old->removeFromParent();
    }

    void tickStyleBgs(float) {
        if (auto* layer = this->m_mainLayer) {
            styleInfoLayerBgs(layer);
        }
        if (++m_fields->m_styleTickCount >= 5) {
            this->unschedule(schedule_selector(PaimonInfoLayer::tickStyleBgs));
        }
    }

// gd rebuilds the list on setup/response/paging; skip when no paimon bg is installed
    void styleCommentsNow() {
        if (!m_fields->m_bgClip) return;
        if (auto* layer = this->m_mainLayer) styleInfoLayerBgs(layer);
        // re-arm a short catch-up after paging
        m_fields->m_styleTickCount = 0;
        this->unschedule(schedule_selector(PaimonInfoLayer::tickStyleBgs));
        this->schedule(schedule_selector(PaimonInfoLayer::tickStyleBgs), 0.8f);
    }

// setup/response/paging recreate vanilla brown nodes
    $override
    void setupCommentsBrowser(cocos2d::CCArray* comments) {
        InfoLayer::setupCommentsBrowser(comments);
        styleCommentsNow();
    }

    $override
    void loadCommentsFinished(cocos2d::CCArray* comments, char const* key) {
        InfoLayer::loadCommentsFinished(comments, key);
        styleCommentsNow();
    }

    $override
    void loadPage(int page, bool noSetup) {
        InfoLayer::loadPage(page, noSetup);
        styleCommentsNow();
    }

    void stopBackgroundUpdates() {
        if (m_fields->m_bgEventHandle != 0) {
            paimon::EventBus::get().unsubscribe(m_fields->m_bgEventHandle);
            m_fields->m_bgEventHandle = 0;
        }
        ++m_fields->m_bgRequestToken;
    }

#if !defined(GEODE_IS_ARM_MAC) && !defined(GEODE_IS_IOS) && !defined(GEODE_IS_ANDROID64)
    $override
    void keyBackClicked() {
        restoreMusicEffect();
        stopBackgroundUpdates();
        InfoLayer::keyBackClicked();
    }
#endif

    void onClose(CCObject* sender) {
        restoreMusicEffect();
        stopBackgroundUpdates();
        InfoLayer::onClose(sender);
    }

    void handleExit() {
        restoreMusicEffect();
        this->unschedule(schedule_selector(PaimonInfoLayer::tickStyleBgs));
        this->unschedule(schedule_selector(PaimonInfoLayer::cleanupOldBgClip));
        removeAllInfoLayerBgClips();
        stopBackgroundUpdates();
    }

    void restoreMusicEffect() {
        if (m_fields->m_hasCaveEffect) {
            auto& musicMgr = ProfileMusicManager::get();
            if (musicMgr.isPlaying() || musicMgr.isPaused()) {
                musicMgr.removeCaveEffect();
            } else {
                musicMgr.forceRemoveCaveEffect();
            }
            m_fields->m_hasCaveEffect = false;
        }
    }
};
