#include "CopiedIconsPopup.hpp"

#include "CopyIconsPopup.hpp"
#include "IconSetPreview.hpp"
#include "IconSetRow.hpp"
#include "MyIconSetsPopup.hpp"
#include "../IconCopyStore.hpp"
#include "../IconPresetStore.hpp"
#include "../hooks/IconCopyGarageGlue.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/binding/GJAccountManager.hpp>
#include <Geode/binding/ProfilePage.hpp>
#include <Geode/ui/General.hpp>

#include <algorithm>
#include <cctype>
#include <vector>

using namespace geode::prelude;

namespace paimon::iconcopy {

namespace {

namespace ui = paimon::ui;

constexpr float kPopupW = 460.f;
constexpr float kPopupH = 300.f;
constexpr float kListW = 384.f;
constexpr float kListH = 141.f;
constexpr float kListY = 41.f;
constexpr float kLeftX = (kPopupW - kListW) * 0.5f;
constexpr float kSummaryH = 38.f;
constexpr float kSummaryY = 223.f;
constexpr float kToolbarY = 203.f;
constexpr float kFooterY = 22.f;

// Toolbar spans [kLeftX, kLeftX + kListW] flush left-to-right:
// searchInput (248) + 5 + searchBtn (21) + 8 + mySetsBtn (102) = 384
constexpr float kInputScale = 0.75f;
constexpr float kSearchInputW = 248.f;
constexpr float kSearchBtnW = 21.f;
constexpr float kMySetsBtnW = 102.f;
constexpr float kToolbarBtnScale = 0.70f;
constexpr float kSearchBtnX = kLeftX + kSearchInputW + 5.f + kSearchBtnW * 0.5f;
constexpr float kMySetsBtnX = kLeftX + kListW - kMySetsBtnW * 0.5f;

constexpr ccColor4B kListColor{191, 114, 62, 255};
constexpr ccColor3B kAccentColor{95, 230, 255};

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

// read where the button sits before the touch handler tears anything down: the
// mod's entrance animation grows the new card out of it.
void openMySets(CCNode* button) {
    CCPoint origin{-1.f, -1.f};
    if (button && button->getParent()) {
        origin = button->getParent()->convertToWorldSpace(button->getPosition());
    }
    Loader::get()->queueInMainThread([origin] {
        if (paimon::isRuntimeShuttingDown()) return;
        auto* popup = MyIconSetsPopup::create();
        if (!popup) return;
        if (origin.x >= 0.f) paimon::storeButtonOrigin(origin);
        popup->show();
    });
}

}  // anonymous namespace

CopiedIconsPopup* CopiedIconsPopup::create() {
    auto* popup = new CopiedIconsPopup();
    if (popup->init()) {
        popup->autorelease();
        return popup;
    }
    delete popup;
    return nullptr;
}

bool CopiedIconsPopup::init() {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;

    this->setTitle("Copied Icons");
    this->setID("copied-icons-popup"_spr);
    this->addInfoButton("Copied Icons",
        "Icon sets you copied from other players. <cg>Use</c> wears a set, "
        "<cy>Icons</c> previews it, and <cj>My Sets</c> opens the sets you saved yourself.");
    paimon::markDynamicPopup(this);

    // Summary inset: current player cube + copied count on left, saved My Sets count on right
    auto* summary = CCNode::create();
    summary->setAnchorPoint({0.f, 0.f});
    summary->setContentSize({kListW, kSummaryH});
    summary->setPosition({kLeftX, kSummaryY});
    summary->addChild(ui::makeInset({kListW, kSummaryH}, 80), -1);
    m_mainLayer->addChild(summary, 2);

    if (auto* cube = makePreview(currentPlayerSet(), IconType::Cube, 22.f)) {
        cube->setPosition({22.f, kSummaryH * 0.5f});
        summary->addChild(cube);
    }

    m_totalLabel = CCLabelBMFont::create("0", "bigFont.fnt");
    m_totalLabel->setScale(0.50f);
    m_totalLabel->setColor(kAccentColor);
    m_totalLabel->setAnchorPoint({0.f, 0.5f});
    m_totalLabel->setPosition({42.f, 25.f});
    summary->addChild(m_totalLabel);

    auto* caption = CCLabelBMFont::create("Copied Icon Sets", "goldFont.fnt");
    caption->setScale(0.38f);
    caption->setAnchorPoint({0.f, 0.5f});
    caption->setPosition({42.f, 11.f});
    summary->addChild(caption);

    m_presetsLabel = CCLabelBMFont::create("", "bigFont.fnt");
    m_presetsLabel->setScale(0.34f);
    m_presetsLabel->setColor({255, 255, 255});
    m_presetsLabel->setAnchorPoint({1.f, 0.5f});
    m_presetsLabel->setPosition({kListW - 10.f, kSummaryH * 0.5f});
    summary->addChild(m_presetsLabel);

    if (auto* folder = paimon::SpriteHelper::safeCreateWithFrameName("gj_folderBtn_001.png")) {
        float const scale = 16.f / std::max(1.f, folder->getContentHeight());
        folder->setScale(scale);
        folder->setAnchorPoint({1.f, 0.5f});
        folder->setPosition({kListW - 10.f, kSummaryH * 0.5f});
        folder->setTag(99);
        summary->addChild(folder);
    }

    // Toolbar: search input + search icon + My Sets button
    auto* toolbarMenu = ui::makeZeroMenu();
    m_mainLayer->addChild(toolbarMenu, 6);

    m_searchInput = TextInput::create(kSearchInputW / kInputScale, "Search player...", "bigFont.fnt");
    if (m_searchInput) {
        m_searchInput->setScale(kInputScale);
        m_searchInput->setCommonFilter(CommonFilter::Any);
        m_searchInput->setMaxCharCount(32);
        m_searchInput->setPosition({kLeftX + kSearchInputW * 0.5f, kToolbarY});
        m_searchInput->setCallback(paimon::ui::safeTextInputCallback<CopiedIconsPopup>(
            this, &CopiedIconsPopup::onSearchChanged));
        WeakRef<CopiedIconsPopup> selfRef = this;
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
            ui::Btn::Green, kSearchBtnW, kToolbarBtnScale, "goldFont.fnt");
    }
    searchBtn->setPosition({kSearchBtnX, kToolbarY});
    toolbarMenu->addChild(searchBtn);

