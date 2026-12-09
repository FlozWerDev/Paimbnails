#include "IconDetailPopup.hpp"

#include "IconSetPreview.hpp"
#include "../IconUnlockInfo.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <algorithm>
#include <string>

using namespace geode::prelude;

namespace paimon::iconcopy {

namespace {

namespace ui = paimon::ui;

constexpr float kWidth = 440.f;
constexpr float kHeight = 264.f;

constexpr float kPreviewX = 20.f;
constexpr float kPreviewY = 44.f;
constexpr float kPreviewWidth = 132.f;
constexpr float kPreviewHeight = 178.f;
constexpr float kPreviewCenterX = kPreviewX + kPreviewWidth * 0.5f;

constexpr float kInfoX = 162.f;
constexpr float kInfoWidth = kWidth - kInfoX - 20.f;  // 258.f
constexpr float kInfoRightX = kInfoX + kInfoWidth - 10.f;

constexpr float kWellSize = 92.f;
constexpr float kArtBox = 72.f;
constexpr float kStatArt = 15.f;

constexpr char kBarSprite[] = "GJ_progressBar_001.png";
constexpr float kBarHeight = 15.f;
constexpr float kBarOutline = 1.5f;
constexpr float kBarInset = 1.5f;

constexpr ccColor3B kCyanAccent{95, 230, 255};
constexpr ccColor3B kGreenStatus{125, 240, 145};
constexpr ccColor3B kRedStatus{255, 115, 115};
constexpr ccColor3B kGoldStatus{255, 210, 100};

void fitTo(CCNode* node, float target) {
    if (!node) return;
    float const dim = std::max(node->getContentWidth(), node->getContentHeight());
    if (dim > 0.f) node->setScale(target / dim);
}

CCNode* makeStatChip(UnlockRequirement const& requirement) {
    if (!requirement.drawable()) return nullptr;

    auto* chip = CCNode::create();
    float x = 7.f;

    if (auto* art = paimon::SpriteHelper::safeCreateWithFrameName(requirement.sprite.c_str())) {
        fitTo(art, kStatArt);
        art->setPosition({x + kStatArt * 0.5f, 10.f});
        chip->addChild(art, 1);
        x += kStatArt + 4.f;
    }

    if (requirement.amount > 0) {
        std::string const text = requirement.sprite.empty()
            ? fmt::format("Target {}", requirement.amount)
            : std::to_string(requirement.amount);
        auto* count = CCLabelBMFont::create(text.c_str(), "bigFont.fnt");
        count->setAnchorPoint({0.f, 0.5f});
        count->setScale(0.36f);
        count->setColor(requirement.sprite.empty() ? kGoldStatus : ccColor3B{255, 255, 255});
        count->setPosition({x, 10.f});
        chip->addChild(count, 1);
        x += count->getScaledContentSize().width;
    }

    float const width = x + 7.f;
    if (auto* bg = ui::makeInset({width, 20.f}, 115)) {
        chip->addChild(bg, -1);
    }
    chip->setContentSize({width, 20.f});
    return chip;
}

ccColor3B fillColor(bool owned) {
    return owned ? ccColor3B{83, 214, 121} : ccColor3B{255, 181, 61};
}

CCSprite* makeCapsule(CCSize const& tex, float drawn, float boxWidth, float boxHeight) {
    auto* spr = paimon::SpriteHelper::safeCreate(kBarSprite);
    if (!spr) return nullptr;

    spr->setTextureRect(
        {0.f, 0.f, tex.width * std::clamp(drawn / boxWidth, 0.f, 1.f), tex.height});
    spr->setAnchorPoint({0.f, 0.5f});
    spr->setScaleX(boxWidth / tex.width);
    spr->setScaleY(boxHeight / tex.height);
    return spr;
}

CCNode* makeFlatProgressBar(float width, int value, bool owned) {
    auto* bar = CCNode::create();
    bar->setContentSize({width, kBarHeight});

    if (auto* groove = paimon::SpriteHelper::createColorPanel(
            width, kBarHeight, {14, 16, 23}, 245, kBarHeight / 2.f)) {
        bar->addChild(groove);
    }

    float const trackH = kBarHeight - kBarInset * 2.f;
    float const filled = (width - kBarInset * 2.f) * static_cast<float>(value) / 100.f;
    if (value > 0) {
        if (auto* fill = paimon::SpriteHelper::createColorPanel(
                std::max(filled, trackH), trackH, fillColor(owned), 255, trackH / 2.f)) {
            fill->setPosition({kBarInset, kBarInset});
            bar->addChild(fill, 1);
        }
    }

    auto* pct = CCLabelBMFont::create(fmt::format("{}%", value).c_str(), "bigFont.fnt");
    pct->setScale(0.28f);
    pct->setPosition({width * 0.5f, kBarHeight * 0.5f});
    bar->addChild(pct, 5);
    return bar;
}

CCNode* makeProgressBar(float width, int progress, bool owned) {
    int const value = std::clamp(progress, 0, 100);

    auto* groove = paimon::SpriteHelper::safeCreate(kBarSprite);
    auto const tex = groove ? groove->getContentSize() : CCSize{};
    if (!groove || tex.width <= 0.f || tex.height <= 0.f) {
        return makeFlatProgressBar(width, value, owned);
    }

    auto* bar = CCNode::create();
    bar->setContentSize({width, kBarHeight});
    float const midY = kBarHeight * 0.5f;

    auto centred = [&](CCSprite* spr, float w, float h) {
        spr->setScaleX(w / tex.width);
        spr->setScaleY(h / tex.height);
        spr->setPosition({width * 0.5f, midY});
    };

    if (auto* rim = paimon::SpriteHelper::safeCreate(kBarSprite)) {
        rim->setColor({0, 0, 0});
        centred(rim, width + kBarOutline * 2.f, kBarHeight + kBarOutline * 2.f);
        bar->addChild(rim, 0);
    }

    groove->setColor({14, 16, 23});
    centred(groove, width, kBarHeight);
    bar->addChild(groove, 1);

    float const trackW = width - kBarInset * 2.f;
    float const trackH = kBarHeight - kBarInset * 2.f;

    if (value > 0) {
        float const filled = std::max(trackW * static_cast<float>(value) / 100.f, trackH);
        if (auto* fill = makeCapsule(tex, filled, trackW, trackH)) {
            fill->setColor(fillColor(owned));
            fill->setPosition({kBarInset, midY});
            bar->addChild(fill, 3);
        }

        if (auto* gloss = makeCapsule(tex, filled - 3.f, trackW, trackH * 0.42f)) {
            gloss->setOpacity(60);
            gloss->setPosition({kBarInset + 1.5f, midY + trackH * 0.22f});
            bar->addChild(gloss, 4);
        }
    }

    auto* pct = CCLabelBMFont::create(fmt::format("{}%", value).c_str(), "bigFont.fnt");
    pct->setScale(0.28f);
    pct->setPosition({width * 0.5f, midY});
    bar->addChild(pct, 5);

    return bar;
}

std::string statusNote(UnlockInfo const& info) {
    if (info.owned) {
        return info.equipped
            ? "Unlocked and currently equipped on your account."
            : "Unlocked on this save, ready to equip with Use.";
    }
    if (info.progress >= 100) {
        return "Objective complete, but still locked on this save.";
    }
    if (info.progress >= 0) return "Finish the requirement above to unlock.";
    if (info.source == "Unknown") return "The game exposes no source or tracked progress.";
    return "This unlock method does not expose tracked progress.";
}

std::string progressHint(UnlockInfo const& info) {
    if (!info.hint.empty()) return info.hint;
    if (info.progress < 0) return "No percentage is exposed for this unlock.";
    return {};
}

}  // anonymous namespace

IconDetailPopup* IconDetailPopup::create(IconSet const& set, IconType type) {
    auto* popup = new IconDetailPopup();
    if (popup->init(set, type)) {
        popup->autorelease();
        return popup;
    }
    delete popup;
    return nullptr;
}

bool IconDetailPopup::init(IconSet const& set, IconType type) {
    if (!PaimonPopup::init(kWidth, kHeight)) return false;

    int const iconID = set.iconFor(type);
    auto const info = unlockInfoFor(iconID, type);

    this->setTitle(fmt::format("{} #{}", gamemodeName(type), iconID));
    this->setID("icon-detail-popup"_spr);
    paimon::markDynamicPopup(this);

    // Left showcase column
    if (auto* card = ui::makeInset({kPreviewWidth, kPreviewHeight}, 85)) {
        card->setID("icon-preview-card"_spr);
        card->setPosition({kPreviewX, kPreviewY});
        m_mainLayer->addChild(card);
    }

    auto* mode = CCLabelBMFont::create(gamemodeName(type), "goldFont.fnt");
    mode->limitLabelWidth(kPreviewWidth - 16.f, 0.48f, 0.24f);
    mode->setPosition({kPreviewCenterX, 206.f});
    m_mainLayer->addChild(mode, 1);

    constexpr float wellX = kPreviewX + (kPreviewWidth - kWellSize) * 0.5f;  // 40.f
    constexpr float wellY = 98.f;
    if (auto* plate = ui::makeInset({kWellSize, kWellSize}, 115)) {
        plate->setID("icon-art-plate"_spr);
        plate->setPosition({wellX, wellY});
        m_mainLayer->addChild(plate, 1);
    }

    if (auto* art = makePreview(set, type, kArtBox)) {
        art->setID("icon-art"_spr);
        art->setPosition({kPreviewCenterX, wellY + kWellSize * 0.5f});
        m_mainLayer->addChild(art, 2);
    }

    char const* badgeFrame = info.owned ? "GJ_checkOn_001.png" : "GJ_lock_001.png";
    if (auto* cornerIcon = paimon::SpriteHelper::safeCreateWithFrameName(badgeFrame)) {
        fitTo(cornerIcon, 16.f);
        cornerIcon->setPosition({wellX + kWellSize - 10.f, wellY + kWellSize - 10.f});
        m_mainLayer->addChild(cornerIcon, 3);
    }

    auto const place = info.total > 0
        ? fmt::format("#{} / {}", iconID, info.total)
        : fmt::format("#{}", iconID);
    auto* id = CCLabelBMFont::create(place.c_str(), "bigFont.fnt");
    id->limitLabelWidth(kPreviewWidth - 16.f, 0.38f, 0.2f);
    id->setColor(kCyanAccent);
    id->setPosition({kPreviewCenterX, 80.f});
    m_mainLayer->addChild(id, 1);

    // Compact native status row at bottom of left column
    char const* statusText = info.equipped ? "Equipped" : (info.owned ? "Unlocked" : "Locked");
    ccColor3B const statusColor = info.equipped ? kCyanAccent : (info.owned ? kGreenStatus : kRedStatus);
    auto* leftStatus = CCNode::create();
    auto* leftStatusLbl = CCLabelBMFont::create(statusText, "bigFont.fnt");
    leftStatusLbl->setScale(0.30f);
    leftStatusLbl->setColor(statusColor);
    leftStatusLbl->setAnchorPoint({0.f, 0.5f});

    float leftRowW = leftStatusLbl->getScaledContentSize().width;
    if (auto* smallIcon = paimon::SpriteHelper::safeCreateWithFrameName(badgeFrame)) {
        fitTo(smallIcon, 12.f);
        smallIcon->setAnchorPoint({0.f, 0.5f});
        smallIcon->setPosition({0.f, 7.f});
        leftStatus->addChild(smallIcon);
        float const iconW = smallIcon->getScaledContentSize().width;
        leftStatusLbl->setPosition({iconW + 4.f, 7.f});
        leftRowW += iconW + 4.f;
    } else {
        leftStatusLbl->setPosition({0.f, 7.f});
    }
    leftStatus->addChild(leftStatusLbl);
    leftStatus->setContentSize({leftRowW, 14.f});
    leftStatus->setAnchorPoint({0.5f, 0.5f});
    leftStatus->setPosition({kPreviewCenterX, 58.f});
    m_mainLayer->addChild(leftStatus, 1);

    // Right column Card 1: Unlock summary
    constexpr float summaryY = 172.f;
    constexpr float summaryH = 50.f;
    if (auto* summary = ui::makeInset({kInfoWidth, summaryH}, 80)) {
        summary->setID("unlock-summary-card"_spr);
        summary->setPosition({kInfoX, summaryY});
        m_mainLayer->addChild(summary);
    }

    auto* rightStatusLbl = CCLabelBMFont::create(info.owned ? "UNLOCKED" : "LOCKED", "bigFont.fnt");
    rightStatusLbl->setScale(0.32f);
    rightStatusLbl->setColor(info.owned ? kGreenStatus : kRedStatus);
    rightStatusLbl->setAnchorPoint({1.f, 0.5f});
    rightStatusLbl->setPosition({kInfoRightX, 207.f});
    m_mainLayer->addChild(rightStatusLbl, 2);

    float statusLeftX = kInfoRightX - rightStatusLbl->getScaledContentSize().width;
    if (auto* rightIcon = paimon::SpriteHelper::safeCreateWithFrameName(badgeFrame)) {
        fitTo(rightIcon, 13.f);
        rightIcon->setAnchorPoint({1.f, 0.5f});
        rightIcon->setPosition({statusLeftX - 4.f, 207.f});
        m_mainLayer->addChild(rightIcon, 2);
        statusLeftX -= rightIcon->getScaledContentSize().width + 4.f;
    }

    auto* source = CCLabelBMFont::create(info.source.c_str(), "goldFont.fnt");
    source->setAnchorPoint({0.f, 0.5f});
    source->limitLabelWidth(std::max(40.f, statusLeftX - (kInfoX + 10.f) - 8.f), 0.48f, 0.22f);
    source->setPosition({kInfoX + 10.f, 207.f});
    m_mainLayer->addChild(source, 2);

    auto* name = CCLabelBMFont::create(info.name.c_str(), "bigFont.fnt");
    name->setAnchorPoint({0.f, 0.5f});
    name->limitLabelWidth(kInfoWidth - 20.f, 0.38f, 0.18f);
    name->setPosition({kInfoX + 10.f, 186.f});
    m_mainLayer->addChild(name, 2);

    // Right column Card 2: Requirement
    constexpr float requirementY = 104.f;
    constexpr float requirementH = 60.f;
    if (auto* requirement = ui::makeInset({kInfoWidth, requirementH}, 80)) {
        requirement->setID("unlock-requirement-card"_spr);
        requirement->setPosition({kInfoX, requirementY});
        m_mainLayer->addChild(requirement);
    }

    auto* reqHeading = CCLabelBMFont::create("Requirement", "goldFont.fnt");
    reqHeading->setAnchorPoint({0.f, 0.5f});
    reqHeading->setScale(0.40f);
    reqHeading->setPosition({kInfoX + 10.f, 150.f});
    m_mainLayer->addChild(reqHeading, 2);

    if (auto* chip = makeStatChip(info.requirement)) {
        chip->setAnchorPoint({1.f, 0.5f});
        chip->setPosition({kInfoRightX, 148.f});
        m_mainLayer->addChild(chip, 2);
    }

    constexpr float detailScale = 0.56f;
    auto* detail = CCLabelBMFont::create(
        info.detail.c_str(), "chatFont.fnt",
        (kInfoWidth - 20.f) / detailScale, kCCTextAlignmentLeft);
    detail->setAnchorPoint({0.f, 0.5f});
    detail->setScale(detailScale);
    if (detail->getScaledContentSize().height > 34.f && detail->getScaledContentSize().height > 0.f) {
        detail->setScale(detailScale * 34.f / detail->getScaledContentSize().height);
    }
    detail->setColor({240, 235, 225});
    detail->setPosition({kInfoX + 10.f, 123.f});
    m_mainLayer->addChild(detail, 2);

    // Right column Card 3: Progress
    constexpr float progressY = 44.f;
    constexpr float progressH = 52.f;
    if (auto* progressCard = ui::makeInset({kInfoWidth, progressH}, 80)) {
        progressCard->setID("unlock-progress-card"_spr);
        progressCard->setPosition({kInfoX, progressY});
        m_mainLayer->addChild(progressCard);
    }

    auto* progHeading = CCLabelBMFont::create("Progress", "goldFont.fnt");
    progHeading->setAnchorPoint({0.f, 0.5f});
    progHeading->setScale(0.40f);
    progHeading->setPosition({kInfoX + 10.f, 83.f});
    m_mainLayer->addChild(progHeading, 2);

    auto const progressText = info.progress >= 0
        ? fmt::format("{}%", info.progress)
        : std::string{"Not tracked"};
    auto* progressLabel = CCLabelBMFont::create(progressText.c_str(), "bigFont.fnt");
    progressLabel->setAnchorPoint({1.f, 0.5f});
    progressLabel->setScale(0.32f);
    progressLabel->setColor(
        info.progress >= 0
            ? (info.owned ? kGreenStatus : kGoldStatus)
            : ui::palette::muted
    );
    progressLabel->setPosition({kInfoRightX, 83.f});
    m_mainLayer->addChild(progressLabel, 2);

    auto const hint = progressHint(info);
    if (info.progress >= 0) {
        auto* bar = makeProgressBar(kInfoWidth - 22.f, info.progress, info.owned);
        bar->setID("unlock-progress-bar"_spr);
        bar->setPosition({kInfoX + 11.f, hint.empty() ? 56.f : 61.f});
        m_mainLayer->addChild(bar, 2);
    }

    if (!hint.empty()) {
        auto* line = CCLabelBMFont::create(hint.c_str(), "chatFont.fnt");
        line->setAnchorPoint({0.f, 0.5f});
        line->limitLabelWidth(kInfoWidth - 20.f, 0.48f, 0.28f);
        line->setColor({220, 210, 200});
        line->setPosition({kInfoX + 10.f, info.progress >= 0 ? 50.f : 62.f});
        m_mainLayer->addChild(line, 2);
    }

    // Footer: status note left, native OK button right
    auto* note = CCLabelBMFont::create(statusNote(info).c_str(), "bigFont.fnt");
    note->setAnchorPoint({0.f, 0.5f});
    note->limitLabelWidth(318.f, 0.28f, 0.16f);
    note->setColor(info.owned ? kGreenStatus : ccColor3B{230, 215, 195});
    note->setPosition({22.f, 22.f});
    m_mainLayer->addChild(note, 2);

    auto* menu = ui::makeZeroMenu();
    m_mainLayer->addChild(menu, 4);

    auto* okBtn = ui::makeButton(
        "OK",
        [this] { this->onClose(nullptr); },
        ui::Btn::Green, 66.f, 0.62f, "goldFont.fnt"
    );
    okBtn->setPosition({387.f, 22.f});
    menu->addChild(okBtn);

    return true;
}

}  // namespace paimon::iconcopy
