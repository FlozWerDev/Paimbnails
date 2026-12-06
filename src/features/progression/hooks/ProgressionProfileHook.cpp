#include <Geode/Geode.hpp>
#include <Geode/modify/MenuLayer.hpp>
#include <Geode/modify/ProfilePage.hpp>
#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/binding/GJUserScore.hpp>

#include "../data/ProgressionStats.hpp"
#include "../data/ProgressionTiers.hpp"
#include "../services/ProgressionService.hpp"
#include "../ui/ProgressionPopup.hpp"
#include "../ui/ProgressionUI.hpp"
#include "../ui/TierMedalNode.hpp"
#include "../../../core/modules/ModuleRegistry.hpp"
#include "../../../core/Settings.hpp"
#include "../../profiles/services/ProfileIdentityStore.hpp"
#include "../../../framework/HookConventions.hpp"
#include "../../../utils/SpriteHelper.hpp"

using namespace geode::prelude;
using namespace paimon::progression;

namespace {

// one chip per profile: tier badge plus level, sized for the username row.
CCNode* buildLevelChip(BadgeContext const& ctx, float height) {
    auto const& tier = tierForLevel(ctx.level);

    auto* text = CCLabelBMFont::create(fmt::format("Lv {}", ctx.level).c_str(), "bigFont.fnt");
    if (!text) return nullptr;
    float const textScale = (height * 0.46f) / std::max(1.f, text->getContentSize().height);
    text->setScale(textScale);

    float const badgeSize = height * 0.86f;
    float const width = badgeSize + text->getScaledContentSize().width + height * 0.46f;

    auto* chip = CCNode::create();
    chip->setContentSize({width, height});
    chip->setAnchorPoint({0.5f, 0.5f});

    if (auto* panel = look::pill({width, height}, look::shade(tier.base, 0.45f), 240)) {
        chip->addChild(panel, 0);
    }

    if (auto* badge = TierMedalNode::create(ctx.level, badgeSize, MedalMode::Static)) {
        badge->setPosition({height * 0.14f + badgeSize / 2.f, height / 2.f});
        chip->addChild(badge, 1);
    }

    text->setAnchorPoint({0.f, 0.5f});
    text->setPosition({height * 0.20f + badgeSize, height / 2.f});
    text->setColor(tier.accent);
    chip->addChild(text, 2);

    return chip;
}

} // namespace

class $modify(ProgressionProfilePage, ProfilePage) {
    static void onModify(auto& self) {
        // after the redesign so the username menu is already in its final shape.
        paimon::hooks::veryLatePost(self, "ProfilePage::loadPageFromUserInfo");
    }

    struct Fields {
        BadgeContext m_ctx;
        std::string m_username;
    };

    $override
    void loadPageFromUserInfo(GJUserScore* score) {
        ProfilePage::loadPageFromUserInfo(score);

        auto& service = ProgressionService::get();
        if (!service.enabled()) return;

        if (this->m_ownProfile) {
            service.rememberOwnScore(score);
            m_fields->m_ctx = service.ownContext();
        } else {
            if (!score) return;
            m_fields->m_ctx = makeContext(statsFromScore(score));
        }
        if (score) m_fields->m_username = score->m_userName;

        applyLevelChip();
    }

    void applyLevelChip() {
        // Keep the profile header clean in both vanilla and redesigned modes:
        // the progression level chip lives inside the username identity popup.
        std::string const id = "paimon-level-badge"_spr;
        while (auto* existing = this->getChildByIDRecursive(id)) {
            existing->removeFromParent();
        }

        if (auto* store = paimon::profiles::IdentityStore::get(this->m_mainLayer, true)) {
            auto ctx = m_fields->m_ctx;
            auto username = m_fields->m_username;
            store->set({
                "level", 0,
                [ctx](float height) { return buildLevelChip(ctx, height); },
                [ctx, username]() {
                    if (auto* popup = ProgressionPopup::create(ctx, username)) popup->show();
                },
                ""
            });
        }
    }
};

// first snapshot before any completion, or the next one reports a whole account as one gain.
class $modify(ProgressionMenuLayer, MenuLayer) {
    $override
    bool init() {
        if (!MenuLayer::init()) return false;

        auto& service = ProgressionService::get();
        if (service.enabled() && !service.hasSnapshot()) {
            service.commitSnapshot();
        }
        return true;
    }
};
