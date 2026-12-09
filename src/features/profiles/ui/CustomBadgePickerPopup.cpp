#include "CustomBadgePickerPopup.hpp"

#include "../services/CustomBadgeService.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../features/emotes/services/EmoteCache.hpp"
#include "../../../features/emotes/services/EmoteService.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/loader/Log.hpp>
#include <Geode/ui/General.hpp>

#include <algorithm>
#include <cctype>
#include <vector>

using namespace geode::prelude;
using namespace cocos2d;
using namespace paimon::emotes;

namespace {

namespace ui = paimon::ui;

constexpr float kPopupW = 420.f;
constexpr float kPopupH = 290.f;
constexpr float kInnerW = 364.f;
constexpr float kLeftX = (kPopupW - kInnerW) * 0.5f;  // 28.f

constexpr float kSummaryH = 38.f;
constexpr float kSummaryY = 214.f;
constexpr float kToolbarY = 194.f;
constexpr float kGridY = 42.f;
constexpr float kGridH = 134.f;
constexpr float kFooterY = 22.f;

// Toolbar spans [kLeftX, kLeftX + kInnerW] flush left-to-right:
// searchInput (338) + 5 + searchBtn (21) = 364
constexpr float kInputScale = 0.75f;
constexpr float kSearchInputW = 338.f;
constexpr float kSearchBtnW = 21.f;
constexpr float kSearchBtnX = kLeftX + kSearchInputW + 5.f + kSearchBtnW * 0.5f;

constexpr float kCellSize = 38.f;
constexpr float kCellGap = 5.f;
constexpr float kPadX = 12.f;
constexpr float kPadY = 10.f;

constexpr ccColor4B kListColor{191, 114, 62, 255};
constexpr ccColor3B kGoldAccent{255, 210, 90};
constexpr ccColor3B kGreenStatus{125, 240, 145};
constexpr ccColor3B kRedStatus{255, 115, 115};

std::string trimString(std::string const& s) {
    auto a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    auto b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::string lowercase(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

std::string shortFallbackTag(std::string const& name) {
    std::string tag;
    for (char c : name) {
        if (std::isalnum(static_cast<unsigned char>(c))) {
            tag += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            if (tag.size() >= 3) break;
        }
    }
    return tag.empty() ? "?" : tag;
}

void setNativeButtonEnabled(CCMenuItemSpriteExtra* item, bool enabled, ui::Btn skin) {
    if (!item) return;
    item->setEnabled(enabled);
    ui::setButtonSkin(item, enabled ? skin : ui::Btn::Gray);
    if (auto* sprite = typeinfo_cast<ButtonSprite*>(item->getNormalImage())) {
        if (sprite->m_label) {
            sprite->m_label->setColor(enabled ? ccColor3B{255, 255, 255} : ccColor3B{170, 170, 170});
        }
    }
}

}  // namespace

CustomBadgePickerPopup* CustomBadgePickerPopup::create(
    int accountID, std::string const& currentBadge
) {
    auto* ret = new CustomBadgePickerPopup();
    if (ret && ret->init(accountID, currentBadge)) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool CustomBadgePickerPopup::init(int accountID, std::string const& currentBadge) {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;

    m_accountID = accountID;
    m_currentBadge = currentBadge;

    this->setTitle("Custom Badge");
    this->addInfoButton("Custom Badge",
        "Pick an emote to show as your <cy>profile badge</c>. Tap any emote to apply it instantly, "
        "or use <cr>Clear Badge</c> to remove it.");

    // Band 1: Active Badge Summary Inset (364 x 38 at {28, 214})
    auto* summary = CCNode::create();
    summary->setAnchorPoint({0.f, 0.f});
    summary->setContentSize({kInnerW, kSummaryH});
    summary->setPosition({kLeftX, kSummaryY});
    summary->addChild(ui::makeInset({kInnerW, kSummaryH}, 80), -1);
    m_mainLayer->addChild(summary, 2);

    auto* well = ui::makeInset({28.f, 28.f}, 115);
    well->setAnchorPoint({0.5f, 0.5f});
    well->setPosition({22.f, kSummaryH * 0.5f});
    summary->addChild(well, 0);

    m_currentPreviewNode = CCNode::create();
    m_currentPreviewNode->setContentSize({24.f, 24.f});
    m_currentPreviewNode->setAnchorPoint({0.5f, 0.5f});
    m_currentPreviewNode->setPosition({22.f, kSummaryH * 0.5f});
    summary->addChild(m_currentPreviewNode, 1);

    m_currentLabel = CCLabelBMFont::create("", "bigFont.fnt");
    m_currentLabel->setAnchorPoint({0.f, 0.5f});
    m_currentLabel->setPosition({44.f, 25.f});
    summary->addChild(m_currentLabel, 1);

    auto* caption = CCLabelBMFont::create("Current Profile Badge", "goldFont.fnt");
    caption->setScale(0.36f);
    caption->setAnchorPoint({0.f, 0.5f});
    caption->setPosition({44.f, 11.f});
    summary->addChild(caption, 1);

    m_statusLabel = CCLabelBMFont::create("", "bigFont.fnt");
    m_statusLabel->setScale(0.32f);
    m_statusLabel->setAnchorPoint({1.f, 0.5f});
    m_statusLabel->setPosition({kInnerW - 10.f, kSummaryH * 0.5f});
    m_statusLabel->setColor(kGoldAccent);
    summary->addChild(m_statusLabel, 1);

    // Band 2: Search Toolbar
    auto* toolbarMenu = ui::makeZeroMenu();
    m_mainLayer->addChild(toolbarMenu, 6);

    m_searchInput = TextInput::create(kSearchInputW / kInputScale, "Search emote...", "bigFont.fnt");
    if (m_searchInput) {
        m_searchInput->setScale(kInputScale);
        m_searchInput->setCommonFilter(CommonFilter::Any);
        m_searchInput->setMaxCharCount(32);
        m_searchInput->setPosition({kLeftX + kSearchInputW * 0.5f, kToolbarY});
        m_searchInput->setCallback(paimon::ui::safeTextInputCallback<CustomBadgePickerPopup>(
            this, &CustomBadgePickerPopup::onSearchChanged));
        WeakRef<CustomBadgePickerPopup> selfRef = this;
        m_searchInput->setEnterCallback([selfRef](std::string const&) {
            if (auto self = selfRef.lock()) self->onSearchSubmit();
        });
        m_mainLayer->addChild(m_searchInput, 4);
    }

    CCMenuItemSpriteExtra* searchBtn = nullptr;
    if (auto* findSpr = paimon::SpriteHelper::safeCreateWithFrameName("gj_findBtn_001.png")) {
        searchBtn = CCMenuItemExt::createSpriteExtra(findSpr, [this](CCMenuItemSpriteExtra*) {
            onSearchSubmit();
        });
        float const scale = 22.f / std::max(1.f, findSpr->getContentHeight());
        searchBtn->setScale(scale);
        searchBtn->m_baseScale = scale;
    } else {
        searchBtn = ui::makeButton("Go", [this] { onSearchSubmit(); },
            ui::Btn::Green, kSearchBtnW, 0.70f, "goldFont.fnt");
    }
    searchBtn->setPosition({kSearchBtnX, kToolbarY});
    toolbarMenu->addChild(searchBtn);

    // Band 3: Native Emote Grid (364 x 134 at {28, 42})
    auto* listBg = CCLayerColor::create(kListColor, kInnerW, kGridH);
    listBg->setPosition({kLeftX, kGridY});
    m_mainLayer->addChild(listBg, 2);

    m_scroll = geode::ScrollLayer::create({kInnerW, kGridH});
    if (m_scroll) m_scroll->setAnchorPoint({0.f, 0.f});
    m_scroll->setPosition({kLeftX, kGridY});
    m_mainLayer->addChild(m_scroll, 3);

    m_contentNode = CCNode::create();
    m_contentNode->setContentSize({kInnerW, kGridH});
    m_scroll->m_contentLayer->setContentSize({kInnerW, kGridH});
    m_scroll->m_contentLayer->addChild(m_contentNode);

    float const gridMidY = kGridY + kGridH * 0.5f;
    if (auto* borders = ListBorders::create()) {
        borders->setContentSize({kInnerW, kGridH});
        borders->setPosition({kPopupW * 0.5f, gridMidY});
        m_mainLayer->addChild(borders, 5);
    }

    m_spinner = LoadingSpinner::create(28.f);
    m_spinner->setPosition({kPopupW * 0.5f, gridMidY});
    m_spinner->setVisible(false);
    m_mainLayer->addChild(m_spinner, 8);

    m_emptyLabel = CCLabelBMFont::create("", "bigFont.fnt");
    m_emptyLabel->setScale(0.38f);
    m_emptyLabel->setPosition({kPopupW * 0.5f, gridMidY});
    m_emptyLabel->setVisible(false);
    m_mainLayer->addChild(m_emptyLabel, 8);

    // Band 4: Footer
    m_countLabel = CCLabelBMFont::create("", "goldFont.fnt");
    m_countLabel->setScale(0.42f);
    m_countLabel->setAnchorPoint({0.f, 0.5f});
    m_countLabel->setPosition({kLeftX + 4.f, kFooterY});
    m_mainLayer->addChild(m_countLabel, 6);

    auto* footerMenu = ui::makeZeroMenu();
    m_mainLayer->addChild(footerMenu, 6);

    m_clearBtn = ui::makeButton(
        "Clear Badge",
        [this] { onClearBadge(); },
        ui::Btn::Red, 0.f, 0.65f, "goldFont.fnt"
    );
    m_clearBtn->setID("clear-badge-btn"_spr);
    m_clearBtn->setPosition({
        kLeftX + kInnerW - m_clearBtn->getScaledContentSize().width * 0.5f,
        kFooterY
    });
    footerMenu->addChild(m_clearBtn);

    updateSummary();

    auto& service = EmoteService::get();
    if (service.isLoaded()) {
        buildEmoteGrid(service.getStaticEmotes());
    } else {
        if (m_spinner) m_spinner->setVisible(true);
        if (m_statusLabel) {
            m_statusLabel->setString("Loading...");
            m_statusLabel->setColor(kGoldAccent);
        }
        WeakRef<CustomBadgePickerPopup> safeRef = this;
        service.fetchAllEmotes([safeRef](bool) {
            Loader::get()->queueInMainThread([safeRef]() {
                if (paimon::isRuntimeShuttingDown()) return;
                auto self = safeRef.lock();
                if (!self || !self->getParent()) return;
                if (self->m_spinner) self->m_spinner->setVisible(false);
                if (self->m_statusLabel) self->m_statusLabel->setString("");
                self->updateCurrentPreview();
                self->buildEmoteGrid(EmoteService::get().getStaticEmotes());
            });
        });
    }

    this->setZOrder(10600);
    this->setID("custom-badge-picker-popup"_spr);
    paimon::markDynamicPopup(this);
    return true;
}

void CustomBadgePickerPopup::onClose(CCObject* sender) {
    paimon::ui::detachGeodeTextInputsRecursive(this);
    m_searchInput = nullptr;
    PaimonPopup::onClose(sender);
}

void CustomBadgePickerPopup::updateSummary() {
    if (m_currentLabel) {
        if (m_currentBadge.empty()) {
            m_currentLabel->setString("None");
            m_currentLabel->setColor(ui::palette::muted);
        } else {
            m_currentLabel->setString((":" + m_currentBadge + ":").c_str());
            m_currentLabel->setColor(kGoldAccent);
        }
        m_currentLabel->setScale(0.42f);
        ui::shrinkLabelToFit(m_currentLabel, 195.f);
    }

    setNativeButtonEnabled(m_clearBtn, !m_currentBadge.empty(), ui::Btn::Red);
    updateCurrentPreview();
}

void CustomBadgePickerPopup::updateCurrentPreview() {
    if (!m_currentPreviewNode) return;
    m_currentPreviewNode->removeAllChildren();

    auto const boxSize = m_currentPreviewNode->getContentSize();
    if (m_currentBadge.empty()) {
        if (auto* star = paimon::SpriteHelper::safeCreateWithFrameName("GJ_starsIcon_001.png")) {
            float const dim = std::max(star->getContentWidth(), star->getContentHeight());
            if (dim > 0.f) star->setScale(16.f / dim);
            star->setOpacity(110);
            star->setPosition(boxSize * 0.5f);
            m_currentPreviewNode->addChild(star);
        }
        return;
    }

    auto info = EmoteService::get().getEmoteByName(m_currentBadge);
    if (!info) {
        auto* tag = CCLabelBMFont::create(shortFallbackTag(m_currentBadge).c_str(), "bigFont.fnt");
        tag->setScale(0.32f);
        tag->setColor(kGoldAccent);
        tag->setPosition(boxSize * 0.5f);
        m_currentPreviewNode->addChild(tag);
        return;
    }

    WeakRef<CustomBadgePickerPopup> weakSelf = this;
    std::string expectedBadge = m_currentBadge;
    EmoteCache::get().loadEmote(*info,
        [weakSelf, expectedBadge](CCTexture2D* tex, bool, std::vector<uint8_t> const&) {
            Ref<CCTexture2D> textureRef = tex;
            Loader::get()->queueInMainThread([weakSelf, expectedBadge, textureRef]() {
                if (paimon::isRuntimeShuttingDown()) return;
                auto self = weakSelf.lock();
                if (!self || !self->getParent() || !self->m_currentPreviewNode) return;
                if (self->m_currentBadge != expectedBadge) return;
                self->m_currentPreviewNode->removeAllChildren();
                auto const sz = self->m_currentPreviewNode->getContentSize();
                if (textureRef) {
                    if (auto* spr = CCSprite::createWithTexture(textureRef.data())) {
                        float const maxD = std::max(spr->getContentSize().width, spr->getContentSize().height);
                        if (maxD > 0.f) spr->setScale(22.f / maxD);
                        spr->setPosition(sz * 0.5f);
                        self->m_currentPreviewNode->addChild(spr);
                        return;
                    }
                }
                auto* tag = CCLabelBMFont::create(shortFallbackTag(expectedBadge).c_str(), "bigFont.fnt");
                tag->setScale(0.30f);
                tag->setColor(ui::palette::muted);
                tag->setPosition(sz * 0.5f);
                self->m_currentPreviewNode->addChild(tag);
            });
        });
}

void CustomBadgePickerPopup::buildEmoteGrid(std::vector<EmoteInfo> const& emotes) {
    if (!m_contentNode || !m_scroll) return;
    m_contentNode->removeAllChildren();

    auto const qLower = lowercase(trimString(m_query));
    std::vector<EmoteInfo const*> filtered;
    filtered.reserve(emotes.size());
    for (auto const& e : emotes) {
        if (!qLower.empty()) {
            if (lowercase(e.name).find(qLower) == std::string::npos) {
                continue;
            }
        }
        filtered.push_back(&e);
    }

    if (m_countLabel) {
        if (emotes.empty()) {
            m_countLabel->setString("0 Emotes");
        } else if (filtered.size() != emotes.size()) {
            m_countLabel->setString(fmt::format("{} of {} Emotes", filtered.size(), emotes.size()).c_str());
        } else {
            m_countLabel->setString(emotes.size() == 1
                ? "1 Emote"
                : fmt::format("{} Emotes", emotes.size()).c_str());
        }
        m_countLabel->setScale(0.42f);
        float const clearW = m_clearBtn ? m_clearBtn->getScaledContentSize().width + 12.f : 96.f;
        ui::shrinkLabelToFit(m_countLabel, std::max(60.f, kInnerW - clearW - 4.f));
    }

    float const gridW = m_scroll->getContentSize().width;
    float const scrollH = m_scroll->getContentSize().height;

    if (filtered.empty()) {
        m_contentNode->setContentSize({gridW, scrollH});
        m_scroll->m_contentLayer->setContentSize({gridW, scrollH});
        if (m_emptyLabel) {
            m_emptyLabel->setVisible(true);
            m_emptyLabel->setString(emotes.empty()
                ? "No emotes available"
                : "No emotes match this search.");
            m_emptyLabel->setScale(0.38f);
            ui::shrinkLabelToFit(m_emptyLabel, kInnerW - 24.f);
        }
        return;
    }

    if (m_emptyLabel) m_emptyLabel->setVisible(false);

    int const cols = std::max(1, static_cast<int>((gridW - kPadX * 2.f + kCellGap) / (kCellSize + kCellGap)));
    int const rows = (static_cast<int>(filtered.size()) + cols - 1) / cols;
    float const contentH = kPadY * 2.f + static_cast<float>(rows) * kCellSize
        + static_cast<float>(std::max(0, rows - 1)) * kCellGap;
    float const totalH = std::max(contentH, scrollH);

    m_contentNode->setContentSize({gridW, totalH});
    m_scroll->m_contentLayer->setContentSize({gridW, totalH});

    float const rowSpan = static_cast<float>(cols) * kCellSize + static_cast<float>(cols - 1) * kCellGap;
    float const startX = (gridW - rowSpan) * 0.5f + kCellSize * 0.5f;

    auto* gridMenu = ui::makeZeroMenu();
    gridMenu->setContentSize({gridW, totalH});
    m_contentNode->addChild(gridMenu);

    for (size_t i = 0; i < filtered.size(); ++i) {
        auto const& emote = *filtered[i];
        int const col = static_cast<int>(i % static_cast<size_t>(cols));
        int const row = static_cast<int>(i / static_cast<size_t>(cols));
        float const x = startX + static_cast<float>(col) * (kCellSize + kCellGap);
        float const y = totalH - kPadY - kCellSize * 0.5f - static_cast<float>(row) * (kCellSize + kCellGap);

        bool const isSelected = (emote.name == m_currentBadge);

        auto* container = CCNode::create();
        container->setContentSize({kCellSize, kCellSize});

        auto* slotInset = ui::makeInset({kCellSize, kCellSize}, isSelected ? 135 : 85);
        slotInset->setPosition({0.f, 0.f});
        container->addChild(slotInset, 0);

        if (isSelected) {
            if (auto* ring = paimon::SpriteHelper::safeCreateWithFrameName("GJ_select_001.png")) {
                float const dim = std::max(ring->getContentWidth(), ring->getContentHeight());
                if (dim > 0.f) ring->setScale(42.f / dim);
                ring->setPosition({kCellSize * 0.5f, kCellSize * 0.5f});
                container->addChild(ring, 4);
            } else {
                auto* hi = ui::makeInset({kCellSize - 2.f, kCellSize - 2.f}, 60, kGoldAccent);
                hi->setPosition({1.f, 1.f});
                container->addChild(hi, 1);
            }
        }

        auto* ph = CCLabelBMFont::create("...", "bigFont.fnt");
        ph->setScale(0.28f);
        ph->setOpacity(150);
        ph->setPosition({kCellSize * 0.5f, kCellSize * 0.5f});
        ph->setID("paimon-badge-placeholder"_spr);
        container->addChild(ph, 2);

        std::string emoteName = emote.name;
        WeakRef<CustomBadgePickerPopup> selfRef = this;
        auto* btn = CCMenuItemExt::createSpriteExtra(
            container,
            [selfRef, emoteName](CCMenuItemSpriteExtra*) {
                if (auto self = selfRef.lock()) self->onSaveBadge(emoteName);
            }
        );
        btn->setPosition({x, y});
        btn->setSizeMult(0.97f);
        gridMenu->addChild(btn);

        EmoteInfo emoteCopy = emote;
        WeakRef<CCMenuItemSpriteExtra> weakBtn = btn;

        EmoteCache::get().loadEmote(emoteCopy,
            [weakBtn, emoteName](CCTexture2D* tex, bool, std::vector<uint8_t> const&) {
                Ref<CCTexture2D> textureRef = tex;
                Loader::get()->queueInMainThread([weakBtn, emoteName, textureRef]() {
                    if (paimon::isRuntimeShuttingDown()) return;
                    auto btnRef = weakBtn.lock();
                    if (!btnRef || !btnRef->getParent()) return;
                    auto* cont = btnRef->getNormalImage();
                    if (!cont) return;

                    if (textureRef) {
                        auto* spr = CCSprite::createWithTexture(textureRef.data());
                        if (spr) {
                            float const maxD = std::max(
                                spr->getContentSize().width,
                                spr->getContentSize().height);
                            if (maxD > 0.f) {
                                spr->setScale((kCellSize - 8.f) / maxD);
                            }
                            spr->setPosition({kCellSize * 0.5f, kCellSize * 0.5f});
                            cont->addChild(spr, 3);
                            if (auto* p = cont->getChildByID("paimon-badge-placeholder"_spr)) {
                                p->setVisible(false);
                            }
                            return;
                        }
                    }

                    if (auto* p = typeinfo_cast<CCLabelBMFont*>(
                            cont->getChildByID("paimon-badge-placeholder"_spr))) {
                        p->setString(shortFallbackTag(emoteName).c_str());
                        p->setScale(0.28f);
                        p->setOpacity(155);
                        p->setVisible(true);
                    }
                });
            });
    }

    m_scroll->moveToTop();
}

void CustomBadgePickerPopup::onSearchChanged(std::string const& text) {
    m_query = trimString(text);
    if (EmoteService::get().isLoaded()) {
        buildEmoteGrid(EmoteService::get().getStaticEmotes());
    }
}

void CustomBadgePickerPopup::onSearchSubmit() {
    if (m_searchInput) {
        m_query = trimString(m_searchInput->getString());
    }
    if (EmoteService::get().isLoaded()) {
        buildEmoteGrid(EmoteService::get().getStaticEmotes());
    }
}

void CustomBadgePickerPopup::onClearBadge() {
    onSaveBadge("");
}

void CustomBadgePickerPopup::onSaveBadge(std::string const& emoteName) {
    if (m_statusLabel) {
        m_statusLabel->setString("Saving...");
        m_statusLabel->setColor(kGoldAccent);
    }
    int const accountID = m_accountID;

    if (emoteName.empty()) {
        Ref<CustomBadgePickerPopup> self = this;
        CustomBadgeService::get().clearBadge(accountID,
            [self](bool success, std::string const& msg) {
                if (!self->getParent()) return;
                if (success) {
                    self->m_currentBadge = "";
                    self->updateSummary();
                    if (self->m_statusLabel) {
                        self->m_statusLabel->setString("Badge cleared!");
                        self->m_statusLabel->setColor(kGreenStatus);
                    }
                    if (self->m_onSelect) self->m_onSelect("");
                    self->buildEmoteGrid(EmoteService::get().getStaticEmotes());
                } else {
                    if (self->m_statusLabel) {
                        self->m_statusLabel->setString("Error!");
                        self->m_statusLabel->setColor(kRedStatus);
                    }
                    log::warn("[CustomBadge] clear failed: {}", msg);
                }
            });
    } else {
        Ref<CustomBadgePickerPopup> self = this;
        CustomBadgeService::get().setBadge(accountID, emoteName,
            [self, emoteName](bool success, std::string const& msg) {
                if (!self->getParent()) return;
                if (success) {
                    self->m_currentBadge = emoteName;
                    self->updateSummary();
                    if (self->m_statusLabel) {
                        self->m_statusLabel->setString("Saved!");
                        self->m_statusLabel->setColor(kGreenStatus);
                    }
                    if (self->m_onSelect) self->m_onSelect(emoteName);
                    self->buildEmoteGrid(EmoteService::get().getStaticEmotes());
                } else {
                    if (self->m_statusLabel) {
                        self->m_statusLabel->setString("Error saving!");
                        self->m_statusLabel->setColor(kRedStatus);
                    }
                    log::warn("[CustomBadge] set failed: {}", msg);
                }
            });
    }
}
