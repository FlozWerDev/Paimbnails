#include "ProfileIdentityPopup.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/AnimatedGIFSprite.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../emotes/services/EmoteCache.hpp"
#include "../../emotes/services/EmoteService.hpp"

using namespace geode::prelude;
using namespace paimon::profiles;

namespace {

constexpr float kPopupW = 300.f;
constexpr float kHeaderH = 50.f;
constexpr float kFooterH = 46.f;
constexpr float kRowW = 268.f;
constexpr float kRowH = 46.f;
constexpr float kRowGap = 6.f;
constexpr float kRowPad = 12.f;
constexpr float kChipHeight = 24.f;
constexpr float kRankBtnSize = 34.f;
constexpr float kBadgeSize = 30.f;

void placeInSlot(WeakRef<CCNode> const& slotRef, CCNode* node, float size) {
    auto slot = slotRef.lock();
    if (!slot || !slot->getParent() || !node) return;
    float const maxDim = std::max(node->getContentWidth(), node->getContentHeight());
    if (maxDim > 0.f) node->setScale(size / maxDim);
    node->setPosition({size / 2.f, size / 2.f});
    slot->addChild(node);
}

// emotes arrive async (static texture or gif bytes), so the slot is filled later.
void loadEmoteInto(WeakRef<CCNode> slotRef, std::string const& emoteName, float size) {
    auto info = paimon::emotes::EmoteService::get().getEmoteByName(emoteName);
    if (!info) return;

    paimon::emotes::EmoteCache::get().loadEmote(*info,
        [slotRef, size, emoteName](CCTexture2D* tex, bool isGif, std::vector<uint8_t> const& gifData) {
            if (!tex && !(isGif && !gifData.empty())) return;

            if (isGif && !gifData.empty()) {
                auto dataCopy = gifData;
                Loader::get()->queueInMainThread(
                    [slotRef, size, emoteName, dataCopy = std::move(dataCopy)]() mutable {
                        if (paimon::isRuntimeShuttingDown()) return;
                        AnimatedGIFSprite::createAsync(dataCopy, emoteName,
                            [slotRef, size](AnimatedGIFSprite* gifSpr) {
                                if (paimon::isRuntimeShuttingDown()) return;
                                placeInSlot(slotRef, gifSpr, size);
                            });
                    });
            } else {
                Ref<CCTexture2D> texRef = tex;
                Loader::get()->queueInMainThread([slotRef, size, texRef]() {
                    if (paimon::isRuntimeShuttingDown()) return;
                    placeInSlot(slotRef, CCSprite::createWithTexture(texRef.data()), size);
                });
            }
        });
}

CCMenuItemSpriteExtra* makeRankingButton(std::function<void()> onPress) {
    CCNode* sprite = nullptr;
    if (auto* icon = paimon::SpriteHelper::safeCreate("paim_ui_ranking.png"_spr)) {
        sprite = CircleButtonSprite::create(icon, CircleBaseColor::Green, CircleBaseSize::Medium);
    }
    if (!sprite) {
        sprite = paimon::SpriteHelper::safeCreateWithFrameName("GJ_plainBtn_001.png");
    }
    if (!sprite) return nullptr;

    float const maxDim = std::max(sprite->getContentWidth(), sprite->getContentHeight());
    if (maxDim > 0.f) sprite->setScale(kRankBtnSize / maxDim);

    return CCMenuItemExt::createSpriteExtra(sprite,
        [cb = std::move(onPress)](CCMenuItemSpriteExtra*) {
            if (cb) cb();
        });
}

} // namespace

