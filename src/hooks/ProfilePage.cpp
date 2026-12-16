#include "../utils/FilesystemPath.hpp"
#include <Geode/binding/GJAccountManager.hpp>
#include <Geode/binding/GJCommentListLayer.hpp>
#include <Geode/binding/SimplePlayer.hpp>
#include <Geode/modify/ProfilePage.hpp>
#include "../framework/HookConventions.hpp"
#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/utils/cocos.hpp>
#include <Geode/utils/string.hpp>
#include <Geode/loader/Event.hpp>
#include <Geode/ui/GeodeUI.hpp>
#include <Geode/ui/PopupManager.hpp>
#include <Geode/loader/Mod.hpp>
#include <Geode/binding/GameManager.hpp>
#include "../utils/Localization.hpp"
#include "../utils/Debug.hpp"
#include "../features/community/ui/CommunityHubLayer.hpp"
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <optional>
#include <vector>
#include <mutex>
#include <atomic>
#include <list>
#include <unordered_map>
#include <unordered_set>
#include "../utils/FileDialog.hpp"
#include "../utils/SafeNodeHandle.hpp"
#include "../managers/ThumbnailAPI.hpp"
#include "../features/capture/ui/CapturePreviewPopup.hpp"
#include "../features/moderation/ui/VerificationCenterLayer.hpp"
#include "../features/moderation/ui/AddModeratorPopup.hpp"
#include "../features/moderation/ui/BanUserPopup.hpp"
#include "../utils/Assets.hpp"
#include "../utils/PaimonButtonHighlighter.hpp"
#include "../utils/ImageConverter.hpp"
#include "../utils/HttpClient.hpp"
#include "../features/moderation/services/ModerationService.hpp"
#include "../features/badges/services/RoleService.hpp"
#include "../features/badges/services/RoleBadges.hpp"
#include "../features/profile-music/services/ProfileMusicManager.hpp"
#include "../features/audio/services/AudioContextCoordinator.hpp"
#include "../features/transitions/services/TransitionManager.hpp"
#include "../features/profile-music/ui/ProfileMusicPopup.hpp"
#include "../features/profiles/ui/RateProfilePopup.hpp"
#include "../features/profiles/ui/ProfileReviewsPopup.hpp"
#include "../features/collab-credits/ui/ProfileCollabStat.hpp"
#include "../features/profiles/services/ProfileImageService.hpp"
#include "../features/profiles/services/ProfileImageCache.hpp"
#include "../core/Settings.hpp"
#include "../core/RuntimeLifecycle.hpp"
#include "../utils/Shaders.hpp"
#include "../utils/ImageLoadHelper.hpp"
#include "../utils/ThreadTracker.hpp"
#include <Geode/ui/LoadingSpinner.hpp>
#include <Geode/ui/NodeEvent.hpp>
#include "../utils/PaimonNotification.hpp"
#include "../utils/PaimonLoadingOverlay.hpp"
#include "../utils/PaimonDrawNode.hpp"
#include "../utils/BetaUploadWarning.hpp"
#include <Geode/binding/FLAlertLayer.hpp>
#include "../features/moderation/services/ModeratorCache.hpp"
#include "../features/profiles/services/ProfileThumbs.hpp"
#include "../features/profiles/services/ProfileConfigSerialization.hpp"
#include "../features/profiles/services/VanillaProfileLayout.hpp"
#include "../utils/SpriteHelper.hpp"
#include "../utils/CommentBgHider.hpp"
#include "../framework/compat/SceneLocators.hpp"
#include "../utils/FormatDetect.hpp"
#include "../utils/GIFDecoder.hpp"
#include "../utils/AnimatedGIFSprite.hpp"
#include "../utils/VideoThumbnailSprite.hpp"
#include "../features/emotes/services/EmoteService.hpp"
#include "../features/emotes/services/EmoteCache.hpp"
#include "../features/profiles/ui/ProfileSettingsPopup.hpp"
#include "../features/profiles/ui/ProfileBgPickerPopup.hpp"
#include "../features/profiles/ui/ProfileBgGradientPopup.hpp"
#include "../features/profiles/services/ProfileGradientEffects.hpp"
#include "../features/forum/services/ForumApi.hpp"
#include "../features/comment-cards/ui/CommentCardStudioPopup.hpp"
#include "../features/profiles/ui/CustomBadgePickerPopup.hpp"
#include "../features/profiles/services/CustomBadgeService.hpp"
#include "../features/profiles/services/ProfileIdentityStore.hpp"
#include "../features/profiles/ui/ProfileIdentityPopup.hpp"
#include "../features/foryou/services/TasteProfile.hpp"
#include "../features/profiles/ui/ProfileViewsPopup.hpp"
#include "../features/global-icon/GlobalIconRender.hpp"
#include "../features/global-icon/services/GlobalIconService.hpp"
#include "../features/profiles/services/OwnProfileStats.hpp"
#include "../features/icon-copy/IconCopyStore.hpp"
#include "../features/icon-copy/ui/CopyIconsPopup.hpp"
#include "../features/icon-copy/ui/IconSetPreview.hpp"
#include "../features/info-suite/InfoModule.hpp"
#include "../features/info-suite/ui/ProfileInfoPopup.hpp"
#include "../features/achievements/services/AchievementService.hpp"
#include "../features/achievements/ui/ProfileAchievementStat.hpp"
#include "../features/user-status/services/UserStatusService.hpp"
#include "../features/user-status/ui/UserStatusPopup.hpp"
#include "../features/creator-alerts/services/CreatorAlertService.hpp"
#include "../features/creator-alerts/ui/CreatorNotifyPopup.hpp"
#include "../features/creator-alerts/ui/CreatorSocialsConfigPopup.hpp"
#include <Geode/ui/BasedButtonSprite.hpp>
#include "../core/modules/ModuleRegistry.hpp"

using namespace geode::prelude;

namespace {
constexpr std::uintmax_t kProfileImgSyncReadLimit = 8 * 1024 * 1024;
std::mutex s_profileImgBytesMutex;
std::unordered_map<int, std::shared_ptr<std::vector<uint8_t>>> s_profileImgBytes;
std::unordered_set<int> s_profileImgBytesPending;

std::shared_ptr<std::vector<uint8_t>> cachedProfileImgBytes(int accountID) {
    std::lock_guard lock(s_profileImgBytesMutex);
    auto it = s_profileImgBytes.find(accountID);
    return it == s_profileImgBytes.end() ? nullptr : it->second;
}

void storeProfileImgBytes(int accountID, std::shared_ptr<std::vector<uint8_t>> bytes) {
    std::lock_guard lock(s_profileImgBytesMutex);
    s_profileImgBytesPending.erase(accountID);
    if (bytes && !bytes->empty()) s_profileImgBytes[accountID] = std::move(bytes);
    else s_profileImgBytes.erase(accountID);
}

void clearProfileImgBytes(int accountID) {
    std::lock_guard lock(s_profileImgBytesMutex);
    s_profileImgBytes.erase(accountID);
    s_profileImgBytesPending.erase(accountID);
}

bool profileImgCacheIsLarge(int accountID) {
    std::error_code ec;
    auto const size = std::filesystem::file_size(getProfileImgCachePath(accountID), ec);
    return !ec && size > kProfileImgSyncReadLimit;
}

struct CachedThumbStats {
    int uploadCount = 0;
    int creatorRank = 0;
};
std::mutex s_thumbStatsCacheMutex;
std::unordered_map<int, CachedThumbStats> s_thumbStatsCache;

std::optional<CachedThumbStats> cachedThumbStats(int accountID) {
    if (accountID <= 0) return std::nullopt;
    std::lock_guard lock(s_thumbStatsCacheMutex);
    auto it = s_thumbStatsCache.find(accountID);
    if (it == s_thumbStatsCache.end()) return std::nullopt;
    return it->second;
}

void storeThumbStats(int accountID, int uploadCount, int creatorRank) {
    if (accountID <= 0) return;
    std::lock_guard lock(s_thumbStatsCacheMutex);
    s_thumbStatsCache[accountID] = {std::max(0, uploadCount), std::max(0, creatorRank)};
}
}

class $modify(PaimonProfilePage, ProfilePage) {
    static void onModify(auto& self) {
        // needs stable node ids
        paimon::hooks::afterNodeIdsOrLate(self, "ProfilePage::loadPageFromUserInfo");
    }

    enum class ProfileBackdropKind : uint8_t {
        None,
        Media,
        Gradient,
    };

    enum class ThumbnailCountState : uint8_t {
        Loading,
        Ready,
        Unavailable,
    };

    struct Fields {
        Ref<CCMenuItemSpriteExtra> m_gearBtn = nullptr;
        Ref<CCMenuItemSpriteExtra> m_addModBtn = nullptr;
        Ref<CCMenuItemSpriteExtra> m_banBtn = nullptr;
        Ref<CCMenuItemSpriteExtra> m_musicPauseBtn = nullptr;
        Ref<CCMenuItemSpriteExtra> m_creatorNotifyBtn = nullptr;
        std::string m_profileUsername;
        std::string m_gdTwitchURL;
        std::string m_gdYoutubeURL;
        Ref<CCClippingNode> m_profileImgClip = nullptr;
        Ref<CCNode> m_profileImgBorder = nullptr;
        bool m_isApprovedMod = false;
        bool m_isAdmin = false;
        bool m_musicPlaying = false;
        bool m_menuMusicPaused = false;
        int m_fadeStep = 0;
        int m_fadeTotalSteps = 0;
        float m_fadeFromVol = 0.0f;
        float m_fadeToVol = 0.0f;
        bool m_hasProfileBackdrop = false;
        ProfileBackdropKind m_backdropKind = ProfileBackdropKind::None;
        bool m_leaveForClose = false;
        bool m_pausedForTemporaryExit = false;
        bool m_audioCleanedUp = false;
        uint32_t m_audioSessionToken = 0;
        int64_t m_statusLastSeen = 0;
        bool m_statusOnline = false;
        paimon::status::UserStatusInfo m_userStatus;
        bool m_statusLoaded = false;
        uint64_t m_selfStatusListenerId = 0;

        // snapshot the icon set; m_score may be rebuilt before the popup opens
        paimon::iconcopy::IconSet m_iconSet;

        // ref is intentional; weakref assignment can leave this untracked
        Ref<CCMenu> m_usernameMenuCached = nullptr;

        // tree-walk targets; cached until vanilla relayout
        // strong refs: duplicate ids confuse weakref tracking
        Ref<GJCommentListLayer> m_commentListCached = nullptr;
        Ref<CCNode> m_iconBackgroundCached = nullptr;
        Ref<CCNode> m_iconBackgroundBorderCached = nullptr;
        Ref<CCNode> m_specialBorderCached = nullptr;
        bool m_styleTargetsResolved = false;
        int m_cacheAccountID = 0;

        ~Fields() {
            if (paimon::isRuntimeShuttingDown()) return;
            if (m_selfStatusListenerId != 0) {
                auto const listenerId = m_selfStatusListenerId;
                m_selfStatusListenerId = 0;
                if (paimon::status::UserStatusService::isInitialized()) {
                    paimon::status::UserStatusService::get().removeSelfStatusListener(listenerId);
                }
            }
            if (m_cacheAccountID > 0) clearProfileImgBytes(m_cacheAccountID);
        }
    };

    // cache the recursive lookup; discard if another mod rebuilt the node
    CCMenu* getUsernameMenu() {
        if (auto* cached = m_fields->m_usernameMenuCached.data()) {
            if (cached->getParent() && cached->hasAncestor(this)) {
                return cached;
            }
            m_fields->m_usernameMenuCached = nullptr;
        }
        auto* found = typeinfo_cast<CCMenu*>(this->getChildByIDRecursive("username-menu"));
        m_fields->m_usernameMenuCached = found;
        return found;
    }

    static bool paimonProfilesEnabled() {
        return paimon::modules::isEnabled("paimbnails.paimonprofiles.profile");
    }

    bool canShowModerationControls() {
        return m_fields->m_isApprovedMod || m_fields->m_isAdmin;
    }

    CCMenu* getLeftMenu() {
        if (!this->m_mainLayer) return nullptr;
        auto node = this->m_mainLayer->getChildByID("left-menu");
        return node ? typeinfo_cast<CCMenu*>(node) : nullptr;
    }

    CCMenu* getSocialsMenu() {
        if (!this->m_mainLayer) return nullptr;
        auto node = this->m_mainLayer->getChildByID("socials-menu");
        return node ? typeinfo_cast<CCMenu*>(node) : nullptr;
    }

    static void scaleToFit(CCNode* spr, float targetSize) {
        if (!spr) return;
        float curSize = std::max(spr->getContentWidth(), spr->getContentHeight());
        if (curSize > 0) spr->setScale(targetSize / curSize);
    }

    // shared builder for the small buttons docked in the profile left menu.
    void ensureLeftButton(CCMenu* menu, geode::Ref<CCMenuItemSpriteExtra>& slot, std::string const& id,
            std::string const& assetKey, std::string const& primaryFrame,
            geode::CopyableFunction<CCSprite*()> factory, cocos2d::SEL_MenuHandler selector) {
        if (!menu || slot.data()) return;
        if (this->getChildByIDRecursive(id)) return;
        auto spr = Assets::loadButtonSprite(assetKey, primaryFrame, std::move(factory));
        scaleToFit(spr, 26.f);
        auto btn = CCMenuItemSpriteExtra::create(spr, this, selector);
        btn->setID(id);
        menu->addChild(btn);
        slot = btn;
    }

    void clearIds(std::initializer_list<std::string> ids) {
        for (auto const& id : ids) {
            while (auto* btn = this->getChildByIDRecursive(id)) {
                btn->removeFromParent();
            }
        }
    }

    void ensureGearButton(CCMenu* menu) {
        ensureLeftButton(menu, m_fields->m_gearBtn, "thumbs-gear-button"_spr,
            "profile-gear", "frame:GJ_optionsBtn02_001.png",
            [](){
                auto s = paimon::SpriteHelper::safeCreateWithFrameName("GJ_optionsBtn02_001.png");
                if (!s) s = paimon::SpriteHelper::safeCreateWithFrameName("GJ_optionsBtn_001.png");
                if (!s) s = CCSprite::create();
                return s;
            },
            menu_selector(PaimonProfilePage::onOpenThumbsCenter));
    }

    void ensureAddModeratorButton(CCMenu* menu) {
        ensureLeftButton(menu, m_fields->m_addModBtn, "add-moderator-button"_spr,
            "add-moderator", "frame:GJ_plus2Btn_001.png",
            [](){
                auto s = paimon::SpriteHelper::safeCreateWithFrameName("GJ_plus2Btn_001.png");
                if (!s) s = paimon::SpriteHelper::safeCreateWithFrameName("GJ_plusBtn_001.png");
                if (!s) s = paimon::SpriteHelper::safeCreateWithFrameName("GJ_button_01.png");
                return s;
            },
            menu_selector(PaimonProfilePage::onOpenAddModerator));
    }

    bool ensureReviewsButton(CCMenu* menu) {
        if (!menu) return false;
        if (!paimonProfilesEnabled()) return false;
        if (this->getChildByIDRecursive("profile-reviews-btn"_spr)) return false;
        CCNode* reviewIcon = nullptr;
        if (auto* icon = paimon::SpriteHelper::safeCreate("paim_ui_reviews.png"_spr)) {
            reviewIcon = CircleButtonSprite::create(icon, CircleBaseColor::Green, CircleBaseSize::Medium);
        }
        if (!reviewIcon) reviewIcon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_chatBtn_001.png");
        if (!reviewIcon) reviewIcon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_plainBtn_001.png");
        if (!reviewIcon) return false;
        scaleToFit(reviewIcon, 26.f);
        auto reviewBtn = CCMenuItemSpriteExtra::create(reviewIcon, this, menu_selector(PaimonProfilePage::onProfileReviews));
        reviewBtn->setID("profile-reviews-btn"_spr);
        menu->addChild(reviewBtn);
        return true;
    }

    bool ensureInfoButton(CCMenu* menu) {
        if (!menu) return false;
        if (!paimon::info::subEnabled("info-mod-ids", "info-ids-users", true)) return false;
        if (this->getChildByIDRecursive("profile-info-button"_spr)) return false;
        // gold "i" on the vanilla square account base, matching the stock message/friends buttons.
        CCNode* infoIcon = nullptr;
        if (auto* glyph = paimon::SpriteHelper::safeCreate("paim_ui_info.png"_spr)) {
            if (auto* square = AccountButtonSprite::create(glyph, AccountBaseColor::Purple)) {
                square->setTopRelativeScale(1.1f);
                infoIcon = square;
            }
        }
        // the stock icon is already a cyan round button; a base around it would ring it twice.
        if (!infoIcon) infoIcon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_infoIcon_001.png");
        if (!infoIcon) return false;
        scaleToFit(infoIcon, 26.f);
        auto infoBtn = CCMenuItemSpriteExtra::create(infoIcon, this, menu_selector(PaimonProfilePage::onProfileInfo));
        infoBtn->setID("profile-info-button"_spr);
        menu->addChild(infoBtn);
        return true;
    }

    void createBanButtonInto(CCMenu* menu) {
        if (!menu) return;
        if (auto* existing = typeinfo_cast<CCMenuItemSpriteExtra*>(this->getChildByIDRecursive("ban-user-button"_spr))) {
            m_fields->m_banBtn = existing;
            return;
        }
        auto banSpr = ButtonSprite::create("X", 40, true, "bigFont.fnt", "GJ_button_06.png", 18.f, 0.45f);
        auto banBtn = CCMenuItemSpriteExtra::create(banSpr, this, menu_selector(PaimonProfilePage::onBanUser));
        banBtn->setID("ban-user-button"_spr);
        menu->addChild(banBtn);
        m_fields->m_banBtn = banBtn;
    }

