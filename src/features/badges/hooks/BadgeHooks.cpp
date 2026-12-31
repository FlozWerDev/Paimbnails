#include <Geode/Geode.hpp>
#include <Geode/binding/EmoteSprite.hpp>
#include <Geode/modify/CommentCell.hpp>
#include "../../../framework/HookConventions.hpp"
#include <mutex>
#include <algorithm>
#include "../../moderation/services/ModeratorCache.hpp"
#include "../../emotes/EmoteRenderer.hpp"
#include "../../emotes/services/EmoteService.hpp"
#include "../../emotes/services/EmoteCache.hpp"
#include "../../fonts/FontTag.hpp"
#include "../../../utils/MainThreadDelay.hpp"
#include "../../../utils/CommentTextSelector.hpp"
#include "../../../utils/CommentTextLayout.hpp"
#include "../../../utils/AnimatedGIFSprite.hpp"
#include "../../../utils/SafeNodeHandle.hpp"
#include "../../profiles/services/CustomBadgeService.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../core/modules/ModuleRegistry.hpp"
#include "../services/RoleService.hpp"
#include "../services/RoleBadges.hpp"
#include "../../comment-cards/services/CommentCardCells.hpp"
#include "../../../hooks/LevelCommentCell.hpp"

using namespace geode::prelude;

// wrappers used by profilepage/roleservice; storage lives in moderatorcache.

void moderatorCacheInsert(std::string const& username, bool isMod, bool isAdmin) {
    ModeratorCache::get().insert(username, isMod, isAdmin);
}

bool moderatorCacheGet(std::string const& username, bool& isMod, bool& isAdmin) {
    auto status = ModeratorCache::get().lookup(username);
    if (!status) return false;
    isMod = status->isMod;
    isAdmin = status->isAdmin;
    return true;
}

void showBadgeInfoPopup(CCNode* sender) {
    paimon::badges::showRoleBadgeInfoPopup(sender);
}

// defined after $modify because it needs badgecommentcell.
static void deferEmoteRetry(paimon::SafeNodeHandle<CommentCell> weakSelf,
                            std::string text, std::string font, int retries);

namespace {
CCNode* findCommentTextArea(CCNode* mainLayer) {
    if (!mainLayer) return nullptr;
    if (auto* area = mainLayer->getChildByID("comment-text-area-label")) return area;
    return mainLayer->getChildByID("comment-text-area");
}

}

class $modify(BadgeCommentCell, CommentCell) {
    static void onModify(auto& self) {
        paimon::hooks::afterNodeIdsOrLate(self, "CommentCell::loadFromComment");
    }

    bool isCompactCell() {
        return m_compactMode || (this->getContentSize().height > 1.f && this->getContentSize().height < 54.f);
    }

    void onPaimonBadge(CCObject* sender) {
        if (auto node = typeinfo_cast<CCNode*>(sender)) {
            showBadgeInfoPopup(node);
        }
    }