ProfileIdentityPopup* ProfileIdentityPopup::create(std::string const& username,
        std::vector<IdentityEntry> entries) {
    auto* ret = new ProfileIdentityPopup();
    if (ret && ret->init(username, std::move(entries), nullptr)) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

ProfileIdentityPopup* ProfileIdentityPopup::create(std::string const& username,
        IdentityStore* store) {
    if (!store) return nullptr;
    auto* ret = new ProfileIdentityPopup();
    if (ret && ret->init(username, store->entries(), store)) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool ProfileIdentityPopup::init(std::string const& username, std::vector<IdentityEntry> entries,
        IdentityStore* store) {
    float const rowsH = entries.empty()
        ? 0.f
        : static_cast<float>(entries.size()) * (kRowH + kRowGap) - kRowGap;
    float const height = kHeaderH + rowsH + kFooterH;
    if (!PaimonPopup::init(kPopupW, height)) return false;

    auto& loc = Localization::get();
    auto const content = m_mainLayer->getContentSize();
    float const cx = content.width / 2.f;

    this->setTitle(username);

    m_menu = paimon::ui::makeZeroMenu();
    m_mainLayer->addChild(m_menu, 3);

    float rowTop = content.height - kHeaderH;
    for (auto const& entry : entries) {
        float const rowY = rowTop - kRowH / 2.f;

        if (auto* inset = paimon::ui::makeInset({kRowW, kRowH}, 95)) {
            inset->setPosition({cx - kRowW / 2.f, rowTop - kRowH});
            m_mainLayer->addChild(inset, 1);
        }

        auto* rowContent = CCNode::create();
        rowContent->setPosition({0.f, 0.f});
        m_mainLayer->addChild(rowContent, 2);

        RowSlot slot;
        slot.content = rowContent;
        slot.rowY = rowY;
        populateRow(slot, entry);
        m_rowSlots[entry.id] = slot;

        rowTop -= kRowH + kRowGap;
    }

    auto* copyBtn = paimon::ui::makeButton(loc.getString("profile.identity.copy").c_str(),
        [username]() {
            geode::utils::clipboard::write(username);
            Notification::create(Localization::get().getString("profile.identity.copied"),
                NotificationIcon::Info, 1.0f)->show();
        },
        paimon::ui::Btn::Cyan, 0.f, 0.6f, "bigFont.fnt");
    if (copyBtn) {
        copyBtn->setPosition({cx, kFooterH / 2.f + 2.f});
        copyBtn->setID("paimon-identity-copy-btn"_spr);
        m_menu->addChild(copyBtn);
    }

    if (store) {
        m_store = store;
        WeakRef<ProfileIdentityPopup> selfRef = this;
        store->setOnChange([selfRef]() {
            if (paimon::isRuntimeShuttingDown()) return;
            if (auto self = selfRef.lock()) {
                self->refreshFromStore();
            }
        });
    }

    this->setID("profile-identity-popup"_spr);
    paimon::markDynamicPopup(this);
    return true;
}

void ProfileIdentityPopup::populateRow(RowSlot& slot, IdentityEntry const& entry) {
    if (!slot.content || !m_mainLayer) return;

    slot.content->removeAllChildrenWithCleanup(true);
    if (slot.actionBtn) {
        slot.actionBtn->removeFromParent();
        slot.actionBtn = nullptr;
    }

    auto& loc = Localization::get();
    float const cx = m_mainLayer->getContentSize().width / 2.f;
    float const left = cx - kRowW / 2.f + kRowPad;
    float const maxChipW = kRowW - kRowPad * 2.f - (entry.onOpenRanking ? (kRankBtnSize + 8.f) : 0.f);

    if (entry.buildChip) {
        if (auto* chip = entry.buildChip(kChipHeight)) {
            float const chipW = chip->getContentWidth();
            float scale = 1.f;
            if (chipW > maxChipW && maxChipW > 1.f) {
                scale = maxChipW / chipW;
                chip->setScale(scale);
            }
            chip->setPosition({left + (chipW * scale) / 2.f, slot.rowY});
            slot.content->addChild(chip, 2);
        }
    } else if (!entry.emoteName.empty()) {
        auto* emoteSlot = CCNode::create();
        emoteSlot->setContentSize({kBadgeSize, kBadgeSize});
        emoteSlot->setAnchorPoint({0.f, 0.5f});
        emoteSlot->ignoreAnchorPointForPosition(false);
        emoteSlot->setPosition({left, slot.rowY});
        slot.content->addChild(emoteSlot, 2);
        loadEmoteInto(emoteSlot, entry.emoteName, kBadgeSize);

        auto* label = paimon::ui::makeLabel(loc.getString("profile.identity.badge").c_str(),
            maxChipW - kBadgeSize - 8.f, 0.45f, paimon::ui::palette::muted);
        if (label) {
            label->setAnchorPoint({0.f, 0.5f});
            label->setPosition({left + kBadgeSize + 8.f, slot.rowY});
            slot.content->addChild(label, 2);
        }
    }

    if (entry.onOpenRanking && m_menu) {
        if (auto* btn = makeRankingButton(entry.onOpenRanking)) {
            btn->setID(fmt::format("{}-{}", "paimon-identity-ranking-btn"_spr, entry.id));
            btn->setPosition({cx + kRowW / 2.f - kRowPad - kRankBtnSize / 2.f, slot.rowY});
            m_menu->addChild(btn);
            slot.actionBtn = btn;
        }
    }
}

void ProfileIdentityPopup::refreshFromStore() {
    auto store = m_store.lock();
    if (!store) return;
    for (auto const& entry : store->entries()) {
        auto it = m_rowSlots.find(entry.id);
        if (it != m_rowSlots.end()) {
            populateRow(it->second, entry);
        }
    }
}

void ProfileIdentityPopup::onExit() {
    if (auto store = m_store.lock()) {
        store->clearOnChange();
    }
    PaimonPopup::onExit();
}