    void removeBanButton() {
        if (m_fields->m_banBtn) {
            m_fields->m_banBtn->removeFromParent();
            m_fields->m_banBtn = nullptr;
        }
        while (auto* btn = this->getChildByIDRecursive("ban-user-button"_spr)) {
            btn->removeFromParent();
        }
    }

    void verifyButtonIntegrity(float) {
        if (!this->getParent()) return;
        if (!this->m_mainLayer) return;
        auto* leftMenu = getLeftMenu();
        if (!leftMenu) return;

        bool needsLayout = false;
        bool const shouldShowBan = !this->m_ownProfile && (m_fields->m_isApprovedMod || m_fields->m_isAdmin);

        if (shouldShowBan) {
            if (!m_fields->m_banBtn || !m_fields->m_banBtn->getParent()) {
                createBanButtonInto(leftMenu);
                needsLayout = true;
            }
            if (m_fields->m_banBtn && !m_fields->m_banBtn->isVisible()) {
                m_fields->m_banBtn->setVisible(true);
                m_fields->m_banBtn->setEnabled(true);
                needsLayout = true;
            }
        } else if (m_fields->m_banBtn || this->getChildByIDRecursive("ban-user-button"_spr)) {
            removeBanButton();
            needsLayout = true;
        }

        if (ensureReviewsButton(leftMenu)) needsLayout = true;
        if (ensureInfoButton(leftMenu)) needsLayout = true;

        if (this->m_ownProfile && (m_fields->m_isApprovedMod || m_fields->m_isAdmin)) {
            if (!m_fields->m_gearBtn || !m_fields->m_gearBtn->getParent()) {
                m_fields->m_gearBtn = nullptr;
                ensureGearButton(leftMenu);
                needsLayout = true;
            }
        }

        if (this->m_ownProfile && m_fields->m_isAdmin) {
            if (!m_fields->m_addModBtn || !m_fields->m_addModBtn->getParent()) {
                m_fields->m_addModBtn = nullptr;
                ensureAddModeratorButton(leftMenu);
                needsLayout = true;
            }
        }

        if (!paimon::settings::profiles::redesignEnabled()) {
            if (auto* usernameMenu = getUsernameMenu()) {
                if (auto* dot = this->getChildByIDRecursive("paimon-user-status-dot"_spr)) {
                    if (dot->getParent() != usernameMenu) {
                        dot->retain();
                        dot->removeFromParentAndCleanup(false);
                        usernameMenu->addChild(dot);
                        dot->release();
                        paimon::profiles::normalizeVanillaUsernameMenu(this->m_mainLayer, getPopupSize());
                    }
                }
            }
        }

        if (needsLayout) {
            if (paimon::settings::profiles::redesignEnabled()) {
                leftMenu->updateLayout();
            } else {
                paimon::profiles::normalizeVanillaLeftMenu(this->m_mainLayer, getPopupSize());
            }
        }
    }

    void onPaimonBadge(CCObject* sender) {
        if (auto node = typeinfo_cast<CCNode*>(sender)) {
            showBadgeInfoPopup(node);
        }
    }

    void addRoleBadgesToProfile(paimon::roles::UserRoles const& roles) {
        auto menu = getUsernameMenu();
        if (!menu) return;
        float const badgeHeight = paimon::settings::profiles::redesignEnabled() ? 20.0f : 16.0f;
        paimon::badges::applyRoleBadges(
            menu, roles, this,
            menu_selector(PaimonProfilePage::onPaimonBadge),
            badgeHeight, nullptr
        );
        paimon::profiles::normalizeVanillaUsernameMenu(this->m_mainLayer, getPopupSize());
    }

    void addModeratorBadge(bool isMod, bool isAdmin) {
        auto menu = getUsernameMenu();
        if (!menu) return;

        if (this->getChildByIDRecursive("paimon-moderator-badge"_spr)) return;
        if (this->getChildByIDRecursive("paimon-admin-badge"_spr)) return;

        CCSprite* badgeSprite = nullptr;
        std::string badgeID;

        if (isAdmin) {
            badgeSprite = CCSprite::create("paim_Admin.png"_spr);
            badgeID = "paimon-admin-badge"_spr;
        } else if (isMod) {
            badgeSprite = CCSprite::create("paim_Moderador.png"_spr);
            badgeID = "paimon-moderator-badge"_spr;
        }

        if (!badgeSprite) return;


        float targetHeight = 20.0f;
        float scale = targetHeight / badgeSprite->getContentSize().height;
        badgeSprite->setScale(scale);

        auto btn = CCMenuItemSpriteExtra::create(
            badgeSprite,
            this,
            menu_selector(PaimonProfilePage::onPaimonBadge)
        );
        btn->setID(badgeID);

        if (auto menuNode = typeinfo_cast<CCMenu*>(menu)) {
            menuNode->addChild(btn);
            menuNode->updateLayout();
        }
    }

    static void paintStatusDot(PaimonDrawNode* dotNode, paimon::status::PresenceState state) {
        paimon::status::paintStatusBadge(dotNode, state, 4.5f);
    }

    // created before the server answers, so the dot never pops into the header later.
    void ensureUserStatusDot() {
        auto menu = typeinfo_cast<CCMenu*>(getUsernameMenu());
        if (!menu) return;

        if (this->getChildByIDRecursive("paimon-user-status-dot"_spr)) return;

        auto* dotNode = PaimonDrawNode::create();
        if (!dotNode) return;

        dotNode->setContentSize({10.f, 10.f});
        dotNode->setAnchorPoint({0.5f, 0.5f});
        dotNode->ignoreAnchorPointForPosition(false);
        auto initialState = m_fields->m_statusLoaded
            ? (this->m_ownProfile ? m_fields->m_userStatus.selfState : m_fields->m_userStatus.state)
            : (m_fields->m_statusOnline ? paimon::status::PresenceState::Online : paimon::status::PresenceState::Offline);
        paintStatusDot(dotNode, initialState);

        auto dotBtn = CCMenuItemSpriteExtra::create(dotNode, this, menu_selector(PaimonProfilePage::onUserStatusDotClicked));
        dotBtn->setID("paimon-user-status-dot"_spr);
        menu->addChild(dotBtn);
        if (paimon::settings::profiles::redesignEnabled()) {
            menu->updateLayout();
        } else {
            paimon::profiles::normalizeVanillaUsernameMenu(this->m_mainLayer, getPopupSize());
        }
    }

    void addUserStatusIndicator(paimon::status::UserStatusInfo const& info) {
        m_fields->m_userStatus = info;
        m_fields->m_statusLoaded = true;
        m_fields->m_statusOnline = info.online;
        m_fields->m_statusLastSeen = info.lastSeen;

        ensureUserStatusDot();

        auto displayState = this->m_ownProfile ? info.selfState : info.state;
        if (auto* dotBtn = typeinfo_cast<CCMenuItemSpriteExtra*>(
                this->getChildByIDRecursive("paimon-user-status-dot"_spr))) {
            if (auto* dotNode = typeinfo_cast<PaimonDrawNode*>(dotBtn->getNormalImage())) {
                paintStatusDot(dotNode, displayState);
            }
        }
    }

    void onUserStatusDotClicked(CCObject*) {
        if (this->m_ownProfile) {
            if (auto* popup = paimon::status::UserStatusPopup::createSelf()) {
                popup->show();
            }
            return;
        }

        std::string username = this->m_score ? std::string(this->m_score->m_userName) : "";
        std::optional<paimon::status::UserStatusInfo> initial = m_fields->m_statusLoaded
            ? std::optional<paimon::status::UserStatusInfo>(m_fields->m_userStatus)
            : std::nullopt;
        if (auto* popup = paimon::status::UserStatusPopup::createForUser(
                this->m_accountID, username, std::move(initial))) {
            popup->show();
        }
    }

    void fetchAndShowUserStatus(int accountID) {
        auto& statusSvc = paimon::status::UserStatusService::get();
        if (this->m_ownProfile) {
            addUserStatusIndicator(statusSvc.getLocalSelfStatus());
            if (m_fields->m_selfStatusListenerId != 0) {
                statusSvc.removeSelfStatusListener(m_fields->m_selfStatusListenerId);
                m_fields->m_selfStatusListenerId = 0;
            }
            WeakRef<ProfilePage> selfWeak = this;
            m_fields->m_selfStatusListenerId = statusSvc.addSelfStatusListener(
                [selfWeak, accountID](paimon::status::UserStatusInfo const& updated) {
                    Loader::get()->queueInMainThread([selfWeak, accountID, updated]() {
                        if (paimon::isRuntimeShuttingDown()) return;
                        auto pageRef = selfWeak.lock();
                        if (!pageRef || !pageRef->getParent()) return;
                        auto* page = static_cast<PaimonProfilePage*>(pageRef.data());
                        if (!page || page->m_accountID != accountID) return;
                        page->addUserStatusIndicator(updated);
                    });
                });
        }

        Ref<ProfilePage> self = this;
        statusSvc.getUserStatus(accountID,
            [self, accountID](bool ok, paimon::status::UserStatusInfo const& info) {
                Loader::get()->queueInMainThread([self, accountID, ok, info]() {
                    if (paimon::isRuntimeShuttingDown()) return;
                    if (!self || !self->getParent()) return;
                    auto* page = static_cast<PaimonProfilePage*>(self.data());
                    if (!page || page->m_accountID != accountID) return;
                    if (!ok && page->m_fields->m_statusLoaded) return;

                    auto merged = info;
                    if (page->m_ownProfile) {
                        auto local = paimon::status::UserStatusService::get().getLocalSelfStatus();
                        local.onlineSince = info.onlineSince;
                        local.online = info.online;
                        merged = local;
                    }
                    page->addUserStatusIndicator(merged);
                });
            });
    }

    static char const* globalRankTrophyFrame(int rank) {
        if (rank <= 1) return "rankIcon_1_001.png";
        if (rank <= 10) return "rankIcon_top10_001.png";
        if (rank <= 50) return "rankIcon_top50_001.png";
        if (rank <= 100) return "rankIcon_top100_001.png";
        if (rank <= 200) return "rankIcon_top200_001.png";
        if (rank <= 500) return "rankIcon_top500_001.png";
        if (rank <= 1000) return "rankIcon_top1000_001.png";
        return "rankIcon_all_001.png";
    }

    static CCNode* buildGlobalRankChip(int rank, float height) {
        auto* root = CCNode::create();
        if (!root) return nullptr;
        root->setAnchorPoint({0.5f, 0.5f});

        auto* icon = paimon::SpriteHelper::safeCreateWithFrameName(globalRankTrophyFrame(rank));
        if (!icon) icon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_starsIcon_001.png");

        auto textStr = fmt::format("Global Rank #{}", GameToolbox::pointsToString(rank));
        auto* label = CCLabelBMFont::create(textStr.c_str(), "bigFont.fnt");
        if (!label) return nullptr;
        label->setScale(std::clamp((height * 0.52f) / std::max(label->getContentHeight(), 1.f), 0.25f, 0.50f));
        label->setColor({255, 226, 92});

        float const iconTarget = height * 0.85f;
        float iconW = 0.f;
        if (icon) {
            float maxDim = std::max(icon->getContentWidth(), icon->getContentHeight());
            if (maxDim > 0.f) icon->setScale(iconTarget / maxDim);
            iconW = icon->getScaledContentSize().width;
        }
        float const gap = icon ? 6.f : 0.f;
        float const labelW = label->getScaledContentSize().width;
        float const totalW = iconW + gap + labelW;

        root->setContentSize({totalW, height});
        if (icon) {
            icon->setAnchorPoint({0.5f, 0.5f});
            icon->setPosition({iconW * 0.5f, height * 0.5f});
            root->addChild(icon);
        }
        label->setAnchorPoint({0.f, 0.5f});
        label->setPosition({iconW + gap, height * 0.5f});
        root->addChild(label);
        return root;
    }

    void registerGlobalRankInIdentity(GJUserScore* score) {
        if (!this->m_mainLayer) return;
        if (auto* store = paimon::profiles::IdentityStore::get(this->m_mainLayer, true)) {
            store->remove("global-rank");
            if (score && score->m_globalRank > 0) {
                int const rank = score->m_globalRank;
                store->set({
                    "global-rank", 1,
                    [rank](float height) { return buildGlobalRankChip(rank, height); },
                    nullptr,
                    ""
                });
            }
        }
    }

    static CCNode* buildThumbnailCountChip(ThumbnailCountState state, int uploadCount, int creatorRank, float height) {
        auto* root = CCNode::create();
        if (!root) return nullptr;
        root->setAnchorPoint({0.5f, 0.5f});

        auto* icon = paimon::SpriteHelper::safeCreate("paim_ui_viewThumb.png"_spr);
        if (!icon) icon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_bigStar_001.png");
        if (!icon) icon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_starsIcon_001.png");

        auto& loc = Localization::get();
        std::string const titleKey = loc.getString("profile.identity.thumbnails");
        std::string textStr;
        ccColor3B textColor = {205, 212, 224};
        if (state == ThumbnailCountState::Loading) {
            textStr = fmt::format("{}: ...", titleKey);
            textColor = {185, 190, 205};
        } else if (state == ThumbnailCountState::Unavailable) {
            textStr = fmt::format("{}: --", titleKey);
            textColor = {185, 190, 205};
        } else {
            textStr = fmt::format("{}: {}", titleKey, GameToolbox::pointsToString(std::max(0, uploadCount)));
            textColor = uploadCount > 0 ? ccColor3B{110, 235, 255} : ccColor3B{205, 212, 224};
        }

        auto* label = CCLabelBMFont::create(textStr.c_str(), "bigFont.fnt");
        if (!label) return nullptr;
        label->setScale(std::clamp((height * 0.50f) / std::max(label->getContentHeight(), 1.f), 0.25f, 0.46f));
        label->setColor(textColor);

        CCLabelBMFont* subLabel = nullptr;
        if (state == ThumbnailCountState::Ready && creatorRank > 0) {
            auto subStr = fmt::format("Top #{} {}", creatorRank, loc.getString("profile.identity.thumbnails_creators"));
            subLabel = CCLabelBMFont::create(subStr.c_str(), "chatFont.fnt");
            if (subLabel) {
                subLabel->setScale(0.50f);
                subLabel->setColor({255, 215, 95});
            }
        }

        float const chipH = subLabel ? std::max(height, 30.f) : height;
        float const iconTarget = height * 0.92f;
        float iconW = 0.f;
        if (icon) {
            float maxDim = std::max(icon->getContentWidth(), icon->getContentHeight());
            if (maxDim > 0.f) icon->setScale(iconTarget / maxDim);
            iconW = icon->getScaledContentSize().width;
        }
        float const gap = icon ? 7.f : 0.f;
        float const labelW = label->getScaledContentSize().width;
        float const subW = subLabel ? subLabel->getScaledContentSize().width : 0.f;
        float const totalW = iconW + gap + std::max(labelW, subW);

        root->setContentSize({totalW, chipH});
        if (icon) {
            icon->setAnchorPoint({0.5f, 0.5f});
            icon->setPosition({iconW * 0.5f, chipH * 0.5f});
            root->addChild(icon);
        }
        label->setAnchorPoint({0.f, 0.5f});
        if (subLabel) {
            label->setPosition({iconW + gap, chipH * 0.68f});
            subLabel->setAnchorPoint({0.f, 0.5f});
            subLabel->setPosition({iconW + gap, chipH * 0.18f});
            root->addChild(subLabel);
        } else {
            label->setPosition({iconW + gap, chipH * 0.5f});
        }
        root->addChild(label);
        return root;
    }

    void registerThumbnailsInIdentity(ThumbnailCountState state, int uploadCount, int creatorRank) {
        if (!this->m_mainLayer) return;
        if (auto* store = paimon::profiles::IdentityStore::get(this->m_mainLayer, true)) {
            std::function<void()> openCreators;
            if (paimon::modules::isEnabled("paimbnails.community.menu")) {
                openCreators = []() {
                    if (auto* scene = CommunityHubLayer::scene(CommunityHubLayer::Tab::TopCreators)) {
                        CCDirector::sharedDirector()->pushScene(CCTransitionFade::create(0.35f, scene));
                    }
                };
            }
            store->set({
                "thumbnails", 2,
                [state, uploadCount, creatorRank](float height) {
                    return buildThumbnailCountChip(state, uploadCount, creatorRank, height);
                },
                std::move(openCreators),
                ""
            });
        }
    }

    void onOpenIdentityPopup(CCObject*) {
        std::string const name = getViewedUsername();
        auto* store = paimon::profiles::IdentityStore::get(this->m_mainLayer);
        if (store && !store->entries().empty()) {
            if (auto* popup = ProfileIdentityPopup::create(name, store)) {
                popup->show();
            }
            return;
        }
        if (!name.empty()) {
            geode::utils::clipboard::write(name);
            Notification::create(Localization::get().getString("profile.identity.copied"),
                NotificationIcon::Info, 1.0f)->show();
        }
    }

    void disableVanillaCopyUsernameButton() {
        auto disableItem = [](CCNode* node) {
            if (!node) return;
            node->setVisible(false);
            if (auto* item = typeinfo_cast<CCMenuItem*>(node)) {
                item->setEnabled(false);
            }
        };
        if (this->m_buttonMenu) {
            disableItem(this->m_buttonMenu->getChildByID("copy-username-button"));
        }
        if (this->m_mainLayer) {
            disableItem(this->m_mainLayer->getChildByIDRecursive("copy-username-button"));
        }
    }

