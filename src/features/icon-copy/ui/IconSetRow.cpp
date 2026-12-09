#include "IconSetRow.hpp"

#include "IconSetPreview.hpp"
#include "../IconCopyStore.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/binding/CCMenuItemSpriteExtra.hpp>

#include <algorithm>
#include <ctime>
#include <iomanip>
#include <sstream>

using namespace geode::prelude;

namespace paimon::iconcopy {

namespace {

constexpr float kSmallButton = 21.f;
constexpr float kButtonGap = 5.f;

}  // anonymous namespace

CCMenuItemSpriteExtra* makeRowTextButton(
    char const* text,
    paimon::ui::Btn skin,
    float width,
    std::function<void()> run
) {
    return paimon::ui::makeButton(text, std::move(run), skin, width, 0.65f, "bigFont.fnt");
}

CCMenuItemSpriteExtra* makeRowIconButton(
    char const* frameName,
    std::function<void()> run
) {
    auto* spr = paimon::SpriteHelper::safeCreateWithFrameName(frameName);
    if (!spr) return nullptr;
    auto* btn = CCMenuItemExt::createSpriteExtra(
        spr,
        [callback = std::move(run)](CCMenuItemSpriteExtra*) {
            if (callback) callback();
        }
    );
    if (!btn) return nullptr;
    float const dim = std::max(spr->getContentWidth(), spr->getContentHeight());
    float const scale = dim > 0.f ? kSmallButton / dim : 1.f;
    btn->setScale(scale);
    btn->m_baseScale = scale;
    return btn;
}

CCNode* makeSetRow(
    IconSet const& set,
    std::string const& subtitle,
    float width,
    std::vector<CCMenuItemSpriteExtra*> const& buttons
) {
    auto* row = CCNode::create();
    row->setContentSize({width, kRowHeight});

    auto* well = paimon::ui::makeInset({34.f, 34.f}, 75);
    well->setAnchorPoint({0.5f, 0.5f});
    well->setPosition({24.f, kRowHeight * 0.5f});
    row->addChild(well);

    if (auto* mark = makePreview(set, IconType::Cube, 26.f)) {
        mark->setPosition({24.f, kRowHeight * 0.5f});
        row->addChild(mark, 1);
    }

    auto* menu = paimon::ui::makeZeroMenu();
    menu->setContentSize(row->getContentSize());
    row->addChild(menu, 2);

    float cursorRight = width - 8.f;
    bool placedAny = false;
    for (auto it = buttons.rbegin(); it != buttons.rend(); ++it) {
        auto* btn = *it;
        if (!btn) continue;
        menu->addChild(btn);
        float const w = btn->getScaledContentSize().width;
        btn->setPosition({cursorRight - w * 0.5f, kRowHeight * 0.5f});
        cursorRight -= w + kButtonGap;
        placedAny = true;
    }

    float const buttonsLeftX = placedAny ? (cursorRight + kButtonGap) : (width - 8.f);
    float const textX = 48.f;
    float const textMaxW = std::max(60.f, buttonsLeftX - textX - 8.f);

    auto* name = CCLabelBMFont::create(set.label().c_str(), "bigFont.fnt");
    name->setAnchorPoint({0.f, 0.5f});
    name->limitLabelWidth(textMaxW, 0.48f, 0.1f);
    name->setPosition({textX, 30.f});
    row->addChild(name, 1);

    auto* caption = CCLabelBMFont::create(subtitle.c_str(), "goldFont.fnt");
    caption->setAnchorPoint({0.f, 0.5f});
    caption->limitLabelWidth(textMaxW, 0.36f, 0.1f);
    caption->setPosition({textX, 14.5f});
    row->addChild(caption, 1);

    return row;
}

std::string formatSetDate(std::int64_t epoch) {
    if (epoch <= 0) return "unknown date";
    auto time = static_cast<std::time_t>(epoch);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &time);
#else
    localtime_r(&time, &tm);
#endif
    std::ostringstream out;
    out << std::put_time(&tm, "%Y-%m-%d %H:%M");
    return out.str();
}

}  // namespace paimon::iconcopy
