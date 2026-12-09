#include "MyIconSetsPopup.hpp"

#include "CopyIconsPopup.hpp"
#include "IconSetNamePopup.hpp"
#include "IconSetPreview.hpp"
#include "IconSetRow.hpp"
#include "../IconPresetStore.hpp"
#include "../hooks/IconCopyGarageGlue.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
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
// searchInput (234) + 5 + searchBtn (21) + 8 + saveNowBtn (116) = 384
constexpr float kInputScale = 0.75f;
constexpr float kSearchInputW = 234.f;
constexpr float kSearchBtnW = 21.f;
constexpr float kSaveBtnW = 116.f;
constexpr float kToolbarBtnScale = 0.70f;
constexpr float kSearchBtnX = kLeftX + kSearchInputW + 5.f + kSearchBtnW * 0.5f;
constexpr float kSaveBtnX = kLeftX + kListW - kSaveBtnW * 0.5f;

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

// naming happens next frame: the button that asked for it is still being
// handled by the touch dispatcher right now.
void askName(char const* title, std::string initial, IconSetNamePopup::Callback onConfirm) {
    Loader::get()->queueInMainThread(
        [title, initial = std::move(initial), onConfirm = std::move(onConfirm)]() mutable {
            if (paimon::isRuntimeShuttingDown()) return;
            auto* popup = IconSetNamePopup::create(title, std::move(initial), std::move(onConfirm));
            if (popup) popup->show();
        });
}

}  // anonymous namespace

MyIconSetsPopup* MyIconSetsPopup::create() {
    auto* popup = new MyIconSetsPopup();
    if (popup->init()) {
        popup->autorelease();
        return popup;
    }
    delete popup;
    return nullptr;
}

bool MyIconSetsPopup::init() {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;

    this->setTitle("My Icon Sets");
    this->setID("my-icon-sets-popup"_spr);
    this->addInfoButton("My Icon Sets",
        "Icon sets you saved from your own account. Press <cg>Save Now</c> to save what you are "
        "wearing now. <cg>Use</c> wears a set, <cy>Icons</c> previews it.");
    paimon::markDynamicPopup(this);

    // Summary inset: current cube + saved count on left, slot capacity on right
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

    auto* caption = CCLabelBMFont::create("My Saved Icon Sets", "goldFont.fnt");
    caption->setScale(0.38f);
    caption->setAnchorPoint({0.f, 0.5f});
    caption->setPosition({42.f, 11.f});
    summary->addChild(caption);

    m_slotsSummaryLabel = CCLabelBMFont::create("", "bigFont.fnt");
    m_slotsSummaryLabel->setScale(0.34f);
    m_slotsSummaryLabel->setColor({255, 255, 255});
    m_slotsSummaryLabel->setAnchorPoint({1.f, 0.5f});
    m_slotsSummaryLabel->setPosition({kListW - 10.f, kSummaryH * 0.5f});
    summary->addChild(m_slotsSummaryLabel);

    // Toolbar: search input + search icon + Save Now button
    auto* toolbarMenu = ui::makeZeroMenu();
    m_mainLayer->addChild(toolbarMenu, 6);

    m_searchInput = TextInput::create(kSearchInputW / kInputScale, "Search saved set...", "bigFont.fnt");
    if (m_searchInput) {
        m_searchInput->setScale(kInputScale);
        m_searchInput->setCommonFilter(CommonFilter::Any);
        m_searchInput->setMaxCharCount(32);
        m_searchInput->setPosition({kLeftX + kSearchInputW * 0.5f, kToolbarY});
        m_searchInput->setCallback(paimon::ui::safeTextInputCallback<MyIconSetsPopup>(
            this, &MyIconSetsPopup::onSearchChanged));
        WeakRef<MyIconSetsPopup> selfRef = this;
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

    auto* saveNowBtn = ui::makeButton(
        "Save Now",
        [this] { onAdd(); },
        ui::Btn::Green, kSaveBtnW, kToolbarBtnScale, "goldFont.fnt"
    );
    saveNowBtn->setID("save-current-button"_spr);
    saveNowBtn->setPosition({kSaveBtnX, kToolbarY});
    toolbarMenu->addChild(saveNowBtn);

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

    // Footer: count left, capacity right
    m_countLabel = CCLabelBMFont::create("", "goldFont.fnt");
    m_countLabel->setScale(0.45f);
    m_countLabel->setAnchorPoint({0.f, 0.5f});
    m_countLabel->setPosition({kLeftX + 4.f, kFooterY});
    m_mainLayer->addChild(m_countLabel, 6);

    m_capacityLabel = CCLabelBMFont::create("", "bigFont.fnt");
    m_capacityLabel->setScale(0.30f);
    m_capacityLabel->setColor(ui::palette::muted);
    m_capacityLabel->setAnchorPoint({1.f, 0.5f});
    m_capacityLabel->setPosition({kLeftX + kListW - 4.f, kFooterY});
    m_mainLayer->addChild(m_capacityLabel, 6);

    rebuild();
    return true;
}

void MyIconSetsPopup::onClose(CCObject* sender) {
    paimon::ui::detachGeodeTextInputsRecursive(this);
    m_searchInput = nullptr;
    PaimonPopup::onClose(sender);
}

void MyIconSetsPopup::rebuild() {
    auto const& saved = presets();
    auto const qLower = lowercase(trimString(m_query));

    std::vector<IconPreset const*> visible;
    visible.reserve(saved.size());
    for (auto const& preset : saved) {
        if (!qLower.empty()) {
            if (lowercase(preset.name()).find(qLower) == std::string::npos) {
                continue;
            }
        }
        visible.push_back(&preset);
    }

    if (m_totalLabel) {
        m_totalLabel->setString(std::to_string(saved.size()).c_str());
        m_totalLabel->setScale(0.50f);
        ui::shrinkLabelToFit(m_totalLabel, 110.f);
    }

    if (m_slotsSummaryLabel) {
        m_slotsSummaryLabel->setString(fmt::format("{} / {} slots", saved.size(), kMaxPresets).c_str());
        m_slotsSummaryLabel->setScale(0.34f);
        ui::shrinkLabelToFit(m_slotsSummaryLabel, 130.f);
    }

    if (m_capacityLabel) {
        m_capacityLabel->setString(fmt::format("{} / {} slots", saved.size(), kMaxPresets).c_str());
        m_capacityLabel->setScale(0.30f);
    }

    if (m_countLabel) {
        if (saved.empty()) {
            m_countLabel->setString("0 saved sets");
        } else if (visible.size() != saved.size()) {
            m_countLabel->setString(fmt::format("{} of {} sets", visible.size(), saved.size()).c_str());
        } else {
            m_countLabel->setString(saved.size() == 1
                ? "1 saved set"
                : fmt::format("{} saved sets", saved.size()).c_str());
        }
        m_countLabel->setScale(0.45f);
        float const capW = m_capacityLabel ? m_capacityLabel->getScaledContentSize().width + 12.f : 90.f;
        ui::shrinkLabelToFit(m_countLabel, std::max(60.f, kListW - capW - 4.f));
    }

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
            m_statusLabel->setString(saved.empty()
                ? "Nothing saved yet. Press Save Now."
                : "No sets match this search.");
            m_statusLabel->setScale(0.40f);
            ui::shrinkLabelToFit(m_statusLabel, kListW - 30.f);
        } else {
            m_statusLabel->setVisible(false);
        }
    }
}