    void attachVanillaUsernameIdentityButton() {
        if (paimon::settings::profiles::redesignEnabled() || !this->m_mainLayer) return;
        auto* label = typeinfo_cast<CCLabelBMFont*>(this->m_mainLayer->getChildByIDRecursive("username-label"));
        if (!label) return;

        // Already wrapped in our clickable button on this page load; resize hitbox after reload/SWR.
        if (auto* parent = typeinfo_cast<CCMenuItemSpriteExtra*>(label->getParent());
            parent && parent->getID() == "paimon-vanilla-username-btn"_spr) {
            auto const sz = label->getScaledContentSize();
            if (sz.width > 1.f && sz.height > 1.f) {
                parent->setContentSize(sz);
                label->setAnchorPoint({0.5f, 0.5f});
                label->setPosition({sz.width * 0.5f, sz.height * 0.5f});
            }
            disableVanillaCopyUsernameButton();
            paimon::profiles::normalizeVanillaUsernameMenu(this->m_mainLayer, getPopupSize());
            return;
        }

        // If another mod or GD already wrapped username-label in a CCMenuItemSprite, route its click.
        if (auto* existingItem = typeinfo_cast<CCMenuItemSprite*>(label->getParent())) {
            existingItem->setTarget(this, menu_selector(PaimonProfilePage::onOpenIdentityPopup));
            disableVanillaCopyUsernameButton();
            return;
        }

        auto* usernameMenu = getUsernameMenu();
        if (usernameMenu && label->getParent() == usernameMenu) {
            while (auto* stale = usernameMenu->getChildByID("paimon-vanilla-username-btn"_spr)) {
                stale->removeFromParent();
            }
            int const z = label->getZOrder();
            label->retain();
            label->removeFromParentAndCleanup(false);
            auto* btn = CCMenuItemSpriteExtra::create(label, this, menu_selector(PaimonProfilePage::onOpenIdentityPopup));
            label->release();
            if (btn) {
                btn->setID("paimon-vanilla-username-btn"_spr);
                usernameMenu->addChild(btn, z);
                disableVanillaCopyUsernameButton();
                paimon::profiles::normalizeVanillaUsernameMenu(this->m_mainLayer, getPopupSize());
            }
        }
    }

    void addCustomBadgeToProfile(std::string const& emoteName) {
        if (emoteName.empty()) return;

        // Keep the profile header clean in both vanilla and redesigned modes:
        // the custom badge lives inside the username identity popup.
        if (auto* store = paimon::profiles::IdentityStore::get(this->m_mainLayer, true)) {
            store->set({"custom-badge", 3, nullptr, nullptr, emoteName});
        }
        while (auto* old = this->getChildByIDRecursive("paimon-custom-badge"_spr)) {
            old->removeFromParent();
        }
    }

    std::string getViewedUsername() {
        if (this->m_score && !this->m_score->m_userName.empty()) {
            return this->m_score->m_userName;
        }
        if (this->m_mainLayer) {
            if (auto* lbl = typeinfo_cast<CCLabelBMFont*>(this->m_mainLayer->getChildByIDRecursive("username-label"))) {
                if (lbl->getString()) return std::string(lbl->getString());
            }
            if (auto* lbl2 = typeinfo_cast<CCLabelBMFont*>(this->m_mainLayer->getChildByIDRecursive("username"))) {
                if (lbl2->getString()) return std::string(lbl2->getString());
            }
        }
        return "";
    }

    void refreshBanButtonVisibility() {
        bool const show = !this->m_ownProfile && canShowModerationControls();
        auto* leftMenu = getLeftMenu();

        if (!show) {
            if (m_fields->m_banBtn || this->getChildByIDRecursive("ban-user-button"_spr)) {
                removeBanButton();
                if (leftMenu) {
                    if (paimon::settings::profiles::redesignEnabled()) {
                        leftMenu->updateLayout();
                    } else {
                        paimon::profiles::normalizeVanillaLeftMenu(this->m_mainLayer, getPopupSize());
                    }
                }
            }
            return;
        }

        if (leftMenu && (!m_fields->m_banBtn || !m_fields->m_banBtn->getParent())) {
            createBanButtonInto(leftMenu);
            if (paimon::settings::profiles::redesignEnabled()) {
                leftMenu->updateLayout();
            } else {
                paimon::profiles::normalizeVanillaLeftMenu(this->m_mainLayer, getPopupSize());
            }
        }
        if (!m_fields->m_banBtn) return;

        m_fields->m_banBtn->setVisible(true);
        m_fields->m_banBtn->setEnabled(true);

        auto targetName = getViewedUsername();
        if (show && !targetName.empty()) {
            auto targetLower = geode::utils::string::toLower(targetName);
            Ref<ProfilePage> self = this;
            int currentAccount = this->m_accountID;
            HttpClient::get().get("/api/moderators", [self, targetLower, currentAccount](bool ok, std::string const& resp) {
                if (!ok) return;
                if (!self || !self->getParent()) return;
                if (self->m_accountID != currentAccount) return;

                auto parsed = matjson::parse(resp);
                if (!parsed.isOk()) return;
                auto root = parsed.unwrap();
                auto mods = root["moderators"];
                if (!mods.isArray()) return;
                auto modsArr = mods.asArray();
                if (!modsArr.isOk()) return;
                for (auto const& v : modsArr.unwrap()) {
                    if (!v.isObject()) continue;
                    auto u = v["username"];
                    if (!u.isString()) continue;
                    auto nameLower = geode::utils::string::toLower(u.asString().unwrapOr(""));
                    if (nameLower == targetLower) {
                        if (auto banBtn = typeinfo_cast<CCMenuItemSpriteExtra*>(self->getChildByIDRecursive("ban-user-button"_spr))) {
                            banBtn->setEnabled(false);
                            banBtn->setOpacity(120);
                        }
                        return;
                    }
                }
            });
        }
    }

    void onBanUser(CCObject*) {
        if (!canShowModerationControls()) {
            PaimonNotify::show(Localization::get().getString("ban.profile.mod_only"), NotificationIcon::Warning);
            return;
        }
        if (this->m_ownProfile) {
            PaimonNotify::show(Localization::get().getString("ban.profile.self_ban"), NotificationIcon::Warning);
            return;
        }

        std::string target = getViewedUsername();
        if (target.empty()) {
            PaimonNotify::show(Localization::get().getString("ban.profile.read_error"), NotificationIcon::Error);
            return;
        }
        
        BanUserPopup::create(target)->show();
    }

    static std::shared_ptr<std::vector<uint8_t>> readProfileImgCacheBytes(int accountID) {
        if (auto cached = cachedProfileImgBytes(accountID)) return cached;
        auto bytes = ImageLoadHelper::readBinaryFile(getProfileImgCachePath(accountID), 64);
        if (bytes.empty()) return nullptr;
        auto shared = std::make_shared<std::vector<uint8_t>>(std::move(bytes));
        storeProfileImgBytes(accountID, shared);
        return shared;
    }

    bool prefetchProfileImgCache(int accountID) {
        if (cachedProfileImgBytes(accountID)) return false;
        if (m_fields->m_cacheAccountID != accountID) {
            if (m_fields->m_cacheAccountID > 0) clearProfileImgBytes(m_fields->m_cacheAccountID);
            m_fields->m_cacheAccountID = accountID;
        }
        {
            std::lock_guard lock(s_profileImgBytesMutex);
            if (!s_profileImgBytesPending.insert(accountID).second) return true;
        }
        paimon::SafeNodeHandle<PaimonProfilePage> weakSelf(this);
        paimon::ThreadTracker::get().spawn([weakSelf, accountID] {
            geode::utils::thread::setName("PaimonProfileImgCacheRead");
            auto bytes = ImageLoadHelper::readBinaryFile(getProfileImgCachePath(accountID), 64);
            auto shared = bytes.empty()
                ? nullptr
                : std::make_shared<std::vector<uint8_t>>(std::move(bytes));
            Loader::get()->queueInMainThread([weakSelf, accountID, shared]() mutable {
                if (paimon::isRuntimeShuttingDown()) {
                    storeProfileImgBytes(accountID, nullptr);
                    return;
                }
                auto page = weakSelf.lock();
                if (!page) {
                    storeProfileImgBytes(accountID, nullptr);
                    return;
                }
                storeProfileImgBytes(accountID, std::move(shared));
                auto* profile = static_cast<PaimonProfilePage*>(page.data());
                if (!profile->tryShowCachedProfileMedia(accountID)) {
                    profile->refreshProfileBackdropAfterVanillaLayout();
                }
            });
        });
        return true;
    }

    static void addProfileImgDarkOverlay(CCNode* clip, CCSize const& imgArea) {
        if (!clip) return;
        auto overlay = CCLayerColor::create(ccc4(0, 0, 0, 60));
        if (!overlay) return;
        overlay->setContentSize(imgArea);
        overlay->setPosition(ccp(0, 0));
        overlay->setAnchorPoint(ccp(0, 0));
        clip->addChild(overlay);
    }

    static CCClippingNode* makeProfileBackdropClip(CCSize const& imgArea, CCPoint const& popupCenter, bool rounded) {
        if (imgArea.width <= 0.f || imgArea.height <= 0.f) return nullptr;
        auto stencil = rounded
            ? paimon::SpriteHelper::createRoundedRectStencil(imgArea.width, imgArea.height)
            : paimon::SpriteHelper::createRectStencil(imgArea.width, imgArea.height);
        if (!stencil) return nullptr;
        auto clip = CCClippingNode::create();
        if (!clip) return nullptr;
        clip->setStencil(stencil);
        clip->setContentSize(imgArea);
        clip->setAnchorPoint(ccp(0.5f, 0.5f));
        clip->setPosition(popupCenter);
        return clip;
    }

    void mountProfileBackdropClip(CCClippingNode* clip, CCSize const& imgArea, CCNode* layer, ProfileBackdropKind kind) {
        if (!paimonProfilesEnabled()) return;
        addProfileImgDarkOverlay(clip, imgArea);
        int clipZ = static_cast<int>(paimon::settings::profiles::profileImgZLayer());
        int const maxSafeZ = this->m_buttonMenu ? (this->m_buttonMenu->getZOrder() - 1) : -1;
        if (clipZ > maxSafeZ) clipZ = maxSafeZ;
        layer->addChild(clip, clipZ);
        auto f = m_fields.self();
        f->m_profileImgClip = clip;
        f->m_hasProfileBackdrop = true;
        f->m_backdropKind = kind;
        styleProfileInternalBgs(layer);
        this->unschedule(schedule_selector(PaimonProfilePage::tickStyleBgs));
        this->schedule(schedule_selector(PaimonProfilePage::tickStyleBgs), 1.5f);
    }

    void clearProfileImgClip() {
        auto f = m_fields.self();
        if (!f->m_profileImgClip) return;
        CCClippingNode* clip = f->m_profileImgClip;
        if (clip) {
            for (auto* child : CCArrayExt<CCNode*>(clip->getChildren())) {
                if (auto* videoSprite = geode::cast::typeinfo_cast<VideoThumbnailSprite*>(child)) {
                    videoSprite->stop();
                }
            }
        }
        f->m_profileImgClip->removeFromParent();
        f->m_profileImgClip = nullptr;
    }

    void displayProfileImgGif(std::string const& gifKey) {
        auto gif = AnimatedGIFSprite::createFromCache(gifKey);
        if (!gif) return;

        clearProfileImgClip();

        auto layer = this->m_mainLayer;
        if (!layer) return;
        auto layout = getProfileBackdropLayout();
        CCSize imgArea = layout.imgArea;
        CCPoint popupCenter = layout.popupCenter;

        auto clip = makeProfileBackdropClip(imgArea, popupCenter, /*rounded=*/false);
        if (!clip) return;

        float scaleX = imgArea.width / std::max(1.0f, gif->getContentWidth());
        float scaleY = imgArea.height / std::max(1.0f, gif->getContentHeight());
        gif->setScale(std::max(scaleX, scaleY));
        gif->setAnchorPoint(ccp(0.5f, 0.5f));
        gif->setPosition(ccp(imgArea.width * 0.5f, imgArea.height * 0.5f));
        gif->play();
        clip->addChild(gif);
        if (gif->getTexture()) {
            cacheProfileImgTexture(this->m_accountID, gif->getTexture());
        }

        mountProfileBackdropClip(clip, imgArea, layer, ProfileBackdropKind::Media);
    }

    void displayProfileImgVideo(std::string const& videoKey) {
        clearProfileImgClip();

        auto video = VideoThumbnailSprite::createFromCache(videoKey);
        if (!video) return;

        auto layer = this->m_mainLayer;
        if (!layer) return;
        auto layout = getProfileBackdropLayout();
        CCSize imgArea = layout.imgArea;
        CCPoint popupCenter = layout.popupCenter;

        auto clip = makeProfileBackdropClip(imgArea, popupCenter, /*rounded=*/false);
        if (!clip) return;

        auto applyCoverScale = [imgArea](VideoThumbnailSprite* spr) {
            if (!spr) return;
            auto sz = spr->getVideoSize();
            float w = std::max(1.0f, sz.width);
            float h = std::max(1.0f, sz.height);
            float sx = imgArea.width  / w;
            float sy = imgArea.height / h;
            spr->setScale(std::max(sx, sy));
        };

        video->setAnchorPoint(ccp(0.5f, 0.5f));
        video->setPosition(ccp(imgArea.width * 0.5f, imgArea.height * 0.5f));

        // don't scale the 1x1 placeholder; use decoder metadata until the first frame
        if (video->hasVisibleFrame()) {
            applyCoverScale(video);
        } else {
            auto sz = video->getVideoSize();
            if (sz.width > 1.f && sz.height > 1.f) {
                applyCoverScale(video);
            } else {
                video->setScale(1.0f);
                video->setVisible(false);
            }
        }
        clip->addChild(video);

        int currentAccountID = this->m_accountID;
        video->setOnFirstVisibleFrame(
            [accountID = currentAccountID, applyCoverScale]
            (VideoThumbnailSprite* readyVideo) {
                if (!readyVideo) return;
                applyCoverScale(readyVideo);
                readyVideo->setVisible(true);
                if (auto* tex = readyVideo->getTexture()) {
                    cacheProfileImgTexture(accountID, tex);
                }
            }
        );
        video->play();

        mountProfileBackdropClip(clip, imgArea, layer, ProfileBackdropKind::Media);

        {
            int videoAccountID = this->m_accountID;
            auto bgConfig = ProfileThumbs::get().getProfileConfig(videoAccountID);
            if (bgConfig.hasConfig && bgConfig.useVideoAudio &&
                !ProfileMusicManager::get().isPlaying() &&
                !ProfileMusicManager::get().isPaused()) {
                checkAndPlayProfileMusic(videoAccountID, std::nullopt, false, false);
            }
        }
    }

    bool hasLocalAnimatedProfileMedia(int accountID) const {
        auto videoKey       = fmt::format("profileimg_video_{}", accountID);
        auto gifKey         = getProfileImgGifCacheKey(accountID);
        if (VideoThumbnailSprite::isCached(videoKey))       return true;
        if (!gifKey.empty() && AnimatedGIFSprite::isCached(gifKey)) return true;
        return false;
    }

    bool hasLocalProfileBackgroundAsset(int accountID) const {
        if (hasLocalAnimatedProfileMedia(accountID)) return true;
        if (getProfileImgCachedTexture(accountID)) return true;
        std::error_code ec;
        auto const fileSize = std::filesystem::file_size(getProfileImgCachePath(accountID), ec);
        return !ec && fileSize > 0;
    }

    struct ProfileBackdropLayout {
        cocos2d::CCSize imgArea;
        cocos2d::CCPoint popupCenter;
    };

    ProfileBackdropLayout getProfileBackdropLayout() const {
        ProfileBackdropLayout layout;
        auto layer = this->m_mainLayer;
        if (!layer) return layout;

        auto layerSize = layer->getContentSize();
        cocos2d::CCSize popupSize = cocos2d::CCSize(440.f, 290.f);
        cocos2d::CCPoint popupCenter = ccp(layerSize.width * 0.5f, layerSize.height * 0.5f);

        auto popupGeo = paimon::compat::InfoLayerLocator::findPopupGeometry(layer);
        if (popupGeo.found) {
            popupSize = popupGeo.size;
            popupCenter = popupGeo.center;
        }

        float padding = 3.f;
        layout.imgArea = CCSize(popupSize.width - padding * 2.f, popupSize.height - padding * 2.f);
        layout.popupCenter = popupCenter;
        return layout;
    }

    bool shouldBlockServerBackdropOverride(int accountID) {
        if (m_fields->m_backdropKind == ProfileBackdropKind::Media) {
            return true;
        }
        return hasLocalProfileBackgroundAsset(accountID);
    }

    bool tryShowCachedProfileMedia(int accountID) {
        if (accountID <= 0) return false;
        std::shared_ptr<std::vector<uint8_t>> diskBytes;
        if (ensureAnimatedProfileImg(accountID, &diskBytes)) {
            return true;
        }
        if (auto* cachedTex = getProfileImgCachedTexture(accountID)) {
            displayProfileImg(accountID, cachedTex);
            return true;
        }
        if (profileImgCacheIsLarge(accountID) && !cachedProfileImgBytes(accountID)) {
            return false;
        }
        auto* diskTex = diskBytes
            ? decodeProfileImgBytes(diskBytes->data(), diskBytes->size())
            : loadProfileImgFromDisk(accountID);
        if (diskTex) {
            cacheProfileImgTexture(accountID, diskTex);
            displayProfileImg(accountID, diskTex);
            return true;
        }
        return false;
    }