    auto* mySetsBtn = ui::makeButton(
        "My Sets",
        [] {},
        ui::Btn::Cyan, kMySetsBtnW, kToolbarBtnScale, "goldFont.fnt"
    );
    mySetsBtn->setID("my-icon-sets-button"_spr);
    mySetsBtn->setPosition({kMySetsBtnX, kToolbarY});
    if (auto* spr = mySetsBtn->getNormalImage()) {
        auto* wrapped = CCMenuItemExt::createSpriteExtra(spr, [](CCMenuItemSpriteExtra* sender) {
            openMySets(sender);
        });
        wrapped->setID("my-icon-sets-button"_spr);
        wrapped->setScale(mySetsBtn->getScale());
        wrapped->m_baseScale = mySetsBtn->m_baseScale;
        wrapped->setPosition({kMySetsBtnX, kToolbarY});
        mySetsBtn = wrapped;
    }
    toolbarMenu->addChild(mySetsBtn);

    // List background + ListBorders
    auto* listBg = CCLayerColor::create(kListColor, kListW, kListH);
    listBg->setPosition({kLeftX, kListY});
    m_mainLayer->addChild(listBg, 2);

    float const listMidY = kListY + kListH * 0.5f;
    if (auto* borders = ListBorders::create()) {
        borders->setContentSize({kListW, kListH});
        borders->setPosition({kLeftX + kListW * 0.5f, listMidY});
        m_mainLayer->addChild(borders, 5);
    }

