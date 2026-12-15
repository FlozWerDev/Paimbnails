// queue navigation arrows inside levelinfolayer: one on each side of the
// level name to jump to the previous/next request.

#include "../TwitchRequestManager.hpp"
#include "../services/TwitchLevelOpen.hpp"
#include "../../../framework/HookConventions.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/GJGameLevel.hpp>
#include <Geode/modify/LevelInfoLayer.hpp>
#include <Geode/ui/NodeEvent.hpp>

#include <algorithm>
#include <string>

using namespace geode::prelude;

namespace {

constexpr ccColor3B kTwitchArrow = {190, 150, 255};

bool navigationEnabled() {
    return Mod::get()->getSettingValue<bool>("twitch-requests-enabled");
}

} // namespace

class $modify(PaimonTwitchLevelInfo, LevelInfoLayer) {
    static void onModify(auto& self) {
        paimon::hooks::veryLatePost(self, "LevelInfoLayer::init");
    }

    struct Fields {
        Ref<CCMenuItemSpriteExtra> m_prevBtn;
        Ref<CCMenuItemSpriteExtra> m_nextBtn;
    };

    $override
    bool init(GJGameLevel* level, bool challenge) {
        if (!LevelInfoLayer::init(level, challenge)) return false;
        addQueueArrows();
        this->addOnEnterCallback([this] {
            this->refreshQueueArrows();
        });
        return true;
    }

    // title has no member in the bindings: first by node id, then by
    // searching the label that shows the level name.
    CCLabelBMFont* findTitleLabel() {
        if (auto* byId = typeinfo_cast<CCLabelBMFont*>(this->getChildByID("title-label"))) {
            return byId;
        }
        if (!m_level) return nullptr;

        std::string const name{m_level->m_levelName};
        if (name.empty()) return nullptr;
        if (auto* children = this->getChildren()) {
            for (auto* child : CCArrayExt<CCNode*>(children)) {
                auto* label = typeinfo_cast<CCLabelBMFont*>(child);
                if (label) {
                    if (auto const* text = label->getString(); text && name == text) return label;
                }
            }
        }
        return nullptr;
    }

    void addQueueArrows() {
        if (!navigationEnabled() || !m_level) return;
        if (this->getChildByID("twitch-requests-nav-menu"_spr)) return;

        auto index = paimon::twitch::indexOfRequest(m_level->m_levelID);
        if (!index) return;

        auto* title = findTitleLabel();
        if (!title || !title->getParent()) return;

        auto const box = title->boundingBox();
        CCPoint const centerLocal{box.getMidX(), box.getMidY()};
        auto const world = title->getParent()->convertToWorldSpace(centerLocal);
        auto const local = this->convertToNodeSpace(world);
        float const gap = box.size.width / 2.f + 20.f;
        auto const win = CCDirector::get()->getWinSize();
        float const leftX = std::clamp(local.x - gap, 42.f, win.width - 42.f);
        float const rightX = std::clamp(local.x + gap, 42.f, win.width - 42.f);

        auto* menu = CCMenu::create();
        menu->setID("twitch-requests-nav-menu"_spr);
        menu->setPosition({0.f, 0.f});
        this->addChild(menu, 100);

        m_fields->m_prevBtn = makeQueueArrow(menu, {leftX, local.y}, false);
        m_fields->m_nextBtn = makeQueueArrow(menu, {rightX, local.y}, true);
        refreshQueueArrows();
    }

    void refreshQueueArrows() {
        if (!m_level) return;
        int const levelID = m_level->m_levelID.value();
        auto& mgr = paimon::twitch::TwitchRequestManager::get();
        auto updateBtn = [](CCMenuItemSpriteExtra* btn, bool enabled) {
            if (!btn) return;
            btn->setEnabled(enabled);
            if (auto* sprite = typeinfo_cast<CCSprite*>(btn->getNormalImage())) {
                sprite->setColor(enabled ? kTwitchArrow : ccColor3B{120, 120, 130});
                sprite->setOpacity(enabled ? 255 : 110);
            }
        };
        auto prev = paimon::twitch::adjacentRequestIndex(levelID, false);
        auto next = mgr.isRandomOrder()
            ? mgr.nextPendingIndex()
            : paimon::twitch::adjacentRequestIndex(levelID, true);
        updateBtn(m_fields->m_prevBtn, prev.has_value());
        updateBtn(m_fields->m_nextBtn, next.has_value());
    }

    CCMenuItemSpriteExtra* makeQueueArrow(CCMenu* menu, CCPoint position, bool forward) {
        auto* sprite = paimon::SpriteHelper::safeCreateWithFrameName("GJ_arrow_01_001.png");
        if (!sprite) return nullptr;
        sprite->setFlipX(forward);

        auto* button = CCMenuItemExt::createSpriteExtra(sprite,
            [levelID = m_level->m_levelID.value(), forward](CCMenuItemSpriteExtra*) {
                auto& mgr = paimon::twitch::TwitchRequestManager::get();
                std::optional<size_t> target;
                if (forward && mgr.isRandomOrder()) {
                    target = mgr.nextPendingIndex();
                } else {
                    target = paimon::twitch::adjacentRequestIndex(levelID, forward);
                }
                if (target) {
                    paimon::twitch::playRequestAt(*target, true);
                } else {
                    PaimonNotify::show(
                        paimon::loc::tx("No hay otro pedido disponible en esa direccion",
                            "No other request available in that direction"),
                        NotificationIcon::Info);
                }
            });
        button->setScale(0.6f);
        button->m_baseScale = 0.6f;
        button->setPosition(position);
        menu->addChild(button);
        return button;
    }
};