    void refreshProfileBackdropAfterVanillaLayout() {
        if (!paimonProfilesEnabled()) return;
        if (!this->getParent() || !this->m_mainLayer) return;
        if (this->m_accountID <= 0) return;

        auto f = m_fields.self();
        auto const accountID = this->m_accountID;

        if (f->m_profileImgClip && f->m_profileImgClip->getParent()) {
            auto layout = getProfileBackdropLayout();
            f->m_profileImgClip->setPosition(layout.popupCenter);
            f->m_profileImgClip->setContentSize(layout.imgArea);
            if (m_fields->m_hasProfileBackdrop) {
                styleProfileInternalBgs(this->m_mainLayer);
            }
            return;
        }

        auto cachedCfg = ProfileThumbs::get().getProfileConfig(accountID);
        bool const hasLocalBgAsset = hasLocalProfileBackgroundAsset(accountID);

        if (cachedCfg.hasConfig && cachedCfg.backgroundType == "none" &&
            !hasLocalAnimatedProfileMedia(accountID) &&
            !hasLocalBgAsset) {
            return;
        }
        if (cachedCfg.hasConfig && cachedCfg.backgroundType == "icon-gradient" &&
            !hasLocalBgAsset) {
            cocos2d::ccColor3B liveA, liveB;
            if (getLiveProfileColors(liveA, liveB)) {
                displayProfileBgGradient(
                    liveA, liveB,
                    cachedCfg.gradientEffect, cachedCfg.gradientSpeed
                );
            }
            return;
        }

        if (f->m_backdropKind == ProfileBackdropKind::Media ||
            (hasLocalBgAsset && cachedCfg.hasConfig)) {
            tryShowCachedProfileMedia(accountID);
        }
    }

    void syncConfigForUploadedMediaBackground(int accountID) {
        if (accountID <= 0) return;
        ThumbnailAPI::get().downloadProfileConfig(accountID,
            [accountID](bool ok, ProfileConfig const& existing) {
                ProfileConfig cfg = ok ? existing : ProfileConfig{};
                cfg.hasConfig = true;
                if (cfg.backgroundType != "icon-gradient" && cfg.backgroundType != "none") {
                    ProfileThumbs::get().cacheProfileConfig(accountID, cfg);
                    return;
                }
                cfg.backgroundType = "gradient";
                cfg.useGradient = false;
                ThumbnailAPI::get().uploadProfileConfig(accountID, cfg,
                    [accountID, cfg](bool success, std::string const&) {
                        if (success) {
                            ProfileThumbs::get().cacheProfileConfig(accountID, cfg);
                        }
                    });
            });
    }

    bool ensureAnimatedProfileImg(int accountID,
                                  std::shared_ptr<std::vector<uint8_t>>* outBytes = nullptr) {
        if (!paimonProfilesEnabled()) return false;
        if (m_fields->m_cacheAccountID != accountID) {
            if (m_fields->m_cacheAccountID > 0) clearProfileImgBytes(m_fields->m_cacheAccountID);
            m_fields->m_cacheAccountID = accountID;
        }

        auto gifKey = getProfileImgGifCacheKey(accountID);
        auto videoKey = fmt::format("profileimg_video_{}", accountID);

        if (VideoThumbnailSprite::isCached(videoKey)) {
            displayProfileImgVideo(videoKey);
            return true;
        }


        if (!gifKey.empty() && AnimatedGIFSprite::isCached(gifKey)) {
            displayProfileImgGif(gifKey);
            return true;
        }

        if (profileImgCacheIsLarge(accountID) && !cachedProfileImgBytes(accountID)) {
            prefetchProfileImgCache(accountID);
            return false;
        }

        auto bytes = readProfileImgCacheBytes(accountID);
        if (!bytes || bytes->empty()) return false;
        if (outBytes) *outBytes = bytes;

        bool const isMp4 = paimon::format::isMp4(bytes->data(), bytes->size());
        if (isMp4) {
            std::string videoKey = fmt::format("profileimg_video_{}", accountID);
            auto* videoSprite = VideoThumbnailSprite::createFromData(*bytes, videoKey);
            if (videoSprite) {
                ProfileImageService::get().rememberProfileImgGifKey(accountID, videoKey);
                displayProfileImgVideo(videoKey);
                return true;
            }
        }

        bool isAnimatedImg = paimon::format::isGif(bytes->data(), bytes->size());
        if (!isAnimatedImg) return false;

        ProfileImageService::get().rememberProfileImgGifKey(accountID, gifKey);

        auto gifResult = GIFDecoder::decode(bytes->data(), bytes->size(), 1);
        if (!gifResult.frames.empty()) {
            auto& firstFrame = gifResult.frames[0];
            if (firstFrame.width > 0 && firstFrame.height > 0) {
                auto img = ImageLoadHelper::createFromRGBA(
                    firstFrame.pixels.data(), firstFrame.width, firstFrame.height, false);
                if (img.success && img.texture) {
                    cacheProfileImgTexture(accountID, img.texture);
                    displayProfileImg(accountID, img.texture);
                    img.texture->autorelease();
                }
            }
        }

        Ref<ProfilePage> safeRef = this;
        AnimatedGIFSprite::createAsync(*bytes, gifKey, [safeRef, accountID, gifKey](AnimatedGIFSprite* sprite) {
            if (!sprite) return;
            Loader::get()->queueInMainThread([safeRef, accountID, gifKey]() {
                if (paimon::isRuntimeShuttingDown()) return;
                if (!safeRef || !safeRef->getParent()) return;
                auto* page = static_cast<PaimonProfilePage*>(safeRef.data());
                if (!page || page->m_accountID != accountID) return;
                page->displayProfileImgGif(gifKey);
            });
        });

        return false;
    }

    void addOrUpdateProfileImgOnPage(int accountID, bool isSelf = false) {
        if (!paimonProfilesEnabled()) return;

        auto f = m_fields.self();
        f->m_hasProfileBackdrop = false;
        f->m_backdropKind = ProfileBackdropKind::None;
        this->unschedule(schedule_selector(PaimonProfilePage::tickStyleBgs));

        clearProfileImgClip();
        if (f->m_profileImgBorder) { f->m_profileImgBorder->removeFromParent(); f->m_profileImgBorder = nullptr; }

        {
            auto cachedCfg = ProfileThumbs::get().getProfileConfig(accountID);
            bool hasLocalAnimatedMedia = hasLocalAnimatedProfileMedia(accountID);
            bool hasLocalBgAsset = hasLocalProfileBackgroundAsset(accountID);

            if (cachedCfg.hasConfig && cachedCfg.backgroundType == "icon-gradient" &&
                !hasLocalBgAsset) {
                cocos2d::ccColor3B liveA, liveB;
                if (getLiveProfileColors(liveA, liveB)) {
                    this->displayProfileBgGradient(
                        liveA, liveB,
                        cachedCfg.gradientEffect, cachedCfg.gradientSpeed
                    );
                }
                return;
            }
            if (cachedCfg.hasConfig && cachedCfg.backgroundType == "none" &&
                !hasLocalAnimatedMedia) {
                return;
            }
        }

        // don't show media until config is known; scorecell image would flash as backdrop
        auto cachedCfgForMedia = ProfileThumbs::get().getProfileConfig(accountID);
        bool configAllowsMedia = cachedCfgForMedia.hasConfig &&
            cachedCfgForMedia.backgroundType != "none" &&
            cachedCfgForMedia.backgroundType != "icon-gradient";

        bool queuedAnimated = false;
        if (configAllowsMedia || hasLocalProfileBackgroundAsset(accountID)) {
            std::shared_ptr<std::vector<uint8_t>> diskBytes;
            queuedAnimated = ensureAnimatedProfileImg(accountID, &diskBytes);

            if (!queuedAnimated) {
                CCTexture2D* cachedTex = getProfileImgCachedTexture(accountID);
                if (cachedTex) {
                    this->displayProfileImg(accountID, cachedTex);
                } else if (!profileImgCacheIsLarge(accountID) || cachedProfileImgBytes(accountID)) {
                    auto* diskTex = diskBytes
                        ? decodeProfileImgBytes(diskBytes->data(), diskBytes->size())
                        : loadProfileImgFromDisk(accountID);
                    if (diskTex) {
                        cacheProfileImgTexture(accountID, diskTex);
                        this->displayProfileImg(accountID, diskTex);
                    }
                }
            }
        }

        WeakRef<PaimonProfilePage> cfgSelf = this;
        ThumbnailAPI::get().downloadProfileConfig(accountID,
            [cfgSelf, accountID](bool ok, ProfileConfig const& cfg) {
                if (!ok || !cfg.hasConfig) return;
                ProfileThumbs::get().cacheProfileConfig(accountID, cfg);
                if (cfg.backgroundType == "icon-gradient") {
                    Loader::get()->queueInMainThread([cfgSelf, accountID, cfg]() {
                        if (paimon::isRuntimeShuttingDown()) return;
                        auto page = cfgSelf.lock();
                        if (!page) return;
                        if (page->m_accountID != accountID) return;
                        auto* selfPaimon = static_cast<PaimonProfilePage*>(page.data());
                        if (selfPaimon && selfPaimon->shouldBlockServerBackdropOverride(accountID)) {
                            return;
                        }
                        cocos2d::ccColor3B liveA, liveB;
                        if (page->getLiveProfileColors(liveA, liveB)) {
                            page->displayProfileBgGradient(
                                liveA, liveB,
                                cfg.gradientEffect, cfg.gradientSpeed
                            );
                        }
                    });
                } else if (cfg.backgroundType == "none") {
                    Loader::get()->queueInMainThread([cfgSelf, accountID]() {
                        if (paimon::isRuntimeShuttingDown()) return;
                        auto page = cfgSelf.lock();
                        if (!page) return;
                        if (page->m_accountID != accountID) return;
                        auto* selfPaimon = static_cast<PaimonProfilePage*>(page.data());
                        if (selfPaimon && selfPaimon->shouldBlockServerBackdropOverride(accountID)) {
                            return;
                        }
                        page->clearProfileBgVisual();
                    });
                } else {
                    Loader::get()->queueInMainThread([cfgSelf, accountID]() {
                        if (paimon::isRuntimeShuttingDown()) return;
                        auto page = cfgSelf.lock();
                        if (!page) return;
                        if (page->m_accountID != accountID) return;
                        auto* selfPaimon = static_cast<PaimonProfilePage*>(page.data());
                        if (!selfPaimon) return;
                        if (selfPaimon->m_fields->m_hasProfileBackdrop) return;
                        selfPaimon->tryShowCachedProfileMedia(accountID);
                    });
                }
            });

        Ref<ProfilePage> self = this;
        ThumbnailAPI::get().downloadProfileImg(accountID, [self, accountID](bool success, CCTexture2D* texture) {
            if (!self || !self->getParent()) return;

            if (success) {
                auto* page = static_cast<PaimonProfilePage*>(self.data());
                if (!page) return;
                if (self->m_accountID != accountID) return;

                auto cfg = ProfileThumbs::get().getProfileConfig(accountID);
                if (cfg.hasConfig && cfg.backgroundType == "icon-gradient" &&
                    !page->shouldBlockServerBackdropOverride(accountID)) {
                    return;
                }
                if (cfg.hasConfig && cfg.backgroundType == "none" &&
                    !page->shouldBlockServerBackdropOverride(accountID)) {
                    return;
                }

                if (texture) {
                    cacheProfileImgTexture(accountID, texture);
                }

                if (!cfg.hasConfig && !page->shouldBlockServerBackdropOverride(accountID)) {
                    return;
                }

                if (!page->ensureAnimatedProfileImg(accountID) && texture) {
                    page->displayProfileImg(accountID, texture);
                }
            }
        }, isSelf);
    }

    static bool isBrownColor(ccColor3B const& c) {
        return (c.r >= 0x70 && c.g >= 0x20 && c.g <= 0xA0 && c.b <= 0x70 && c.r > c.g && c.g >= c.b);
    }

    static bool isDarkBgColor(ccColor3B const& c) {
        return (c.r <= 0x60 && c.g <= 0x50 && c.b <= 0x40 && (c.r + c.g + c.b) > 0);
    }

    static void tintScale9(CCScale9Sprite* s9, ccColor3B const& color, GLubyte opacity) {
        if (!s9) return;

        s9->setCascadeColorEnabled(true);
        s9->setCascadeOpacityEnabled(true);
        s9->setColor(color);
        s9->setOpacity(opacity);

        auto s9Children = s9->getChildren();
        if (!s9Children) return;
        for (auto* batchNode : CCArrayExt<CCSpriteBatchNode*>(s9Children)) {
            if (!batchNode) continue;
            auto batchChildren = batchNode->getChildren();
            if (!batchChildren) continue;
            for (auto* spr : CCArrayExt<CCSprite*>(batchChildren)) {
                if (spr) {
                    spr->setColor(color);
                    spr->setOpacity(opacity);
                }
            }
        }
    }

    void styleCommentList(GJCommentListLayer* commentList) {
        commentList->setOpacity(0);

        if (auto* listChildren = commentList->getChildren()) {
            for (auto* lc : CCArrayExt<CCNode*>(listChildren)) {
                if (!lc) continue;
                auto const id = lc->getID();
                if (id == "left-border" || id == "right-border" ||
                    id == "top-border" || id == "bottom-border") {
                    lc->setVisible(false);
                }
            }
        }

        paimon::commentbg::hideCommentCellBgs(commentList);
    }

    void resolveStyleTargets(CCNode* root) {
        auto f = m_fields.self();
        f->m_commentListCached = nullptr;
        f->m_iconBackgroundCached = nullptr;
        f->m_iconBackgroundBorderCached = nullptr;
        f->m_specialBorderCached = nullptr;

        auto walk = [&](auto const& self, CCNode* parent) -> void {
            auto* children = parent->getChildren();
            if (!children) return;
            for (auto* child : CCArrayExt<CCNode*>(children)) {
                if (!child) continue;

                if (auto* commentList = typeinfo_cast<GJCommentListLayer*>(child)) {
                    f->m_commentListCached = commentList;
                    continue;
                }

                auto const id = child->getID();
                if (id == "icon-background") {
                    f->m_iconBackgroundCached = child;
                } else if (id == "icon-background-border") {
                    f->m_iconBackgroundBorderCached = child;
                } else if (id == "alphalaneous.happy_textures/special-border") {
                    f->m_specialBorderCached = child;
                }

                self(self, child);
            }
        };

        walk(walk, root);
        f->m_styleTargetsResolved = true;
    }

    void styleProfileInternalBgs(CCNode* root) {
        if (!root) return;
        auto f = m_fields.self();

        auto* commentList = f->m_commentListCached.data();
        if (!f->m_styleTargetsResolved || !commentList ||
            !commentList->getParent() || !commentList->hasAncestor(root)) {
            resolveStyleTargets(root);
            commentList = f->m_commentListCached.data();
        }

        if (auto* iconBg = f->m_iconBackgroundCached.data()) {
            iconBg->setVisible(false);
        }
        if (auto* iconBorder = f->m_iconBackgroundBorderCached.data()) {
            iconBorder->setVisible(false);
        }
        if (auto* border = f->m_specialBorderCached.data()) {
            border->setVisible(false);
        }
        // Fallback if a texture pack / GD version draws an unnamed Scale9 border around player-menu.
        if (auto* playerMenu = root->getChildByID("player-menu")) {
            auto pBox = playerMenu->boundingBox();
            if (auto* kids = root->getChildren()) {
                for (auto* ch : CCArrayExt<CCNode*>(kids)) {
                    if (!ch || ch == playerMenu) continue;
                    auto cid = ch->getID();
                    if (cid == "background" || cid.view().find("paimon-") != std::string_view::npos) continue;
                    if (!typeinfo_cast<CCScale9Sprite*>(ch)) continue;
                    auto b = ch->boundingBox();
                    if (b.size.width > 180.f && b.size.width < 410.f &&
                        b.size.height > 20.f && b.size.height < 80.f &&
                        std::abs(b.getMidY() - pBox.getMidY()) < 22.f) {
                        ch->setVisible(false);
                    }
                }
            }
        }
        if (commentList) {
            styleCommentList(commentList);
        }
    }

    void invalidateStyleTargets() {
        m_fields->m_styleTargetsResolved = false;
    }

    bool isFlozWerProfile(int extraAccountID = 0) const {
        if (extraAccountID == paimon::achievements::kCreatorAccountID) return true;
        if (this->m_accountID == paimon::achievements::kCreatorAccountID) return true;
        return this->m_score && this->m_score->m_accountID == paimon::achievements::kCreatorAccountID;
    }

    $override
    void onFollow(CCObject* sender) {
        ProfilePage::onFollow(sender);
        if (isFlozWerProfile() &&
            paimon::achievements::AchievementService::get().isFollowingCreatorLocally()) {
            int const uid = (this->m_score && this->m_score->m_userID > 0)
                ? this->m_score->m_userID
                : paimon::achievements::kCreatorUserID;
            paimon::achievements::AchievementService::get().onCreatorFollowed("profile_follow", uid);
        }
    }

    $override
    void followUserFinished(int accountID, bool followed) {
        ProfilePage::followUserFinished(accountID, followed);
        if (followed && isFlozWerProfile(accountID)) {
            int const uid = (this->m_score && this->m_score->m_userID > 0)
                ? this->m_score->m_userID
                : paimon::achievements::kCreatorUserID;
            paimon::achievements::AchievementService::get().onCreatorFollowed("profile_follow", uid);
        }
    }

    $override
    void getUserInfoFinished(GJUserScore* score) {
        ProfilePage::getUserInfoFinished(score);

        invalidateStyleTargets();
        refreshProfileBackdropAfterVanillaLayout();

        if (m_fields->m_hasProfileBackdrop) {
            if (auto* layer = this->m_mainLayer) styleProfileInternalBgs(layer);
        }

        if (this->m_accountID > 0 && !shouldBlockServerBackdropOverride(this->m_accountID)) {
            auto cachedCfg = ProfileThumbs::get().getProfileConfig(this->m_accountID);
            if (cachedCfg.hasConfig && cachedCfg.backgroundType == "icon-gradient") {
                cocos2d::ccColor3B liveA, liveB;
                if (getLiveProfileColors(liveA, liveB)) {
                    this->displayProfileBgGradient(
                        liveA, liveB,
                        cachedCfg.gradientEffect, cachedCfg.gradientSpeed
                    );
                }
            }
        }
    }

    void onProfileReviews(CCObject*) {
        if (auto popup = ProfileReviewsPopup::create(this->m_accountID)) {
            popup->show();
        }
    }