    $override
    void loadFromComment(GJComment* comment) {
        // comment cards: the previous author's card goes before gd reloads the cell.
        paimon::commentcards::resetCell(this);
        // recycled cells must release overlays before GD replaces their text nodes.
        if (m_mainLayer) {
            if (auto* selector = m_mainLayer->getChildByID("paimon-text-selector"_spr)) {
                selector->removeFromParent();
            }
            if (auto* oldEmote = m_mainLayer->getChildByID("paimon-emote-overlay"_spr)) {
                oldEmote->removeFromParent();
            }
        }
        if (auto* menu = typeinfo_cast<CCMenu*>(this->getChildByIDRecursive("username-menu"))) {
            std::vector<CCNode*> staleBadges;
            for (auto* child : CCArrayExt<CCNode*>(menu->getChildren())) {
                if (!child) continue;
                std::string id = child->getID();
                if (id == "paimon-custom-badge"_spr ||
                    (id.find("paimon-") != std::string::npos && id.find("-badge") != std::string::npos)) {
                    staleBadges.push_back(child);
                }
            }
            for (auto* badge : staleBadges) badge->removeFromParent();
        }
        CommentCell::loadFromComment(comment);
        
        if (!comment || comment->m_commentDeleted || !m_mainLayer) return;

        if (auto* textArea = findCommentTextArea(m_mainLayer)) {
            textArea->setVisible(true);
        }
        if (auto* textLabel = m_mainLayer->getChildByID("comment-text-label")) {
            textLabel->setVisible(true);
        }
        if (paimon::hasValidChildren(m_mainLayer)) {
            for (auto* child : CCArrayExt<CCNode*>(m_mainLayer->getChildren())) {
                if (typeinfo_cast<EmoteSprite*>(child)) {
                    child->setVisible(true);
                }
            }
        }

        paimon::commentcards::attachToCell(this);

        {
            auto fontResult = paimon::fonts::parseFontTag(std::string(comment->m_commentString));
            bool const serviceLoaded = paimon::emotes::EmoteService::get().isLoaded();
            bool const emotesEnabled = paimon::modules::isEnabled("paimbnails.emotes.social");
            bool const hasEmoteSyntax = paimon::emotes::EmoteRenderer::hasEmoteSyntax(fontResult.remainingText);
            bool const hasNativeEmotes = emotesEnabled && paimon::emotes::EmoteRenderer::hasNativeEmoteSyntax(fontResult.remainingText);
            bool const hasEmotes = serviceLoaded && hasEmoteSyntax;
            bool const hasMention = paimon::emotes::EmoteRenderer::hasMentionSyntax(fontResult.remainingText);

            if (fontResult.hasTag || hasEmotes || hasNativeEmotes || hasMention) {
                this->tryRenderWithFont(fontResult.remainingText, fontResult.fontFile, false, fontResult.hasTag);
            }
            if (!serviceLoaded && hasEmoteSyntax) {
                paimon::SafeNodeHandle<CommentCell> weakSelf(static_cast<CommentCell*>(this));
                deferEmoteRetry(weakSelf, fontResult.remainingText, fontResult.fontFile, 10);
            }
            refreshCommentTextSelector(fontResult.remainingText);
        }

        std::string username = comment->m_userName;
        int accountID = comment->m_accountID;

        {
            paimon::SafeNodeHandle<CommentCell> weakSelf(static_cast<CommentCell*>(this));
            std::string capturedUser = username;
            paimon::roles::RoleService::get().fetch(username,
                [weakSelf, capturedUser](paimon::roles::UserRoles roles) {
                    if (!roles.any()) return;
                    auto ref = weakSelf.lock();
                    auto* self = static_cast<BadgeCommentCell*>(ref.data());
                    if (!self || !self->getParent() || !self->m_comment || self->m_comment->m_commentDeleted) return;
                    if (std::string(self->m_comment->m_userName) != capturedUser) return;
                    self->addRoleBadgesToComment(roles);
                });
        }

        if (accountID > 0) {
            paimon::SafeNodeHandle<CommentCell> weakSelf(static_cast<CommentCell*>(this));
            CustomBadgeService::get().fetchBadge(accountID, [weakSelf, accountID](bool success, std::string const& emoteName) {
                if (!success || emoteName.empty()) return;
                auto ref = weakSelf.lock();
                auto* self = static_cast<BadgeCommentCell*>(ref.data());
                if (!self || !self->getParent() || !self->m_comment || self->m_comment->m_commentDeleted) return;
                if (self->m_comment->m_accountID != accountID) return;
                self->addCustomBadgeToComment(emoteName);
            });
        }
    }

    void addRoleBadgesToComment(paimon::roles::UserRoles const& roles) {
        auto menu = typeinfo_cast<CCMenu*>(this->getChildByIDRecursive("username-menu"));
        if (!menu) return;
        auto* percentage = this->getChildByIDRecursive("percentage-label");
        float const targetHeight = isCompactCell() ? 10.5f : 15.5f;
        paimon::badges::applyRoleBadges(
            menu, roles, this,
            menu_selector(BadgeCommentCell::onPaimonBadge),
            targetHeight, percentage
        );
        if (!paimon::levelcomments::isProfileComment(this)) {
            paimon::levelcomments::applyLayout(this);
        }
    }