    m_statusLabel = CCLabelBMFont::create("", "bigFont.fnt");
    m_statusLabel->setScale(0.40f);
    m_statusLabel->setPosition({kPopupW * 0.5f, listMidY});
    m_mainLayer->addChild(m_statusLabel, 8);

    // Footer: count left, Clear All right
    auto* footerMenu = ui::makeZeroMenu();
    m_mainLayer->addChild(footerMenu, 6);

    m_countLabel = CCLabelBMFont::create("", "goldFont.fnt");
    m_countLabel->setScale(0.45f);
    m_countLabel->setAnchorPoint({0.f, 0.5f});
    m_countLabel->setPosition({kLeftX + 4.f, kFooterY});
    m_mainLayer->addChild(m_countLabel, 6);

    m_clearBtn = ui::makeButton(
        "Clear All",
        [this] { onClearAll(); },
        ui::Btn::Red, 0.f, 0.65f, "goldFont.fnt"
    );
    m_clearBtn->setID("clear-all-button"_spr);
    m_clearBtn->setPosition({
        kLeftX + kListW - m_clearBtn->getScaledContentSize().width * 0.5f,
        kFooterY
    });
    footerMenu->addChild(m_clearBtn);

    rebuild();
    return true;
}

void CopiedIconsPopup::onClose(CCObject* sender) {
    paimon::ui::detachGeodeTextInputsRecursive(this);
    m_searchInput = nullptr;
    PaimonPopup::onClose(sender);
}

void CopiedIconsPopup::rebuild() {
    auto const& sets = entries();
    auto const qLower = lowercase(trimString(m_query));

    std::vector<IconSet const*> visible;
    visible.reserve(sets.size());
    for (auto const& set : sets) {
        if (!qLower.empty()) {
            if (lowercase(set.label()).find(qLower) == std::string::npos) {
                continue;
            }
        }
        visible.push_back(&set);
    }

    if (m_totalLabel) {
        m_totalLabel->setString(std::to_string(sets.size()).c_str());
        m_totalLabel->setScale(0.50f);
        ui::shrinkLabelToFit(m_totalLabel, 110.f);
    }

    if (m_presetsLabel) {
        m_presetsLabel->setString(fmt::format("{} My Sets", presets().size()).c_str());
        m_presetsLabel->setScale(0.34f);
        ui::shrinkLabelToFit(m_presetsLabel, 130.f);
        if (auto* summary = m_presetsLabel->getParent()) {
            if (auto* folder = summary->getChildByTag(99)) {
                folder->setPositionX(
                    m_presetsLabel->getPositionX() - m_presetsLabel->getScaledContentSize().width - 6.f
                );
            }
        }
    }

    if (m_countLabel) {
        if (sets.empty()) {
            m_countLabel->setString("0 copied sets");
        } else if (visible.size() != sets.size()) {
            m_countLabel->setString(fmt::format("{} of {} sets", visible.size(), sets.size()).c_str());
        } else {
            m_countLabel->setString(sets.size() == 1
                ? "1 copied set"
                : fmt::format("{} copied sets", sets.size()).c_str());
        }
        m_countLabel->setScale(0.45f);
        float const clearW = m_clearBtn ? m_clearBtn->getScaledContentSize().width + 12.f : 90.f;
        ui::shrinkLabelToFit(m_countLabel, std::max(60.f, kListW - clearW - 4.f));
    }

    setNativeButtonEnabled(m_clearBtn, !sets.empty(), ui::Btn::Red);

    if (m_listView) {
        m_listView->removeFromParent();
        m_listView = nullptr;
    }

    auto* rows = CCArray::create();
    for (auto const* ptr : visible) {
        if (auto* row = makeRow(*ptr, kListW)) {
            rows->addObject(row);
        }
    }

    m_listView = ListView::create(rows, kRowHeight, kListW, kListH);
    if (m_listView) {
        m_listView->setPosition({kLeftX, kListY});
        m_mainLayer->addChild(m_listView, 3);
    }

    if (m_statusLabel) {
        if (visible.empty()) {
            m_statusLabel->setVisible(true);
            m_statusLabel->setString(sets.empty()
                ? "Nothing copied yet"
                : "No sets match this search.");
            m_statusLabel->setScale(0.40f);
            ui::shrinkLabelToFit(m_statusLabel, kListW - 30.f);
        } else {
            m_statusLabel->setVisible(false);
        }
    }
}