    void onProfileInfo(CCObject*) {
        if (!this->m_score) {
            PaimonNotify::show(paimon::loc::tx("El perfil aun no cargo", "Profile hasn't loaded yet"), NotificationIcon::Warning);
            return;
        }

        // presence arrives from a separate request; only pass what the page already knows.
        std::string presence;
        if (m_fields->m_statusLoaded) {
            auto const& st = m_fields->m_userStatus;
            bool es = Localization::get().getLanguage() == Localization::Language::SPANISH;
            auto dispState = this->m_ownProfile ? st.selfState : st.state;
            if (st.online || (this->m_ownProfile && dispState != paimon::status::PresenceState::Offline)) {
                presence = paimon::status::stateLabel(dispState, es);
                if (auto act = st.activity.formatLine(es); !act.empty()) {
                    presence += " - " + act;
                } else if (!st.customText.empty()) {
                    presence += " - " + st.customText;
                }
            } else if (st.lastSeen > 0) {
                presence = fmt::format("{} ({})",
                    paimon::status::formatRelativeTime(st.lastSeen, es),
                    paimon::status::formatAbsoluteTime(st.lastSeen));
            }
        } else if (m_fields->m_statusOnline) {
            presence = paimon::loc::tx("En linea", "Online");
        } else if (m_fields->m_statusLastSeen > 0) {
            presence = std::string(paimon::loc::tx("Visto ", "Seen ")) + paimon::status::formatAbsoluteTime(m_fields->m_statusLastSeen);
        }

        if (auto popup = paimon::info::ProfileInfoPopup::create(this->m_score, std::move(presence))) {
            popup->show();
        }
    }

    void onCopyIcons(CCObject*) {
        auto set = m_fields->m_iconSet;
        if (set.accountID <= 0 && set.username.empty()) {
            if (auto* score = this->m_score) set = paimon::iconcopy::snapshot(score);
        }
        if (set.accountID <= 0 && set.username.empty()) {
            PaimonNotify::show("Icons aren't loaded yet", NotificationIcon::Warning);
            return;
        }
        if (auto popup = paimon::iconcopy::CopyIconsPopup::create(set)) {
            popup->show();
        }
    }

    void onFavCreator(CCObject* sender) {
        auto* item = typeinfo_cast<CCMenuItemSpriteExtra*>(sender);
        if (!item) return;
        int creatorID = item->getTag();
        if (creatorID <= 0) return;

        auto& tracker = paimon::foryou::TasteProfile::get();
        if (tracker.isCreatorFavorited(creatorID)) {
            tracker.onUnfavoriteCreator(creatorID);
            if (auto spr = typeinfo_cast<CCSprite*>(item->getNormalImage())) spr->setOpacity(120);
            PaimonNotify::show(
                Localization::get().getString("foryou.fav_creator_removed").c_str(),
                NotificationIcon::Info
            );
        } else {
            tracker.onFavoriteCreator(creatorID);
            if (auto spr = typeinfo_cast<CCSprite*>(item->getNormalImage())) spr->setOpacity(255);
            PaimonNotify::show(
                Localization::get().getString("foryou.fav_creator_added").c_str(),
                NotificationIcon::Success
            );
        }
        tracker.save();
    }

    void onRateProfile(CCObject*) {
        if (this->m_ownProfile) {
            PaimonNotify::show(Localization::get().getString("profile.cant_rate_own").c_str(), NotificationIcon::Warning);
            return;
        }

        std::string targetName = getViewedUsername();
        if (targetName.empty()) targetName = "Unknown";

        if (auto popup = RateProfilePopup::create(this->m_accountID, targetName)) {
            popup->show();
        }
    }

    void cleanPaimonButtons(CCMenu* menu) {
        if (!menu) return;
        // remove relocated copies before rebuilding
        clearIds({
            "profile-reviews-btn"_spr,
            "profile-info-button"_spr,
            "ban-user-button"_spr,
            "thumbs-gear-button"_spr,
            "add-moderator-button"_spr,
        });
        while (auto* btn = menu->getChildByID("fav-creator-btn"_spr)) {
            btn->removeFromParent();
        }
        m_fields->m_gearBtn = nullptr;
        m_fields->m_banBtn = nullptr;
        m_fields->m_addModBtn = nullptr;
    }

    void cleanPaimonSocialsButtons(CCMenu* menu) {
        if (!menu) return;
        clearIds({
            "profile-settings-button"_spr,
            "profile-music-button"_spr,
            "add-profileimg-button"_spr,
            "profile-music-pause-button"_spr,
            "creator-notify-button"_spr,
            "copy-icons-button"_spr,
        });
        m_fields->m_musicPauseBtn = nullptr;
        m_fields->m_creatorNotifyBtn = nullptr;
    }

    CCPoint getPopupCenter() {
        if (!this->m_mainLayer) {
            auto* dir = CCDirector::get();
            if (!dir) return {240.f, 160.f};
            return dir->getWinSize() / 2;
        }
        auto geo = paimon::compat::InfoLayerLocator::findPopupGeometry(this->m_mainLayer);
        if (geo.found) return geo.center;
        return this->m_mainLayer->getContentSize() / 2;
    }

    CCSize getPopupSize() {
        if (!this->m_mainLayer) return {440.f, 290.f};
        auto geo = paimon::compat::InfoLayerLocator::findPopupGeometry(this->m_mainLayer);
        if (geo.found) return geo.size;
        return {440.f, 290.f};
    }

    $override
    void loadPageFromUserInfo(GJUserScore* score) {
        if (this->m_ownProfile && score) {
            paimon::profiles::applyLiveOwnProfileStats(score);
        }

        ProfilePage::loadPageFromUserInfo(score);

        if (isFlozWerProfile() &&
            paimon::achievements::AchievementService::get().isFollowingCreatorLocally()) {
            int const uid = (score && score->m_userID > 0)
                ? score->m_userID
                : paimon::achievements::kCreatorUserID;
            paimon::achievements::AchievementService::get().onCreatorFollowed("existing_follow", uid);
        }

        paimon::profiles::ensureNativeButtonIDs(
            this->m_mainLayer, this->m_buttonMenu,
            this->m_leftArrow, this->m_rightArrow, this->m_followBtn);

        invalidateStyleTargets();

        if (score) m_fields->m_iconSet = paimon::iconcopy::snapshot(score);

        if (this->m_ownProfile && score && this->m_mainLayer) {
            paimon::profiles::refreshVanillaStatsLabels(this->m_mainLayer, score);
        }

        if (this->m_mainLayer) {
            int gAccountID = score ? score->m_accountID : this->m_accountID;
            paimon::globalicon::renderProfileCube(this->m_mainLayer, gAccountID);
        }

        refreshProfileBackdropAfterVanillaLayout();

        if (!paimon::emotes::EmoteService::get().isLoaded() &&
            !paimon::emotes::EmoteService::get().isFetching()) {
            paimon::emotes::EmoteService::get().loadCatalogFromDisk();
            if (!paimon::emotes::EmoteService::get().isLoaded()) {
                paimon::emotes::EmoteService::get().fetchAllEmotes();
            }
        }

        if (m_fields->m_hasProfileBackdrop) {
            if (auto* layer = this->m_mainLayer) styleProfileInternalBgs(layer);
        }

        if (!this->m_mainLayer) return;

        auto popCenter = getPopupCenter();
        auto popSize = getPopupSize();

        auto leftMenuNode = this->m_mainLayer->getChildByID("left-menu");
        CCMenu* menu = leftMenuNode ? typeinfo_cast<CCMenu*>(leftMenuNode) : nullptr;

        if (!menu) {
            menu = CCMenu::create();
            menu->setID("left-menu");
            menu->setZOrder(10);
            this->m_mainLayer->addChild(menu);

            float menuX = popCenter.x - popSize.width / 2 + 18.f;
            float menuY = popCenter.y;
            menu->setPosition({menuX, menuY});
            menu->setContentSize({40.f, popSize.height * 0.75f});
            menu->setAnchorPoint({0.5f, 0.5f});
            menu->ignoreAnchorPointForPosition(false);

            menu->setLayout(
                ColumnLayout::create()
                    ->setGap(8.f)
                    ->setAxisAlignment(AxisAlignment::Center)
                    ->setAxisReverse(false)
                    ->setCrossAxisAlignment(AxisAlignment::Center)
            );
        }

        cleanPaimonButtons(menu);

        while (auto* btn = this->getChildByIDRecursive("paimon-thumb-count-btn"_spr)) {
            btn->removeFromParent();
        }

        ensureReviewsButton(menu);
        ensureInfoButton(menu);

        if (!this->m_ownProfile && paimonProfilesEnabled()) {
            if (auto bottomMenu = this->m_mainLayer->getChildByIDRecursive("bottom-menu")) {
                if (!this->getChildByIDRecursive("rate-profile-btn"_spr)) {
                    // vanilla create crashes on missing sprites
                    auto bg = paimon::SpriteHelper::safeCreateScale9("GJ_button_04.png");
                    if (!bg) bg = paimon::SpriteHelper::safeCreateScale9("GJ_button_01.png");
                    if (bg) {
                    bg->setContentSize({26.f, 26.f});

                    auto starIcon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_starsIcon_001.png");
                    if (!starIcon) starIcon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_bigStar_001.png");
                    if (starIcon) {
                        scaleToFit(starIcon, 15.f);
                        starIcon->setPosition({13.f, 13.f});
                        bg->addChild(starIcon);
                    }

                    auto starBtn = CCMenuItemSpriteExtra::create(bg, this, menu_selector(PaimonProfilePage::onRateProfile));
                    starBtn->setID("rate-profile-btn"_spr);

                    auto* btmMenu = typeinfo_cast<CCMenu*>(bottomMenu);
                    if (btmMenu) {
                        btmMenu->addChild(starBtn);
                        if (paimon::settings::profiles::redesignEnabled()) {
                            btmMenu->updateLayout();
                        } else {
                            paimon::profiles::normalizeVanillaBottomMenu(this->m_mainLayer, popSize);
                        }
                    }
                    }
                }
            }
        }

        refreshBanButtonVisibility();

        if (this->m_ownProfile) {
            if (m_fields->m_isApprovedMod || m_fields->m_isAdmin) {
                ensureGearButton(menu);
            }
            if (m_fields->m_isAdmin) {
                ensureAddModeratorButton(menu);
            }
        }

        if (paimon::settings::profiles::redesignEnabled()) {
            menu->updateLayout();
        } else {
            paimon::profiles::normalizeVanillaLeftMenu(this->m_mainLayer, popSize);
        }

        auto* socialsMenu = getSocialsMenu();
        if (!socialsMenu) {
            auto newSocialsMenu = CCMenu::create();
            newSocialsMenu->setID("socials-menu");
            newSocialsMenu->setZOrder(10);
            this->m_mainLayer->addChild(newSocialsMenu);
            socialsMenu = newSocialsMenu;

            float socialsX = popCenter.x + popSize.width / 2 - 18.f;
            float socialsY = popCenter.y;
            socialsMenu->setPosition({socialsX, socialsY});
            socialsMenu->setContentSize({40.f, popSize.height * 0.7f});
            socialsMenu->setAnchorPoint({0.5f, 0.5f});
            socialsMenu->ignoreAnchorPointForPosition(false);

            socialsMenu->setLayout(
                ColumnLayout::create()
                    ->setGap(8.f)
                    ->setAxisAlignment(AxisAlignment::Center)
                    ->setAxisReverse(false)
                    ->setCrossAxisAlignment(AxisAlignment::Center)
                    ->ignoreInvisibleChildren(true)
            );
        }

        cleanPaimonSocialsButtons(socialsMenu);

        if (this->m_ownProfile) {
            auto settingsSpr = paimon::SpriteHelper::safeCreateWithFrameName("accountBtn_settings_001.png");
            if (!settingsSpr) settingsSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_optionsBtn_001.png");
            if (!settingsSpr) settingsSpr = CCSprite::create();
            scaleToFit(settingsSpr, 24.f);
            auto settingsBtn = CCMenuItemSpriteExtra::create(settingsSpr, this, menu_selector(PaimonProfilePage::onOpenProfileSettings));
            settingsBtn->setID("profile-settings-button"_spr);
            socialsMenu->addChild(settingsBtn);
        }

        {
            // 2.2091 renombro el boton de musica del perfil: el frame viejo
            // (GJ_fxOnBtn_001.png) ya no existe y Geode genera un sprite de
            // reserva por cada intento. Se prueba el nombre nuevo primero.
            auto pauseSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_audioOnBtn_001.png");
            if (!pauseSpr) pauseSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_fxOnBtn_001.png");
            if (!pauseSpr) pauseSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_pauseBtn_001.png");
            if (!pauseSpr) pauseSpr = cocos2d::CCSprite::create();
            scaleToFit(pauseSpr, 22.f);
            auto pauseBtn = CCMenuItemSpriteExtra::create(pauseSpr, this, menu_selector(PaimonProfilePage::onToggleProfileMusic));
            pauseBtn->setID("profile-music-pause-button"_spr);
            pauseBtn->setVisible(false);
            socialsMenu->addChild(pauseBtn);
            m_fields->m_musicPauseBtn = pauseBtn;
        }

        if (score && this->m_accountID > 0) {
            m_fields->m_profileUsername = std::string(score->m_userName);
            m_fields->m_gdTwitchURL = std::string(score->m_twitchURL);
            m_fields->m_gdYoutubeURL = std::string(score->m_youtubeURL);

            auto* notifySpr = buildCreatorNotifyIcon(false, false, true);
            if (notifySpr) {
                scaleToFit(notifySpr, 24.f);
                auto notifyBtn = CCMenuItemSpriteExtra::create(
                    notifySpr, this, menu_selector(PaimonProfilePage::onCreatorNotify)
                );
                notifyBtn->setID("creator-notify-button"_spr);
                socialsMenu->addChild(notifyBtn);
                m_fields->m_creatorNotifyBtn = notifyBtn;
                refreshCreatorNotifyButtonState(false);
            }
        }

        if (paimon::iconcopy::enabled()) {
            CCNode* copySpr = nullptr;
            if (auto* face = paimon::iconcopy::makePreview(m_fields->m_iconSet, IconType::Cube, 26.f)) {
                auto* circle = CircleButtonSprite::create(
                    face, CircleBaseColor::Cyan, CircleBaseSize::Medium);
                if (circle) circle->setTopRelativeScale(0.95f);
                copySpr = circle;
            }
            if (!copySpr) copySpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_duplicateBtn_001.png");
            if (copySpr) {
                scaleToFit(copySpr, 24.f);
                auto copyBtn = CCMenuItemSpriteExtra::create(copySpr, this, menu_selector(PaimonProfilePage::onCopyIcons));
                copyBtn->setID("copy-icons-button"_spr);
                socialsMenu->addChild(copyBtn);
            }
        }

        if (paimon::settings::profiles::redesignEnabled()) {
            socialsMenu->updateLayout();
        } else {
            paimon::profiles::normalizeVanillaSocialsMenu(this->m_mainLayer, popSize);
            if (score && this->m_accountID > 0) {
                paimon::collabs::attachVanillaProfileCollabStat(
                    this->m_mainLayer, this->m_accountID, std::string(score->m_userName), popSize);
                paimon::achievements::attachVanillaProfileAchievementStat(
                    this->m_mainLayer, this->m_accountID, std::string(score->m_userName),
                    this->m_ownProfile, popSize);
            } else {
                paimon::profiles::normalizeVanillaStatsMenu(this->m_mainLayer, popSize);
            }
            paimon::profiles::normalizeVanillaUsernameMenu(this->m_mainLayer, popSize);
        }

        if (score && this->m_accountID > 0) {
            int collabAccID = this->m_accountID;
            std::string const achUser = std::string(score->m_userName);
            bool const achOwn = this->m_ownProfile;
            Ref<PaimonProfilePage> collabSelf = this;
            paimon::collabs::CollabCreditsService::get().fetchUserSummary(
                collabAccID,
                [collabSelf, collabAccID](bool ok, paimon::collabs::UserCollabSummary const& summary, std::string const&) {
                    if (!ok || paimon::isRuntimeShuttingDown()) return;
                    if (!collabSelf || !collabSelf->getParent() || !collabSelf->m_mainLayer) return;
                    if (collabSelf->m_accountID != collabAccID) return;
                    paimon::collabs::updateProfileCollabPointsStat(collabSelf->m_mainLayer, summary.collabPoints);
                },
                false
            );

            int initUnlocked = 0;
            int initTotal = 0;
            if (auto cachedAch = paimon::achievements::AchievementService::get().peekUserSummary(collabAccID)) {
                initUnlocked = cachedAch->unlockedCount;
                initTotal = cachedAch->totalCount;
            }
            paimon::achievements::registerAchievementsInIdentity(
                this->m_mainLayer, collabAccID, achUser, achOwn, initUnlocked, initTotal);

            paimon::achievements::AchievementService::get().fetchUserSummary(
                collabAccID,
                [collabSelf, collabAccID, achUser, achOwn](
                    bool ok,
                    paimon::achievements::UserAchievementsSummary const& summary,
                    std::string const&
                ) {
                    if (!ok || paimon::isRuntimeShuttingDown()) return;
                    if (!collabSelf || !collabSelf->getParent() || !collabSelf->m_mainLayer) return;
                    if (collabSelf->m_accountID != collabAccID) return;
                    paimon::achievements::updateProfileAchievementStat(
                        collabSelf->m_mainLayer, summary.unlockedCount, summary.totalCount);
                    paimon::achievements::registerAchievementsInIdentity(
                        collabSelf->m_mainLayer, collabAccID, achUser, achOwn,
                        summary.unlockedCount, summary.totalCount);
                },
                false
            );
        }

        if (auto* store = paimon::profiles::IdentityStore::get(this->m_mainLayer)) {
            store->remove("custom-badge");
            store->remove("thumbnails");
        }
        registerGlobalRankInIdentity(score);
        if (score && this->m_accountID > 0) {
            if (auto cached = cachedThumbStats(this->m_accountID)) {
                registerThumbnailsInIdentity(ThumbnailCountState::Ready, cached->uploadCount, cached->creatorRank);
            } else {
                registerThumbnailsInIdentity(ThumbnailCountState::Loading, 0, 0);
            }
        }

        if (auto* usernameMenu = getUsernameMenu()) {
            while (auto* old = usernameMenu->getChildByID("paimon-custom-badge"_spr))
                old->removeFromParent();
            while (auto* old = usernameMenu->getChildByID("paimon-user-status-dot"_spr))
                old->removeFromParent();
        }
        attachVanillaUsernameIdentityButton();

        if (this->m_accountID > 0) {
            ensureUserStatusDot();
            fetchAndShowUserStatus(this->m_accountID);
        }

        if (score) {
            std::string badgeUsername = score->m_userName;

            bool isMod = false;
            bool isAdmin = false;
            if (auto cached = paimon::roles::RoleService::get().lookup(badgeUsername)) {
                if (cached->any()) this->addRoleBadgesToProfile(*cached);
            } else if (moderatorCacheGet(badgeUsername, isMod, isAdmin)) {
                if (isMod || isAdmin) {
                    paimon::roles::UserRoles roles;
                    roles.admin = isAdmin;
                    roles.mod = isMod || isAdmin;
                    this->addRoleBadgesToProfile(roles);
                }
            }

            {
                Ref<PaimonProfilePage> rbSelf = this;
                std::string capturedUser = badgeUsername;
                int viewedForBadges = this->m_accountID;
                paimon::roles::RoleService::get().fetch(badgeUsername,
                    [rbSelf, capturedUser, viewedForBadges](paimon::roles::UserRoles roles) {
                        if (!roles.any()) return;
                        if (!rbSelf || !rbSelf->getParent()) return;
                        if (rbSelf->m_accountID != viewedForBadges) return;
                        rbSelf->addRoleBadgesToProfile(roles);
                    });
            }

            int viewedAccountID = this->m_accountID;
            Ref<PaimonProfilePage> bundleSelf = this;

            HttpClient::get().downloadProfileBundle(viewedAccountID, badgeUsername,
                [bundleSelf, viewedAccountID, badgeUsername](bool success, std::string const& response) {
                    auto queueBundleFallback = [bundleSelf, viewedAccountID]() {
                        Loader::get()->queueInMainThread([bundleSelf, viewedAccountID]() {
                            if (paimon::isRuntimeShuttingDown()) return;
                            if (!bundleSelf || !bundleSelf->getParent()) return;
                            if (bundleSelf->m_accountID != viewedAccountID) return;
                            if (!cachedThumbStats(viewedAccountID)) {
                                bundleSelf->registerThumbnailsInIdentity(ThumbnailCountState::Unavailable, 0, 0);
                            }
                            bundleSelf->checkAndPlayProfileMusic(viewedAccountID, std::nullopt, false, true);
                        });
                    };

                    if (!success || response.empty()) {
                        queueBundleFallback();
                        return;
                    }
                    auto parsed = matjson::parse(response);
                    if (!parsed.isOk() || !parsed.unwrap().isObject()) {
                        queueBundleFallback();
                        return;
                    }
                    auto const& json = parsed.unwrap();

                    bool isMod = json["isModerator"].asBool().unwrapOr(false);
                    std::string role = json["role"].asString().unwrapOr("");
                    bool isAdmin = (role == "admin");
                    bool isDev = json["isDev"].asBool().unwrapOr(false);
                    bool isVip = json["isVip"].asBool().unwrapOr(false);
                    bool isHelper = json["isHelper"].asBool().unwrapOr(false);
                    bool isIdea = json["isIdea"].asBool().unwrapOr(false);

                    moderatorCacheInsert(badgeUsername, isMod, isAdmin);
                    ModerationService::get().updateUserStatusCache(badgeUsername, isMod, isAdmin);
                    {
                        paimon::roles::UserRoles cacheRoles;
                        cacheRoles.admin = isAdmin;
                        cacheRoles.mod = isMod || isAdmin;
                        cacheRoles.dev = isDev;
                        cacheRoles.vip = isVip;
                        cacheRoles.helper = isHelper;
                        cacheRoles.idea = isIdea;
                        paimon::roles::RoleService::get().update(badgeUsername, cacheRoles);
                    }

                    std::string emoteName;
                    if (json.contains("badge") && json["badge"].isObject() && json["badge"].contains("emote")) {
                        emoteName = json["badge"]["emote"].asString().unwrapOr("");
                    }
                    CustomBadgeService::get().updateCacheFromBundle(viewedAccountID, emoteName);

                    bool hasStats = json.contains("stats") && json["stats"].isObject();
                    int uploadCount = 0;
                    int creatorRank = 0;
                    if (hasStats) {
                        uploadCount = std::max(0, paimon::json::integerOr<int>(json["stats"]["uploadCount"]));
                        creatorRank = std::max(0, paimon::json::integerOr<int>(json["stats"]["rank"]));
                        storeThumbStats(viewedAccountID, uploadCount, creatorRank);
                    }

                    if (json.contains("config") && json["config"].isObject()) {
                        auto pcfg = paimon::profiles::parseConfig(json["config"]);
                        Loader::get()->queueInMainThread([viewedAccountID, pcfg]() {
                            if (paimon::isRuntimeShuttingDown()) return;
                            ProfileThumbs::get().cacheProfileConfig(viewedAccountID, pcfg);
                        });
                    }

                    // edge-cached bundle can lag after a music change; use the authoritative endpoint.
                    bool isOwnProfileMusic = false;
                    if (auto* am = GJAccountManager::get()) {
                        isOwnProfileMusic = (am->m_accountID == viewedAccountID);
                    }

                    std::optional<ProfileMusicManager::ProfileMusicConfig> bundleMusicConfig;
                    bool hasBundleMusicConfig = json.contains("music");
                    if (hasBundleMusicConfig && json["music"].isObject()) {
                        auto musicCfg = ProfileMusicManager::parseConfig(json["music"]);
                        if (!isOwnProfileMusic) {
                            ProfileMusicManager::get().injectBundleConfig(viewedAccountID, musicCfg);
                            bundleMusicConfig = musicCfg;
                        }
                    }

                    Loader::get()->queueInMainThread([bundleSelf, viewedAccountID, isMod, isAdmin, isDev, isVip, isHelper, isIdea, emoteName, hasStats, uploadCount, creatorRank, bundleMusicConfig, hasBundleMusicConfig, isOwnProfileMusic]() {
                        if (paimon::isRuntimeShuttingDown()) return;
                        if (!bundleSelf || !bundleSelf->getParent()) return;
                        if (bundleSelf->m_accountID != viewedAccountID) return;

                        paimon::roles::UserRoles roles;
                        roles.admin = isAdmin;
                        roles.mod = isMod || isAdmin;
                        roles.dev = isDev;
                        roles.vip = isVip;
                        roles.helper = isHelper;
                        roles.idea = isIdea;
                        if (roles.any()) {
                            bundleSelf->addRoleBadgesToProfile(roles);
                        }

                        if (!emoteName.empty()) {
                            bundleSelf->addCustomBadgeToProfile(emoteName);
                        }

                        if (hasStats) {
                            bundleSelf->registerThumbnailsInIdentity(ThumbnailCountState::Ready, uploadCount, creatorRank);
                        } else if (!cachedThumbStats(viewedAccountID)) {
                            bundleSelf->registerThumbnailsInIdentity(ThumbnailCountState::Unavailable, 0, 0);
                        }

                        if (isOwnProfileMusic) {
                            bundleSelf->checkAndPlayProfileMusic(viewedAccountID, std::nullopt, false, true);
                        } else {
                            bundleSelf->checkAndPlayProfileMusic(viewedAccountID, bundleMusicConfig, hasBundleMusicConfig, !hasBundleMusicConfig);
                        }
                    });
                });
        }
    }