CCNode* MyIconSetsPopup::makeRow(IconPreset const& preset, float width) {
    WeakRef<MyIconSetsPopup> self = this;

    std::vector<CCMenuItemSpriteExtra*> buttons;
    buttons.push_back(makeRowTextButton("Use", ui::Btn::Green, 44.f, [self, preset] {
        if (auto popup = self.lock()) popup->use(preset);
    }));
    buttons.push_back(makeRowTextButton("Icons", ui::Btn::Gray, 52.f, [self, preset] {
        if (auto popup = self.lock()) popup->showIcons(preset);
    }));
    if (auto* edit = makeRowIconButton("GJ_editBtn_001.png", [self, preset] {
            if (auto popup = self.lock()) popup->rename(preset);
        })) {
        buttons.push_back(edit);
    }
    if (auto* trash = makeRowIconButton("GJ_trashBtn_001.png", [self, preset] {
            if (auto popup = self.lock()) popup->erase(preset);
        })) {
        buttons.push_back(trash);
    }

    return makeSetRow(preset.set, formatSetDate(preset.savedAt), width, buttons);
}

void MyIconSetsPopup::onSearchChanged(std::string const& text) {
    m_query = trimString(text);
    rebuild();
}

void MyIconSetsPopup::onSearchSubmit() {
    if (m_searchInput) {
        m_query = trimString(m_searchInput->getString());
    }
    rebuild();
}

void MyIconSetsPopup::onAdd() {
    if (presets().size() >= kMaxPresets) {
        PaimonNotify::show(fmt::format("You can keep {} sets at most", kMaxPresets),
                           NotificationIcon::Warning);
        return;
    }

    auto const set = currentPlayerSet();
    WeakRef<MyIconSetsPopup> self = this;
    askName("Save Icon Set", suggestPresetName(), [self, set](std::string const& name) {
        if (addPreset(name, set) == 0) {
            PaimonNotify::show("Could not save the set", NotificationIcon::Error);
            return;
        }
        PaimonNotify::show(fmt::format("Saved {}", name), NotificationIcon::Success);
        if (auto popup = self.lock()) popup->rebuild();
    });
}

void MyIconSetsPopup::use(IconPreset const& preset) {
    apply(preset.set);
    garage::refreshVisibleGarage();
    PaimonNotify::show(fmt::format("Now using {}", preset.name()), NotificationIcon::Success);
    this->onClose(nullptr);
}

void MyIconSetsPopup::showIcons(IconPreset const& preset) {
    auto const set = preset.set;
    Loader::get()->queueInMainThread([set] {
        if (paimon::isRuntimeShuttingDown()) return;
        if (auto* popup = CopyIconsPopup::create(set, true)) popup->show();
    });
}

void MyIconSetsPopup::rename(IconPreset const& preset) {
    WeakRef<MyIconSetsPopup> self = this;
    uint32_t const id = preset.id;
    askName("Rename Icon Set", preset.name(), [self, id](std::string const& name) {
        renamePreset(id, name);
        if (auto popup = self.lock()) popup->rebuild();
    });
}

void MyIconSetsPopup::erase(IconPreset const& preset) {
    WeakRef<MyIconSetsPopup> self = this;
    uint32_t const id = preset.id;
    geode::createQuickPopup(
        "Delete Set",
        fmt::format("Delete <cr>{}</c>?", preset.name()),
        "Cancel", "Delete",
        [self, id](FLAlertLayer*, bool confirmed) {
            if (!confirmed) return;
            removePreset(id);
            if (auto popup = self.lock()) popup->queueRebuild();
        });
}

// rebuilding tears down the buttons we are being called from, so wait until the
// touch dispatcher is done with them.
void MyIconSetsPopup::queueRebuild() {
    WeakRef<MyIconSetsPopup> self = this;
    Loader::get()->queueInMainThread([self] {
        if (paimon::isRuntimeShuttingDown()) return;
        if (auto popup = self.lock()) popup->rebuild();
    });
}

}  // namespace paimon::iconcopy