    void addCustomBadgeToComment(std::string const& emoteName) {
        if (emoteName.empty()) return;

        auto menu = this->getChildByIDRecursive("username-menu");
        if (!menu) return;

        if (menu->getChildByID("paimon-custom-badge"_spr)) return;

        auto emoteOpt = paimon::emotes::EmoteService::get().getEmoteByName(emoteName);
        if (!emoteOpt) return;

        auto emoteInfo = *emoteOpt;
        float targetHeight = isCompactCell() ? 10.5f : 15.5f;

        paimon::SafeNodeHandle<CommentCell> weakSelf(static_cast<CommentCell*>(this));

        paimon::emotes::EmoteCache::get().loadEmote(emoteInfo,
            [weakSelf, targetHeight, emoteName](cocos2d::CCTexture2D* tex, bool isGif, std::vector<uint8_t> const& gifData) {
                if (!tex && !(isGif && !gifData.empty())) return;

                if (isGif && !gifData.empty()) {
                    auto dataCopy = gifData;
                    Loader::get()->queueInMainThread([weakSelf, targetHeight, emoteName, dataCopy = std::move(dataCopy)]() mutable {
                        if (paimon::isRuntimeShuttingDown()) return;
                        auto ref = weakSelf.lock();
                        auto* self = static_cast<BadgeCommentCell*>(ref.data());
                        if (!self || !self->getParent() || !self->m_comment || self->m_comment->m_commentDeleted) return;
                        AnimatedGIFSprite::createAsync(dataCopy, emoteName, [weakSelf, targetHeight](AnimatedGIFSprite* gifSpr) {
                            if (!gifSpr) return;
                            auto ref = weakSelf.lock();
                            auto* self = static_cast<BadgeCommentCell*>(ref.data());
                            if (!self || !self->getParent() || !self->m_comment || self->m_comment->m_commentDeleted) return;
                            auto menu = typeinfo_cast<CCMenu*>(self->getChildByIDRecursive("username-menu"));
                            if (!menu) return;
                            if (menu->getChildByID("paimon-custom-badge"_spr)) return;
                            gifSpr->stop();
                            float maxDim = std::max(gifSpr->getContentWidth(), gifSpr->getContentHeight());
                            if (maxDim > 0) gifSpr->setScale(targetHeight / maxDim);
                            auto btn = CCMenuItemSpriteExtra::create(gifSpr, self, nullptr);
                            if (!btn) return;
                            btn->setID("paimon-custom-badge"_spr);
                            if (auto percentage = self->getChildByIDRecursive("percentage-label")) {
                                menu->insertBefore(btn, percentage);
                            } else {
                                menu->addChild(btn);
                            }
                            menu->updateLayout();
                            if (!paimon::levelcomments::isProfileComment(self)) {
                                paimon::levelcomments::applyLayout(self);
                            }
                        });
                    });
                } else {
                    Ref<CCTexture2D> textureRef = tex;
                    Loader::get()->queueInMainThread([weakSelf, textureRef, targetHeight]() {
                        if (paimon::isRuntimeShuttingDown()) return;
                        auto ref = weakSelf.lock();
                        auto* self = static_cast<BadgeCommentCell*>(ref.data());
                        if (!self || !self->getParent() || !self->m_comment || self->m_comment->m_commentDeleted) return;
                        auto menu = typeinfo_cast<CCMenu*>(self->getChildByIDRecursive("username-menu"));
                        if (!menu) return;
                        if (menu->getChildByID("paimon-custom-badge"_spr)) return;
                        auto* spr = CCSprite::createWithTexture(textureRef.data());
                        if (!spr) return;
                        float maxDim = std::max(spr->getContentWidth(), spr->getContentHeight());
                        if (maxDim > 0) spr->setScale(targetHeight / maxDim);
                        auto btn = CCMenuItemSpriteExtra::create(spr, self, nullptr);
                        if (!btn) return;
                        btn->setID("paimon-custom-badge"_spr);
                        if (auto percentage = self->getChildByIDRecursive("percentage-label")) {
                            menu->insertBefore(btn, percentage);
                        } else {
                            menu->addChild(btn);
                        }
                        menu->updateLayout();
                        if (!paimon::levelcomments::isProfileComment(self)) {
                            paimon::levelcomments::applyLayout(self);
                        }
                    });
                }
            });
    }

    void refreshCommentTextSelector(std::string const& text) {
        if (!m_mainLayer) return;
        CCNode* textNode = m_mainLayer->getChildByID("paimon-emote-overlay"_spr);
        if (!textNode) textNode = findCommentTextArea(m_mainLayer);
        if (!textNode) textNode = m_mainLayer->getChildByID("comment-text-label");
        paimon::CommentTextSelector::attach(m_mainLayer, text, textNode);
    }