    void displayProfileImg(int, CCTexture2D* tex) {
        if (!tex) return;

        auto texSize = tex->getContentSize();
        if (texSize.width <= 0.f || texSize.height <= 0.f) return;

        auto f = m_fields.self();
        if (f->m_profileImgClip) { f->m_profileImgClip->removeFromParent(); f->m_profileImgClip = nullptr; }

        auto layer = this->m_mainLayer;
        if (!layer) return;

        auto layout = getProfileBackdropLayout();
        CCSize imgArea = layout.imgArea;
        CCPoint popupCenter = layout.popupCenter;

        auto clip = makeProfileBackdropClip(imgArea, popupCenter, /*rounded=*/true);

        auto imgSprite = CCSprite::createWithTexture(tex);
        if (!imgSprite) return;

        float scaleX = imgArea.width / imgSprite->getContentWidth();
        float scaleY = imgArea.height / imgSprite->getContentHeight();
        imgSprite->setScale(std::max(scaleX, scaleY));
        imgSprite->setAnchorPoint(ccp(0.5f, 0.5f));
        imgSprite->setPosition(ccp(imgArea.width * 0.5f, imgArea.height * 0.5f));
        clip->addChild(imgSprite);

        mountProfileBackdropClip(clip, imgArea, layer, ProfileBackdropKind::Media);
    }

    void tickStyleBgs(float) {
        if (!this->getParent()) return;
        if (!m_fields->m_hasProfileBackdrop) return;
        if (auto* layer = this->m_mainLayer) {
            styleProfileInternalBgs(layer);
        }
    }

    void refreshProfileBackdropTick(float) {
        this->unschedule(schedule_selector(PaimonProfilePage::refreshProfileBackdropTick));
        refreshProfileBackdropAfterVanillaLayout();
    }

    $override
    bool init(int accountID, bool ownProfile) {
        if (!ProfilePage::init(accountID, ownProfile)) return false;
        this->addOnEnterTransitionDidFinishCallback([this] {
            this->handleEnterTransitionDidFinish();
            return true;
        });
        this->addOnExitCallback([this] {
            this->handleExit();
            return true;
        });


            m_fields->m_isApprovedMod = false;
            m_fields->m_isAdmin = false;
            PaimonDebug::log("[ProfilePage] Inicializando perfil - status moderador: false");

            bool wasVerified = paimon::modauth::isVerified();
            bool wasAdmin = paimon::modauth::isVerified(true);
            if (wasVerified) {
                m_fields->m_isApprovedMod = true;
                m_fields->m_isAdmin = wasAdmin;
            }

            if (ownProfile) {
                auto gm = GameManager::get();
                auto am = GJAccountManager::get();
                if (gm && !gm->m_playerName.empty() && am && am->m_accountID > 0) {
                    std::string username = gm->m_playerName;
                    int selfAccountID = am->m_accountID;
                    Ref<ProfilePage> self = this;
                    ThumbnailAPI::get().checkModeratorAccount(username, selfAccountID, [self](bool isApproved, bool isAdmin) {
                        Loader::get()->queueInMainThread([self, isApproved, isAdmin]() {
                            if (paimon::isRuntimeShuttingDown()) return;
                            if (!self->getParent()) return;
                            auto* page = static_cast<PaimonProfilePage*>(self.data());
                            if (!page) return;
                            bool effectiveMod = isApproved || isAdmin;
                            page->m_fields->m_isApprovedMod = effectiveMod;
                            page->m_fields->m_isAdmin = isAdmin;

                            page->refreshBanButtonVisibility();

                            if (auto* leftMenu = page->getLeftMenu()) {
                                if (effectiveMod) {
                                    page->ensureGearButton(leftMenu);
                                }
                                if (isAdmin) {
                                    page->ensureAddModeratorButton(leftMenu);
                                }
                                if (paimon::settings::profiles::redesignEnabled()) {
                                    leftMenu->updateLayout();
                                } else {
                                    paimon::profiles::normalizeVanillaLeftMenu(page->m_mainLayer, page->getPopupSize());
                                }
                            }
                        });
                    });
                }
            }

            m_fields->m_menuMusicPaused = true;

            checkAndPlayProfileMusic(accountID, std::nullopt, false, false);

            addOrUpdateProfileImgOnPage(accountID, ownProfile);

            this->schedule(schedule_selector(PaimonProfilePage::refreshProfileBackdropTick), 0.12f);

            this->schedule(schedule_selector(PaimonProfilePage::verifyButtonIntegrity), 0.5f);

            this->scheduleOnce(
                schedule_selector(PaimonProfilePage::hideHintLabels), 0.f
            );

            if (!ownProfile && accountID > 0 && paimonProfilesEnabled()) {
                paimon::forum::ForumApi::get().recordProfileView(accountID, [](paimon::forum::Result<bool>) {
                });
            }

        return true;
    }

    void onOpenAddModerator(CCObject*) {
        if (auto* popup = AddModeratorPopup::create(nullptr)) popup->show();
    }

    void onOpenThumbsCenter(CCObject*) {
        paimon::modauth::showPanel();
    }

    void onAddProfileImg(CCObject*) {
        if (!this->m_ownProfile) {
            PaimonNotify::show(
                Localization::get().getString("profile.cant_edit_other").c_str(),
                NotificationIcon::Warning
            );
            return;
        }

        auto* picker = ProfileBgPickerPopup::create(this->m_accountID);
        if (!picker) {
            runProfileBgMediaPicker();
            return;
        }

        WeakRef<PaimonProfilePage> self = this;
        picker->setOnPickMedia([self]() {
            if (auto page = self.lock()) page->runProfileBgMediaPicker();
        });
        picker->setOnPickGradient([self]() {
            if (auto page = self.lock()) page->openProfileBgGradientChooser();
        });
        picker->setOnPickVideoAudio([self]() {
            if (auto page = self.lock()) page->applyProfileBgVideoAudio();
        });
        picker->setOnPickReset([self]() {
            if (auto page = self.lock()) page->confirmProfileBgReset();
        });
        picker->show();
    }

    void openProfileBgGradientChooser() {
        int accountID = this->m_accountID;
        WeakRef<PaimonProfilePage> self = this;

        auto cached = ProfileThumbs::get().getProfileConfig(accountID);
        std::string initialEffect = paimon::profilebg::normalizeEffect(cached.gradientEffect);
        float initialSpeed = paimon::profilebg::normalizeSpeed(cached.gradientSpeed);

        auto* popup = ProfileBgGradientPopup::create(
            accountID, initialEffect, initialSpeed,
            [self](std::string const& effect, float speed) {
                if (auto page = self.lock()) {
                    page->applyProfileBgIconGradient(effect, speed);
                }
            }
        );
        if (popup) popup->show();
    }

    void runProfileBgMediaPicker() {
        WeakRef<PaimonProfilePage> self = this;
        pt::pickMedia([self](geode::Result<std::optional<std::filesystem::path>> result) {
            auto page = self.lock();
            if (!page) return;
            auto pathOpt = std::move(result).unwrapOr(std::nullopt);
            if (!pathOpt || pathOpt->empty()) {
                PaimonNotify::show(Localization::get().getString("profile.no_image_selected").c_str(), NotificationIcon::Warning);
                return;
            }
            page->processProfileImg(std::move(*pathOpt));
        });
    }

    void applyProfileBgIconGradient(std::string const& effect = "none", float speed = 1.0f) {
        if (!this->m_ownProfile) {
            PaimonNotify::show(
                Localization::get().getString("profile.cant_edit_other").c_str(),
                NotificationIcon::Warning
            );
            return;
        }

        std::string normalizedEffect = paimon::profilebg::normalizeEffect(effect);
        float normalizedSpeed = paimon::profilebg::normalizeSpeed(speed);

        int accountID = this->m_accountID;

        auto loading = PaimonLoadingOverlay::create(
            Localization::get().getString("profilebg.gradient.uploading").c_str(),
            30.f
        );
        Ref<PaimonLoadingOverlay> loadingRef = loading;
        if (loading) loading->show(this, 100);

        WeakRef<PaimonProfilePage> self = this;
        ThumbnailAPI::get().downloadProfileConfig(accountID,
            [self, accountID, normalizedEffect, normalizedSpeed, loadingRef]
            (bool, ProfileConfig const& existing) {
                ProfileConfig cfg = existing;
                cfg.hasConfig       = true;
                cfg.backgroundType  = "icon-gradient";
                cfg.useGradient     = true;
                cfg.gradientEffect  = normalizedEffect;
                cfg.gradientSpeed   = normalizedSpeed;

                ThumbnailAPI::get().uploadProfileConfig(accountID, cfg,
                    [self, accountID, cfg, loadingRef](bool success, std::string const& msg) {
                        if (loadingRef) loadingRef->dismiss();
                        if (!success) {
                            PaimonNotify::show(
                                fmt::format("{}: {}",
                                    Localization::get().getString("profilebg.gradient.failed"),
                                    msg
                                ).c_str(),
                                NotificationIcon::Error
                            );
                            return;
                        }

                        ProfileThumbs::get().cacheProfileConfig(accountID, cfg);

                        PaimonNotify::show(
                            Localization::get().getString("profilebg.gradient.applied").c_str(),
                            NotificationIcon::Success
                        );

                        if (auto page = self.lock()) {
                            cocos2d::ccColor3B liveA, liveB;
                            if (page->getLiveProfileColors(liveA, liveB)) {
                                page->displayProfileBgGradient(
                                    liveA, liveB,
                                    cfg.gradientEffect, cfg.gradientSpeed
                                );
                            }
                        }
                    });
            });
    }