CCNode* CopiedIconsPopup::makeRow(IconSet const& set, float width) {
    WeakRef<CopiedIconsPopup> self = this;

    std::vector<CCMenuItemSpriteExtra*> buttons;
    buttons.push_back(makeRowTextButton("Use", ui::Btn::Green, 44.f, [self, set] {
        if (auto popup = self.lock()) popup->use(set);
    }));
    buttons.push_back(makeRowTextButton("Icons", ui::Btn::Gray, 52.f, [self, set] {
        if (auto popup = self.lock()) popup->showIcons(set);
    }));

    if (set.accountID > 0) {
        int const accountID = set.accountID;
        if (auto* prof = makeRowIconButton("GJ_profileButton_001.png", [accountID] {
                Loader::get()->queueInMainThread([accountID] {
                    if (paimon::isRuntimeShuttingDown()) return;
                    int const ownID = GJAccountManager::get() ? GJAccountManager::get()->m_accountID : 0;
                    if (auto* page = ProfilePage::create(accountID, ownID == accountID)) page->show();
                });
            })) {
            buttons.push_back(prof);
        }
    }

    if (auto* trash = makeRowIconButton("GJ_trashBtn_001.png", [self, set] {
            if (auto popup = self.lock()) popup->erase(set);
        })) {
        buttons.push_back(trash);
    }

    return makeSetRow(set, formatSetDate(set.copiedAt), width, buttons);
}

void CopiedIconsPopup::onSearchChanged(std::string const& text) {
    m_query = trimString(text);
    rebuild();
}

void CopiedIconsPopup::onSearchSubmit() {
    if (m_searchInput) {
        m_query = trimString(m_searchInput->getString());
    }
    rebuild();
}

void CopiedIconsPopup::use(IconSet const& set) {
    iconcopy::apply(set);
    garage::refreshVisibleGarage();
    PaimonNotify::show(fmt::format("Now using {}'s icons", set.label()),
                       NotificationIcon::Success);
    this->onClose(nullptr);
}

void CopiedIconsPopup::showIcons(IconSet const& set) {
    Loader::get()->queueInMainThread([set] {
        if (paimon::isRuntimeShuttingDown()) return;
        if (auto* popup = CopyIconsPopup::create(set, true)) popup->show();
    });
}

void CopiedIconsPopup::erase(IconSet const& set) {
    iconcopy::removeUser(set);
    queueRebuild();
}

void CopiedIconsPopup::onClearAll() {
    if (entries().empty()) return;

    WeakRef<CopiedIconsPopup> self = this;
    geode::createQuickPopup(
        "Clear All",
        "Remove <cr>every</c> copied icon set?",
        "Cancel", "Clear",
        [self](FLAlertLayer*, bool confirmed) {
            if (!confirmed) return;
            iconcopy::clear();
            if (auto popup = self.lock()) popup->queueRebuild();
        });
}

// rebuilding tears down the buttons we are being called from, so wait until the
// touch dispatcher is done with them.
void CopiedIconsPopup::queueRebuild() {
    WeakRef<CopiedIconsPopup> self = this;
    Loader::get()->queueInMainThread([self] {
        if (paimon::isRuntimeShuttingDown()) return;
        if (auto popup = self.lock()) popup->rebuild();
    });
}

}  // namespace paimon::iconcopy