    bool tryRenderWithFont(std::string const& commentText, std::string const& fontFile,
                           bool refreshEmotes = false, bool forceRender = false) {
        if (!m_mainLayer) return false;
        auto* oldOverlay = m_mainLayer->getChildByID("paimon-emote-overlay"_spr);
        if (oldOverlay && !refreshEmotes) return false;

        bool const compact = isCompactCell();
        auto* textArea = typeinfo_cast<TextArea*>(findCommentTextArea(m_mainLayer));
        auto* textLabel = typeinfo_cast<CCLabelBMFont*>(m_mainLayer->getChildByID("comment-text-label"));

        CCNode* targetNode = nullptr;
        if (compact) {
            targetNode = (textLabel && textLabel->isVisible())
                ? static_cast<CCNode*>(textLabel)
                : (textArea ? static_cast<CCNode*>(textArea) : static_cast<CCNode*>(textLabel));
        } else {
            targetNode = textArea ? static_cast<CCNode*>(textArea) : static_cast<CCNode*>(textLabel);
        }
        if (!targetNode) return false;

        cocos2d::ccColor3B textColor = {255, 255, 255};
        float maxWidth = 315.f;
        float fontSize = 1.f;

        if (targetNode == textArea && textArea) {
            maxWidth = textArea->m_width * textArea->getScaleX();
            fontSize = textArea->m_scale * textArea->getScale();

            if (auto* bitmapFont = textArea->m_label) {
                auto* lines = bitmapFont->m_lines;
                if (lines && lines->count() > 0) {
                    if (auto* firstLine = typeinfo_cast<CCLabelBMFont*>(lines->objectAtIndex(0))) {
                        textColor = firstLine->getColor();
                        if (auto* firstChild = firstLine->getChildByType<CCSprite>(0)) {
                            textColor = firstChild->getColor();
                        }
                    }
                }
            }
        } else if (textLabel) {
            maxWidth = 270.f;
            fontSize = textLabel->getScale();
            textColor = textLabel->getColor();
        }

        // leave room for emotes in long comments; compact cells render single-line at a clean
        // baseline scale and let LevelCommentCell fit the result uniformly.
        float adjustedFontSize = fontSize;
        if (compact) {
            fontSize = 0.62f;
            maxWidth = 310.f;
            adjustedFontSize = 0.62f;
        } else {
            size_t textLen = commentText.size();
            if (textLen > 80) {
                float reduction = std::min(static_cast<float>(textLen - 80) * 0.004f, 0.25f);
                adjustedFontSize = fontSize * (1.f - reduction);
            }
        }

        auto emoteNode = paimon::emotes::EmoteRenderer::renderComment(
            commentText, 0.f, maxWidth, fontFile.c_str(), adjustedFontSize, forceRender, false, compact
        );
        if (!emoteNode) return false;

        for (auto* child : CCArrayExt<CCNode*>(emoteNode->getChildren())) {
            if (auto* lbl = typeinfo_cast<CCLabelBMFont*>(child)) {
                lbl->setColor(textColor);
            }
        }

        cocos2d::CCRect textBounds;
        bool haveBounds = false;
        if (auto* area = typeinfo_cast<TextArea*>(targetNode);
            area && area->m_label && area->m_label->m_lines) {
            for (auto* line : CCArrayExt<CCLabelBMFont*>(area->m_label->m_lines)) {
                auto lineSize = line->getContentSize();
                auto bounds = paimon::text::convertRect(line, m_mainLayer, {0.f, 0.f, lineSize.width, lineSize.height});
                textBounds = haveBounds ? paimon::text::unionRect(textBounds, bounds) : bounds;
                haveBounds = true;
            }
        }
        if (!haveBounds) {
            auto size = targetNode->getContentSize();
            textBounds = paimon::text::convertRect(targetNode, m_mainLayer, {0.f, 0.f, size.width, size.height});
        }

        emoteNode->setID("paimon-emote-overlay"_spr);
        emoteNode->setAnchorPoint({0.f, 1.f});
        emoteNode->setPosition({textBounds.getMinX(), textBounds.getMaxY()});

        if (oldOverlay) oldOverlay->removeFromParent();
        m_mainLayer->addChild(emoteNode, targetNode->getZOrder() + 1);
        targetNode->setVisible(false);
        if (textArea && textArea != targetNode) textArea->setVisible(false);
        if (textLabel && textLabel != targetNode) textLabel->setVisible(false);
        if (paimon::hasValidChildren(m_mainLayer)) {
            for (auto* child : CCArrayExt<CCNode*>(m_mainLayer->getChildren())) {
                if (typeinfo_cast<EmoteSprite*>(child)) {
                    child->setVisible(false);
                }
            }
        }
        return true;
    }
};

// retry until emotes load, aborting if the recycled cell's text changes.
static void deferEmoteRetry(paimon::SafeNodeHandle<CommentCell> weakSelf,
                            std::string text, std::string font, int retries) {
    paimon::scheduleMainThreadDelay(0.5f,
        [weakSelf, text = std::move(text), font = std::move(font), retries]() {
            auto ref = weakSelf.lock();
            if (!ref || !ref->getParent()) return;

            auto* commentCell = static_cast<BadgeCommentCell*>(ref.data());
            if (!commentCell->m_comment || commentCell->m_comment->m_commentDeleted) return;
            std::string currentText = commentCell->m_comment->m_commentString;
            auto currentParse = paimon::fonts::parseFontTag(currentText);
            if (currentParse.remainingText != text || currentParse.fontFile != font) {
                return;
            }

            if (paimon::emotes::EmoteService::get().isLoaded()) {
                commentCell->tryRenderWithFont(text, font, true, currentParse.hasTag);
                commentCell->refreshCommentTextSelector(text);
                if (!paimon::levelcomments::isProfileComment(commentCell)) {
                    paimon::levelcomments::applyLayout(commentCell);
                }
                return;
            }

            if (retries > 1) {
                deferEmoteRetry(weakSelf, text, font, retries - 1);
            }
        });
}

// profilepage owns the merged badge hook.