    void applyProfileBgVideoAudio() {
        if (!this->m_ownProfile) {
            PaimonNotify::show(
                Localization::get().getString("profile.cant_edit_other").c_str(),
                NotificationIcon::Warning
            );
            return;
        }

        int accountID = this->m_accountID;
        WeakRef<PaimonProfilePage> self = this;

        bool hasVideo = false;
        {
            auto videoKey       = fmt::format("profileimg_video_{}", accountID);
            auto legacyVideoKey = fmt::format("profile_video_{}", accountID);
            if (VideoThumbnailSprite::isCached(videoKey) ||
                VideoThumbnailSprite::isCached(legacyVideoKey)) {
                hasVideo = true;
            }
        }
        if (!hasVideo) {
            PaimonNotify::show(
                Localization::get().getString("profilebg.picker.video_audio_no_video").c_str(),
                NotificationIcon::Warning
            );
            return;
        }

        auto loading = PaimonLoadingOverlay::create(
            Localization::get().getString("profilebg.video_audio.applying").c_str(),
            30.f
        );
        Ref<PaimonLoadingOverlay> loadingRef = loading;
        if (loading) loading->show(this, 100);

        ThumbnailAPI::get().downloadProfileConfig(accountID,
            [self, accountID, loadingRef]
            (bool, ProfileConfig const& existing) {
                ProfileConfig cfg   = existing;
                cfg.hasConfig       = true;
                cfg.useVideoAudio   = true;

                ThumbnailAPI::get().uploadProfileConfig(accountID, cfg,
                    [self, accountID, cfg, loadingRef](bool success, std::string const& msg) {
                        auto* accountManager = GJAccountManager::get();
                        std::string username = accountManager ? std::string(accountManager->m_username) : std::string();
                        ProfileMusicManager::get().deleteProfileMusic(accountID, username,
                            [](bool delOk, std::string const&) {
                                if (delOk) {
                                } else {
                                }
                            });
                        ProfileMusicManager::get().invalidateCache(accountID);

                        if (loadingRef) loadingRef->dismiss();
                        if (!success) {
                            PaimonNotify::show(
                                fmt::format("{}: {}",
                                    Localization::get().getString("profilebg.video_audio.failed"),
                                    msg
                                ).c_str(),
                                NotificationIcon::Error
                            );
                            return;
                        }

                        ProfileThumbs::get().cacheProfileConfig(accountID, cfg);

                        PaimonNotify::show(
                            Localization::get().getString("profilebg.video_audio.applied").c_str(),
                            NotificationIcon::Success
                        );
                    });
            });
    }

    void confirmProfileBgReset() {
        if (!this->m_ownProfile) {
            PaimonNotify::show(
                Localization::get().getString("profile.cant_edit_other").c_str(),
                NotificationIcon::Warning
            );
            return;
        }

        int accountID = this->m_accountID;
        WeakRef<PaimonProfilePage> self = this;

        ProfileConfig cfg;
        cfg.hasConfig      = true;
        cfg.backgroundType = "none";
        cfg.useGradient    = false;

        auto loading = PaimonLoadingOverlay::create(
            Localization::get().getString("profilebg.reset.applying").c_str(),
            20.f
        );
        Ref<PaimonLoadingOverlay> loadingRef = loading;
        if (loading) loading->show(this, 100);

        ThumbnailAPI::get().uploadProfileConfig(accountID, cfg,
            [self, accountID, cfg, loadingRef](bool success, std::string const& msg) {
                if (loadingRef) loadingRef->dismiss();
                if (!success) {
                    PaimonNotify::show(
                        fmt::format("{}: {}",
                            Localization::get().getString("profilebg.reset.failed"),
                            msg
                        ).c_str(),
                        NotificationIcon::Error
                    );
                    return;
                }

                ProfileThumbs::get().cacheProfileConfig(accountID, cfg);
                PaimonNotify::show(
                    Localization::get().getString("profilebg.reset.applied").c_str(),
                    NotificationIcon::Success
                );

                if (auto page = self.lock()) {
                    page->clearProfileBgVisual();
                }
            });
    }

    bool getLiveProfileColors(cocos2d::ccColor3B& outA, cocos2d::ccColor3B& outB) {
        auto* gm = GameManager::sharedState();
        if (!gm) return false;

        if (this->m_ownProfile) {
            outA = gm->colorForIdx(gm->getPlayerColor());
            outB = gm->colorForIdx(gm->getPlayerColor2());
            return true;
        }
        if (this->m_score) {
            outA = gm->colorForIdx(this->m_score->m_color1);
            outB = gm->colorForIdx(this->m_score->m_color2);
            return true;
        }
        return false;
    }

    void displayProfileBgGradient(cocos2d::ccColor3B colorA,
                                  cocos2d::ccColor3B colorB,
                                  std::string const& effect = "none",
                                  float speed = 1.0f) {
        clearProfileImgClip();

        auto layer = this->m_mainLayer;
        if (!layer) return;

        auto layout = getProfileBackdropLayout();
        CCSize imgArea = layout.imgArea;
        CCPoint popupCenter = layout.popupCenter;

        auto clip = makeProfileBackdropClip(imgArea, popupCenter, /*rounded=*/true);

        auto* grad = paimon::profilebg::AnimatedGradientLayer::create(colorA, colorB);
        if (grad) {
            grad->setContentSize(imgArea);
            grad->setAnchorPoint({0.5f, 0.5f});
            grad->ignoreAnchorPointForPosition(false);
            grad->setPosition({imgArea.width * 0.5f, imgArea.height * 0.5f});
            clip->addChild(grad);
            grad->setEffect(
                paimon::profilebg::normalizeEffect(effect),
                paimon::profilebg::normalizeSpeed(speed)
            );
        }

        mountProfileBackdropClip(clip, imgArea, layer, ProfileBackdropKind::Gradient);
    }

    void clearProfileBgVisual() {
        clearProfileImgClip();
        auto f = m_fields.self();
        f->m_hasProfileBackdrop = false;
        f->m_backdropKind = ProfileBackdropKind::None;
    }

    // post-read half of processProfileImg for videos; runs on the main thread.
    void finishProfileImgVideo(std::vector<uint8_t> videoData) {
        if (videoData.empty()) {
            PaimonNotify::show(Localization::get().getString("profile.video_open_error").c_str(), NotificationIcon::Error);
            return;
        }

        int accountID = this->m_accountID;
        auto* accountManager = GJAccountManager::get();
        if (!accountManager) {
            PaimonNotify::show("Account manager unavailable", NotificationIcon::Error);
            return;
        }
        std::string username = accountManager->m_username;

        auto videoSpinner = PaimonLoadingOverlay::create("Uploading video...", 30.f);
        videoSpinner->show(this, 100);
        Ref<PaimonLoadingOverlay> loading = videoSpinner;

        Ref<ProfilePage> videoUploadRef = this;

        paimon::showBetaUploadWarningIfNeeded([videoUploadRef, accountID, videoData = std::move(videoData), username, loading]() mutable {
            ThumbnailAPI::get().uploadProfileVideo(accountID, videoData, username, [videoUploadRef, accountID, videoData, loading](bool success, std::string const& msg) {
                if (loading) loading->dismiss();

                if (success) {
                    PaimonNotify::show("Profile video uploaded!", NotificationIcon::Success);
                    saveProfileImgToDisk(accountID, videoData);
                    ProfileImageService::get().rememberProfileImgGifKey(accountID, fmt::format("profileimg_video_{}", accountID));
                    auto* page = static_cast<PaimonProfilePage*>(videoUploadRef.data());
                    if (!page || !page->getParent() || page->m_accountID != accountID) return;
                    page->syncConfigForUploadedMediaBackground(accountID);
                    page->ensureAnimatedProfileImg(accountID);
                } else {
                    PaimonNotify::show("Upload failed: " + msg, NotificationIcon::Error);
                }
            });
        });
    }

    // post-read half of processProfileImg for gifs; runs on the main thread.
    void finishProfileImgGif(std::vector<uint8_t> imgData) {
        if (imgData.empty()) {
            PaimonNotify::show(Localization::get().getString("profile.image_open_error").c_str(), NotificationIcon::Error);
            return;
        }

        int accountID = this->m_accountID;
        auto* accountManager = GJAccountManager::get();
        if (!accountManager) {
            PaimonNotify::show("Account manager unavailable", NotificationIcon::Error);
            return;
        }
        std::string username = accountManager->m_username;

        auto gifSpinner = PaimonLoadingOverlay::create("Uploading...", 30.f);
        gifSpinner->show(this, 100);
        Ref<PaimonLoadingOverlay> loading = gifSpinner;

        Ref<ProfilePage> imgGifSafeRef = this;

        paimon::showBetaUploadWarningIfNeeded([imgGifSafeRef, accountID, imgData = std::move(imgData), username, loading]() mutable {
            ThumbnailAPI::get().uploadProfileImgGIF(accountID, imgData, username, [imgGifSafeRef, accountID, imgData, loading](bool success, std::string const& msg) {
                if (loading) loading->dismiss();

                if (success) {
                    PaimonNotify::show("Profile image uploaded!", NotificationIcon::Success);

                    saveProfileImgToDisk(accountID, imgData);
                    ProfileImageService::get().rememberProfileImgGifKey(accountID, getProfileImgGifCacheKey(accountID));
                    auto* page = static_cast<PaimonProfilePage*>(imgGifSafeRef.data());
                    if (page) page->syncConfigForUploadedMediaBackground(accountID);
                    if (page && page->ensureAnimatedProfileImg(accountID)) {
                        return;
                    }

                    if (paimon::format::isGif(imgData.data(), imgData.size())) {
                        auto gifResult = GIFDecoder::decode(imgData.data(), imgData.size(), 1);
                        if (!gifResult.frames.empty()) {
                            auto& firstFrame = gifResult.frames[0];
                            if (firstFrame.width > 0 && firstFrame.height > 0) {
                                    auto img = ImageLoadHelper::createFromRGBA(
                                        firstFrame.pixels.data(), firstFrame.width, firstFrame.height, false);
                                    if (img.success && img.texture) {
                                        cacheProfileImgTexture(accountID, img.texture);
                                        if (auto* page = static_cast<PaimonProfilePage*>(imgGifSafeRef.data())) {
                                            page->displayProfileImg(accountID, img.texture);
                                        }
                                        img.texture->autorelease();
                                    }
                            }
                        }
                    }
                } else {
                    PaimonNotify::show("Upload failed: " + msg, NotificationIcon::Error);
                }
            });
        });
    }

    void processProfileImg(std::filesystem::path path) {
        std::string ext = geode::utils::string::toLower(
            paimon::paths::toUtf8(path.extension()));
        bool isVideo = (ext == ".mp4" || ext == ".mov" || ext == ".m4v");

        if (isVideo) {
            // up to 50MB: read off the main thread, then finishProfileImgVideo.
            paimon::SafeNodeHandle<PaimonProfilePage> weakSelf(this);
            paimon::ThreadTracker::get().spawn([weakSelf, path] {
                geode::utils::thread::setName("PaimonProfileImgRead");
                auto videoData = ImageLoadHelper::readBinaryFile(path, 50);
                Loader::get()->queueInMainThread(
                    [weakSelf, videoData = std::move(videoData)]() mutable {
                        if (paimon::isRuntimeShuttingDown()) return;
                        auto locked = weakSelf.lock();
                        auto* page = static_cast<PaimonProfilePage*>(locked.data());
                        if (!page) return;
                        page->finishProfileImgVideo(std::move(videoData));
                    });
            });
            return;
        }

        if (ImageLoadHelper::isGIF(path)) {
            // up to 25MB: read off the main thread, then finishProfileImgGif.
            paimon::SafeNodeHandle<PaimonProfilePage> weakSelf(this);
            paimon::ThreadTracker::get().spawn([weakSelf, path] {
                geode::utils::thread::setName("PaimonProfileImgRead");
                auto imgData = ImageLoadHelper::readBinaryFile(path, 25);
                Loader::get()->queueInMainThread(
                    [weakSelf, imgData = std::move(imgData)]() mutable {
                        if (paimon::isRuntimeShuttingDown()) return;
                        auto locked = weakSelf.lock();
                        auto* page = static_cast<PaimonProfilePage*>(locked.data());
                        if (!page) return;
                        page->finishProfileImgGif(std::move(imgData));
                    });
            });
            return;
        }

        auto loaded = ImageLoadHelper::loadStaticImage(path, 25);
        if (!loaded.success) {
            std::string errKey = loaded.error;
            if (errKey == "image_open_error" || errKey == "invalid_image_data" || errKey == "texture_error") {
                PaimonNotify::show(Localization::get().getString("profile." + errKey).c_str(), NotificationIcon::Error);
            } else {
                PaimonNotify::show(errKey.c_str(), NotificationIcon::Error);
            }
            return;
        }

        int accountID = this->m_accountID;
        Ref<ProfilePage> previewCbRef = this;

        auto popup = CapturePreviewPopup::create(
            loaded.texture,
            accountID,
            loaded.buffer,
            loaded.width,
            loaded.height,
            [previewCbRef, accountID](bool ok, int, std::shared_ptr<uint8_t> buf, int w, int h, std::string, std::string) {
                auto* page = static_cast<PaimonProfilePage*>(previewCbRef.data());
                if (!page || !page->getParent()) return;
                if (ok && buf) {
                    std::vector<uint8_t> pngData;
                    if (!ImageConverter::rgbaToPngBuffer(buf.get(), w, h, pngData)) {
                        return;
                    }

                        auto* accountManager = GJAccountManager::get();
                        if (!accountManager) {
                            PaimonNotify::show("Account manager unavailable", NotificationIcon::Error);
                            return;
                        }
                        std::string username = accountManager->m_username;

                        auto pngSpinner = PaimonLoadingOverlay::create("Uploading...", 30.f);
                        pngSpinner->show(page, 100);
                        Ref<PaimonLoadingOverlay> loading = pngSpinner;

                        Ref<ProfilePage> imgUploadRef = previewCbRef;

                        ThumbnailAPI::get().uploadProfileImg(accountID, pngData, username, "image/png", [imgUploadRef, accountID, pngData, loading, buf, w, h](bool success, std::string const& msg) {
                            if (loading) loading->dismiss();

                if (success) {
                    bool isPending = (msg.find("pending") != std::string::npos || msg.find("verification") != std::string::npos);

                                if (isPending) {
                                    PaimonNotify::show("Image submitted! Pending moderator verification.", NotificationIcon::Warning);
                                } else {
                                    PaimonNotify::show("Profile image uploaded!", NotificationIcon::Success);
                                }

                    saveProfileImgToDisk(accountID, pngData);
                    ProfileImageService::get().clearProfileImgGifKey(accountID);
                    if (auto* uploadPage = static_cast<PaimonProfilePage*>(imgUploadRef.data())) {
                        uploadPage->syncConfigForUploadedMediaBackground(accountID);
                    }

                    CCImage finalImg;
                                if (finalImg.initWithImageData(buf.get(), w * h * 4, CCImage::kFmtRawData, w, h)) {
                                    auto finalTex = geode::Ref<CCTexture2D>::adopt(new CCTexture2D());
                                    if (finalTex->initWithImage(&finalImg)) {
                                        cacheProfileImgTexture(accountID, finalTex);
                                        if (auto* page = static_cast<PaimonProfilePage*>(imgUploadRef.data())) {
                                            page->displayProfileImg(accountID, finalTex);
                                        }
                                    }
                                }
                            } else {
                                PaimonNotify::show("Upload failed: " + msg, NotificationIcon::Error);
                            }
                        });
                }
            }
        );
        if (popup) popup->show();
        CC_SAFE_RELEASE(loaded.texture);
    }


    CCNode* buildCreatorNotifyIcon(bool subscribed, bool anyLive, bool hasSocials) {
        auto* icon = paimon::SpriteHelper::safeCreate("paim_dock_bell.png"_spr);
        if (!icon) icon = paimon::SpriteHelper::safeCreateWithFrameName("accountBtn_requests_001.png");
        if (!icon) return nullptr;

        CircleBaseColor color = CircleBaseColor::Cyan;
        if (subscribed) color = CircleBaseColor::Green;
        else if (!this->m_ownProfile && !hasSocials) color = CircleBaseColor::Gray;

        auto* circle = CircleButtonSprite::create(icon, color, CircleBaseSize::Medium);
        if (!circle) return icon;
        circle->setTopRelativeScale(0.75f);

        if (anyLive) {
            if (auto* dot = geode::NineSlice::create("square02b_001.png")) {
                dot->setScaleMultiplier(0.2f);
                dot->setContentSize({10.f, 10.f});
                dot->setColor({235, 50, 58});
                dot->setPosition({circle->getContentWidth() - 6.f, circle->getContentHeight() - 6.f});
                circle->addChild(dot, 5);
            }
        }
        return circle;
    }

    void applyCreatorNotifyData(paimon::creatoralerts::CreatorProfileData const& data) {
        auto* btn = m_fields->m_creatorNotifyBtn.data();
        if (!btn || !btn->getParent()) return;
        bool const subscribed = data.hasMySubscription && data.mySubscription.anyEnabled();
        bool const anyLive = data.anyLive();
        bool const hasSocials = data.hasAnySocial();
        if (auto* spr = buildCreatorNotifyIcon(subscribed, anyLive, hasSocials)) {
            scaleToFit(spr, 24.f);
            float const baseScale = btn->m_baseScale;
            btn->setNormalImage(spr);
            btn->updateSprite();
            btn->setScale(baseScale);
            btn->m_baseScale = baseScale;
        }
    }

    void refreshCreatorNotifyButtonState(bool forceRefresh) {
        int const targetId = this->m_accountID;
        if (targetId <= 0) return;

        if (!forceRefresh) {
            if (auto cached = paimon::creatoralerts::CreatorAlertService::get().peekCachedProfile(targetId)) {
                applyCreatorNotifyData(*cached);
                return;
            }
        }

        Ref<PaimonProfilePage> self = this;
        paimon::creatoralerts::CreatorAlertService::get().fetchProfile(
            targetId,
            forceRefresh,
            [self, targetId](bool ok, paimon::creatoralerts::CreatorProfileData data, std::string const&) {
                if (!ok || paimon::isRuntimeShuttingDown()) return;
                if (!self || !self->getParent() || !self->m_mainLayer) return;
                if (self->m_accountID != targetId) return;
                self->applyCreatorNotifyData(data);
            }
        );
    }

    void onCreatorNotify(CCObject*) {
        if (this->m_accountID <= 0) return;
        WeakRef<PaimonProfilePage> self = this;
        auto onSaved = [self]() {
            if (auto page = self.lock()) {
                page->refreshCreatorNotifyButtonState(true);
            }
        };
        if (this->m_ownProfile) {
            if (auto* popup = paimon::creatoralerts::CreatorSocialsConfigPopup::create(
                    this->m_accountID,
                    m_fields->m_profileUsername,
                    m_fields->m_gdTwitchURL,
                    m_fields->m_gdYoutubeURL,
                    std::move(onSaved))) {
                popup->show();
            }
        } else {
            if (auto* popup = paimon::creatoralerts::CreatorNotifyPopup::create(
                    this->m_accountID,
                    m_fields->m_profileUsername,
                    std::move(onSaved))) {
                popup->show();
            }
        }
    }

    void onOpenProfileSettings(CCObject*) {        if (!this->m_ownProfile) return;

        auto popup = ProfileSettingsPopup::create(this->m_accountID);
        if (!popup) return;

        WeakRef<PaimonProfilePage> self = this;
        popup->setOnMusicCallback([self]() {
            if (auto page = self.lock()) {
                page->onConfigureProfileMusic(nullptr);
            }
        });
        popup->setOnImageCallback([self]() {
            if (auto page = self.lock()) {
                page->onAddProfileImg(nullptr);
            }
        });
        popup->setOnBadgeCallback([self]() {
            auto page = self.lock();
            if (!page) return;
            int accID = page->m_accountID;
            CustomBadgeService::get().fetchBadge(accID, [self, accID](bool, std::string const& currentBadge) {
                auto page = self.lock();
                if (!page) return;
                auto picker = CustomBadgePickerPopup::create(accID, currentBadge);
                if (picker) picker->show();
            });
        });
        popup->setOnCommentBgCallback([self]() {
            // the studio reads the card itself: a failed profile read can no longer
            // reset every other profile setting on save.
            if (self.lock()) paimon::commentcards::CommentCardStudioPopup::open();
        });
        popup->setOnSocialsCallback([self]() {
            if (auto page = self.lock()) {
                page->onCreatorNotify(nullptr);
            }
        });
        popup->setOnGlobalIconCallback([self](bool link, paimon::globalicon::LinkOptions options) {
            auto page = self.lock();
            if (!page) return;
            auto& service = paimon::globalicon::GlobalIconService::get();
            if (link) {
                PaimonNotify::show(Localization::get().getString("globalicon.uploading").c_str(), NotificationIcon::Info);
                service.publish(options, [](bool ok, std::string const& msg) {
                    if (ok) {
                        PaimonNotify::show(Localization::get().getString("globalicon.upload_ok").c_str(), NotificationIcon::Success);
                        return;
                    }
                    log::warn("[GlobalIcon] link failed: {}", msg);
                    PaimonNotify::show(msg.c_str(), NotificationIcon::Error);
                });
            } else {
                PaimonNotify::show(Localization::get().getString("globalicon.clearing").c_str(), NotificationIcon::Info);
                service.clearIcons([](bool ok, std::string const& msg) {
                    PaimonNotify::show(
                        ok ? Localization::get().getString("globalicon.cleared").c_str() : msg.c_str(),
                        ok ? NotificationIcon::Success : NotificationIcon::Error);
                });
            }
        });
        popup->show();
    }

    void onConfigureProfileMusic(CCObject*) {
        if (!this->m_ownProfile) {
            PaimonNotify::show("You can only configure music on your own profile", NotificationIcon::Warning);
            return;
        }

        if (auto popup = ProfileMusicPopup::create(this->m_accountID)) {
            popup->show();
        }    }

    void onToggleProfileMusic(CCObject*) {
        auto& musicManager = ProfileMusicManager::get();

        if (musicManager.isPlaying() && musicManager.getCurrentPlayingProfile() == m_accountID
            && m_fields->m_audioSessionToken != 0
            && AudioContextCoordinator::get().isCurrentProfileSession(m_fields->m_audioSessionToken)) {
            if (musicManager.isPaused()) {
                musicManager.resumeProfileMusic();
                m_fields->m_musicPlaying = true;
                updatePauseButtonSprite(true);
            } else {
                musicManager.pauseProfileMusic();
                m_fields->m_musicPlaying = false;
                updatePauseButtonSprite(false);
            }
        } else {
            AudioContextCoordinator::get().activateProfile(this->m_accountID);
            m_fields->m_audioSessionToken = AudioContextCoordinator::get().getCurrentProfileSessionToken();
            m_fields->m_musicPlaying = true;
            updatePauseButtonSprite(true);
        }
    }

    void updatePauseButtonSprite(bool isPlaying) {
        if (!m_fields->m_musicPauseBtn) return;

        CCSprite* newSpr = nullptr;
        if (isPlaying) {
            // 2.2091 renombro estos frames; el nombre viejo no existe.
            newSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_audioOnBtn_001.png");
            if (!newSpr) newSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_fxOnBtn_001.png");
            if (!newSpr) newSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_pauseBtn_001.png");
        } else {
            newSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_audioOffBtn_001.png");
            if (!newSpr) newSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_fxOffBtn_001.png");
            if (!newSpr) newSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_playBtn_001.png");
        }

        if (newSpr) {
            float targetSize = 25.0f;
            float currentSize = std::max(newSpr->getContentWidth(), newSpr->getContentHeight());
            if (currentSize > 0) {
                newSpr->setScale(targetSize / currentSize);
            }
            m_fields->m_musicPauseBtn->setSprite(newSpr);
        }
    }

    void setMusicPauseButtonVisible(bool visible) {
        if (!m_fields->m_musicPauseBtn) return;
        m_fields->m_musicPauseBtn->setVisible(visible);
        if (paimon::settings::profiles::redesignEnabled()) {
            if (auto* parent = m_fields->m_musicPauseBtn->getParent()) {
                parent->updateLayout();
            }
        } else {
            paimon::profiles::normalizeVanillaSocialsMenu(this->m_mainLayer, getPopupSize());
        }
    }

    void checkAndPlayProfileMusic(int accountID,
                                  std::optional<ProfileMusicManager::ProfileMusicConfig> resolvedConfig = std::nullopt,
                                  bool hasResolvedConfig = false,
                                  bool allowServerFetch = true) {
        if (!ProfileMusicManager::get().isEnabled()) {
            m_fields->m_menuMusicPaused = false;
            return;
        }

        auto& musicMgr = ProfileMusicManager::get();

        auto applyVideoAudioOverride = [accountID](ProfileMusicManager::ProfileMusicConfig& cfg) -> bool {
            auto bgConfig = ProfileThumbs::get().getProfileConfig(accountID);
            if (!bgConfig.hasConfig || !bgConfig.useVideoAudio) return false;

            std::string videoPath;
            auto videoKey = fmt::format("profileimg_video_{}", accountID);
            videoPath = VideoThumbnailSprite::getCachedPathForKey(videoKey);
            if (videoPath.empty()) {
                auto legacyKey = fmt::format("profile_video_{}", accountID);
                videoPath = VideoThumbnailSprite::getCachedPathForKey(legacyKey);
            }

            cfg.useVideoAudio = true;
    cfg.videoAudioPath = videoPath;
    cfg.enabled = true;
            return true;
        };

        ProfileMusicManager::ProfileMusicConfig cachedConfig;
        bool hasCachedConfig = musicMgr.tryGetImmediateConfig(accountID, cachedConfig);
        bool useVideoAudioOverride = applyVideoAudioOverride(cachedConfig);
        bool playableFromCache = hasCachedConfig &&
            (cachedConfig.songID > 0 || cachedConfig.isCustom || cachedConfig.useVideoAudio) &&
            cachedConfig.enabled;
        bool dataReady = cachedConfig.useVideoAudio
            ? !cachedConfig.videoAudioPath.empty()
            : (hasCachedConfig && musicMgr.isCached(accountID));
        if (playableFromCache && dataReady) {
            setMusicPauseButtonVisible(true);

            bool alreadyHandlingThisProfile = musicMgr.getCurrentPlayingProfile() == accountID &&
                (musicMgr.isPlaying() || musicMgr.isPaused() || musicMgr.isFadingOut());

            bool ownsSession = m_fields->m_audioSessionToken != 0
                && AudioContextCoordinator::get().isCurrentProfileSession(m_fields->m_audioSessionToken);
            if (!alreadyHandlingThisProfile || !ownsSession) {
                AudioContextCoordinator::get().activateProfile(accountID, cachedConfig);
                m_fields->m_audioSessionToken = AudioContextCoordinator::get().getCurrentProfileSessionToken();
                m_fields->m_musicPlaying = true;
                updatePauseButtonSprite(true);
            } else {
                m_fields->m_musicPlaying = !musicMgr.isPaused();
                updatePauseButtonSprite(!musicMgr.isPaused());
            }
        } else if (useVideoAudioOverride && cachedConfig.videoAudioPath.empty()) {
        }

        Ref<ProfilePage> self = this;
        auto cachedCopy = hasCachedConfig
            ? std::optional<ProfileMusicManager::ProfileMusicConfig>(cachedConfig)
            : std::nullopt;

        auto applyResolvedConfig = [self, accountID, cachedCopy, applyVideoAudioOverride]
            (bool success, ProfileMusicManager::ProfileMusicConfig const& configIn) {
            if (!self || !self->getParent()) return;
            if (self->m_accountID != accountID) return;

            auto* page = static_cast<PaimonProfilePage*>(self.data());
            if (!page || page->m_fields->m_leaveForClose) return;

            ProfileMusicManager::ProfileMusicConfig config = configIn;
            applyVideoAudioOverride(config);

            bool hasPlayableSource = config.songID > 0 || config.isCustom || config.useVideoAudio;
            if (!success || !hasPlayableSource || !config.enabled) {
                if (page->m_fields->m_musicPlaying) {
                    ProfileMusicManager::get().stopProfileMusic();
                    page->m_fields->m_musicPlaying = false;
                }
                page->setMusicPauseButtonVisible(false);
                page->m_fields->m_menuMusicPaused = false;
                return;
            }

            bool configChanged = !cachedCopy.has_value()
                || cachedCopy->songID != config.songID
                || cachedCopy->startMs != config.startMs
                || cachedCopy->endMs != config.endMs
                || cachedCopy->updatedAt != config.updatedAt
                || cachedCopy->isCustom != config.isCustom
                || cachedCopy->useVideoAudio != config.useVideoAudio
                || cachedCopy->videoAudioPath != config.videoAudioPath;

            if (!configChanged && page->m_fields->m_musicPlaying) {
                page->setMusicPauseButtonVisible(true);
                page->updatePauseButtonSprite(!ProfileMusicManager::get().isPaused());
                return;
            }

            page->setMusicPauseButtonVisible(true);

            AudioContextCoordinator::get().updateProfileMusicConfig(accountID, config);
            page->m_fields->m_audioSessionToken = AudioContextCoordinator::get().getCurrentProfileSessionToken();
            page->m_fields->m_musicPlaying = true;
            page->updatePauseButtonSprite(true);
        };

        if (hasResolvedConfig) {
            applyResolvedConfig(resolvedConfig.has_value(), resolvedConfig.value_or(ProfileMusicManager::ProfileMusicConfig{}));
            return;
        }

        if (!allowServerFetch) {
            return;
        }

        musicMgr.getProfileMusicConfig(accountID, [applyResolvedConfig](bool success, const ProfileMusicManager::ProfileMusicConfig& config) {
            Loader::get()->queueInMainThread([applyResolvedConfig, success, config]() {
                if (paimon::isRuntimeShuttingDown()) return;
                applyResolvedConfig(success, config);
            });
        });
    }

    void cleanupProfileAudio() {
        if (m_fields->m_audioCleanedUp) return;
        m_fields->m_audioCleanedUp = true;

        auto sessionToken = m_fields->m_audioSessionToken;
        if (sessionToken == 0 || !AudioContextCoordinator::get().isCurrentProfileSession(sessionToken)) return;

        auto& musicMgr = ProfileMusicManager::get();
        musicMgr.cancelPendingProfilePlayback();
        bool hadProfileAudio = musicMgr.isPlaying() || musicMgr.isPaused() || musicMgr.isFadingOut();
        if (hadProfileAudio) {
            musicMgr.forceStop();
        }
        AudioContextCoordinator::get().handleProfileClosedAfterForceStop(hadProfileAudio, sessionToken);
        m_fields->m_menuMusicPaused = false;
        m_fields->m_pausedForTemporaryExit = false;
    }

    void unscheduleProfileTimers() {
        this->unschedule(schedule_selector(PaimonProfilePage::tickStyleBgs));
        this->unschedule(schedule_selector(PaimonProfilePage::refreshProfileBackdropTick));
        this->unschedule(schedule_selector(PaimonProfilePage::verifyButtonIntegrity));
        this->unschedule(schedule_selector(PaimonProfilePage::fadeStepTick));
    }

    void unregisterSelfStatusListener() {
        if (m_fields->m_selfStatusListenerId != 0) {
            auto const listenerId = m_fields->m_selfStatusListenerId;
            m_fields->m_selfStatusListenerId = 0;
            if (paimon::status::UserStatusService::isInitialized()) {
                paimon::status::UserStatusService::get().removeSelfStatusListener(listenerId);
            }
        }
    }

#if !defined(GEODE_IS_ARM_MAC) && !defined(GEODE_IS_IOS) && !defined(GEODE_IS_ANDROID64)
    $override
    void keyBackClicked() {
        m_fields->m_leaveForClose = true;
        unregisterSelfStatusListener();
        cleanupProfileAudio();
        unscheduleProfileTimers();
        ProfilePage::keyBackClicked();
    }
#endif

    $override
    void onClose(CCObject* sender) {
        m_fields->m_leaveForClose = true;
        unregisterSelfStatusListener();
        cleanupProfileAudio();
        unscheduleProfileTimers();
        ProfilePage::onClose(sender);
    }

    void handleEnterTransitionDidFinish() {
        refreshProfileBackdropAfterVanillaLayout();
        auto& musicMgr = ProfileMusicManager::get();
        if (m_fields->m_pausedForTemporaryExit && m_fields->m_musicPlaying &&
            musicMgr.isPlaying() && musicMgr.isPaused()) {
            musicMgr.resumeProfileMusic();
            updatePauseButtonSprite(true);
        }
        m_fields->m_pausedForTemporaryExit = false;
    }

    void handleExit() {
        unscheduleProfileTimers();

        cleanupProfileAudio();
    }

    void fadeMenuMusicStep(Ref<ProfilePage>, int step, int totalSteps, float fromVol, float toVol) {
        float stepDelay = 500.0f / static_cast<float>(totalSteps) / 1000.0f;

        if (step >= totalSteps) {
            auto engine = FMODAudioEngine::sharedEngine();
            if (engine && engine->m_backgroundMusicChannel) {
                engine->m_backgroundMusicChannel->setVolume(toVol);
            }
            return;
        }

        float t = static_cast<float>(step) / static_cast<float>(totalSteps);
        float eT = (t < 0.5f) ? (2.0f * t * t) : (1.0f - std::pow(-2.0f * t + 2.0f, 2.0f) / 2.0f);
        float vol = fromVol + (toVol - fromVol) * eT;

        auto engine = FMODAudioEngine::sharedEngine();
        if (engine && engine->m_backgroundMusicChannel) {
            engine->m_backgroundMusicChannel->setVolume(std::max(0.0f, std::min(1.0f, vol)));
        }

        m_fields->m_fadeStep = step + 1;
        m_fields->m_fadeTotalSteps = totalSteps;
        m_fields->m_fadeFromVol = fromVol;
        m_fields->m_fadeToVol = toVol;

        this->unschedule(schedule_selector(PaimonProfilePage::fadeStepTick));
        this->scheduleOnce(
            schedule_selector(PaimonProfilePage::fadeStepTick),
            stepDelay
        );
    }

    void fadeStepTick(float) {
        if (!this->getParent()) return;
        if (m_fields->m_leaveForClose) return;
        Ref<ProfilePage> safeRef = this;
        this->fadeMenuMusicStep(
            safeRef,
            m_fields->m_fadeStep,
            m_fields->m_fadeTotalSteps,
            m_fields->m_fadeFromVol,
            m_fields->m_fadeToVol
        );
    }

    void hideHintLabels(float) {
        if (!paimon::settings::profiles::redesignEnabled()) return;
        if (auto* n = this->getChildByIDRecursive("my-levels-hint"))
            n->setVisible(false);
        if (auto* n = this->getChildByIDRecursive("my-lists-hint"))
            n->setVisible(false);
        CCNode* root = this->m_mainLayer ? static_cast<CCNode*>(this->m_mainLayer) : this;
        CCNode* bg = root->getChildByID("background");
        if (!bg && root->getChildren()) {
            for (auto* child : CCArrayExt<CCNode*>(root->getChildren())) {
                if (!child || !child->isVisible()) continue;
                if (typeinfo_cast<cocos2d::extension::CCScale9Sprite*>(child)) {
                    auto const sz = child->getScaledContentSize();
                    if (sz.width > 120.f && sz.height > 120.f) {
                        bg = child;
                        break;
                    }
                }
            }
        }
        if (auto* scale9 = typeinfo_cast<cocos2d::extension::CCScale9Sprite*>(bg)) {
            scale9->setCascadeColorEnabled(true);
            scale9->setColor({255, 255, 255});
            scale9->setOpacity(255);
        } else if (auto* sprite = typeinfo_cast<CCSprite*>(bg)) {
            sprite->setColor({255, 255, 255});
            sprite->setOpacity(255);
        }
    }
};
