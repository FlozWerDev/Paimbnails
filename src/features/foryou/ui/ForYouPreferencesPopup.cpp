#include "ForYouPreferencesPopup.hpp"
#include "TagPreferencesPopup.hpp"
#include "../../../core/modules/ModuleRegistry.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../services/TasteProfile.hpp"

#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/binding/GJDifficultySprite.hpp>
#include <fmt/format.h>
#include <algorithm>
#include <array>

using namespace geode::prelude;
using namespace cocos2d;
using namespace paimon::foryou;

namespace {

constexpr float kPopupW = 440.f;
constexpr float kPopupH = 304.f;
constexpr float kInnerW = 392.f;
constexpr float kLeftX  = 24.f;
constexpr float kRightX = kLeftX + kInnerW; // 416.f
constexpr float kCx     = kPopupW * 0.5f;   // 220.f

constexpr ccColor3B kLabelSelected = {255, 255, 255};
constexpr ccColor3B kLabelIdle     = {200, 206, 218};
constexpr ccColor3B kLabelDiffIdle = {185, 190, 200};

NineSlice* makeGDFrame(
    char const* texture,
    CCSize size,
    float scaleMult = 0.42f,
    GLubyte opacity = 255,
    ccColor3B color = {255, 255, 255}
) {
    auto* frame = NineSlice::create(texture);
    if (!frame) return nullptr;
    frame->setScaleMultiplier(scaleMult);
    frame->setContentSize(size);
    frame->setAnchorPoint({0.f, 0.f});
    frame->setOpacity(opacity);
    frame->setColor(color);
    return frame;
}

void addCard(CCNode* parent, float bottomY, float height) {
    if (auto* inset = paimon::ui::makeInset({kInnerW, height}, 95)) {
        inset->setPosition({kLeftX, bottomY});
        parent->addChild(inset, -1);
    }
    if (auto* border = makeGDFrame("GJ_square07.png", {kInnerW, height}, 0.50f, 70)) {
        border->setPosition({kLeftX, bottomY});
        parent->addChild(border, 0);
    }
}

CCSprite* createFittedSprite(char const* frameName, float targetHeight) {
    auto* spr = paimon::SpriteHelper::safeCreateWithFrameName(frameName);
    if (!spr) return nullptr;
    float const h = std::max(1.f, spr->getContentSize().height);
    spr->setScale(targetHeight / h);
    return spr;
}

CCSprite* createFittedSpriteFallback(char const* primary, char const* fallback, float targetHeight) {
    auto* spr = createFittedSprite(primary, targetHeight);
    if (!spr && fallback) spr = createFittedSprite(fallback, targetHeight);
    return spr;
}

void setSpritesOpacityRecursive(CCNode* node, GLubyte opacity) {
    if (!node) return;
    if (auto* spr = typeinfo_cast<CCSprite*>(node)) {
        spr->setOpacity(opacity);
    }
    if (auto* children = node->getChildren()) {
        for (auto* child : CCArrayExt<CCNode*>(children)) {
            setSpritesOpacityRecursive(child, opacity);
        }
    }
}

int difficultySpriteValueFor(int difficulty) {
    switch (difficulty) {
        case 10: return static_cast<int>(GJDifficulty::Easy);
        case 20: return static_cast<int>(GJDifficulty::Normal);
        case 30: return static_cast<int>(GJDifficulty::Hard);
        case 40: return static_cast<int>(GJDifficulty::Harder);
        case 50: return static_cast<int>(GJDifficulty::Insane);
        case 60: return static_cast<int>(GJDifficulty::Demon);
        default: return static_cast<int>(GJDifficulty::NA);
    }
}

char const* difficultyFrameFor(int difficulty) {
    switch (difficulty) {
        case 10: return "diffIcon_01_btn_001.png";
        case 20: return "diffIcon_02_btn_001.png";
        case 30: return "diffIcon_03_btn_001.png";
        case 40: return "diffIcon_04_btn_001.png";
        case 50: return "diffIcon_05_btn_001.png";
        case 60: return "diffIcon_06_btn_001.png";
        default: return "diffIcon_03_btn_001.png";
    }
}

char const* difficultyShortLabel(int difficulty) {
    switch (difficulty) {
        case 10: return "Easy";
        case 20: return "Normal";
        case 30: return "Hard";
        case 40: return "Harder";
        case 50: return "Insane";
        case 60: return "Demon";
        default: return "Hard";
    }
}

char const* demonSubLabel(int demonDiff) {
    switch (demonDiff) {
        case 0: return paimon::loc::tx("Todos", "Any");
        case 1: return "Easy";
        case 2: return "Medium";
        case 3: return "Hard";
        case 4: return "Insane";
        case 5: return "Extreme";
        default: return "Any";
    }
}

struct RatingTierInfo {
    char const* labelKey;
    char const* shortEs;
    char const* shortEn;
    std::array<char const*, 3> spriteFrames;
};

RatingTierInfo const& ratingTierInfo(int tier) {
    static std::array<RatingTierInfo, 5> const infos = {{
        { "foryou.prefs_rating_star", "Estrella", "Star",
          {"GJ_starsIcon_001.png", "GJ_bigStar_001.png", nullptr} },
        { "foryou.prefs_rating_featured", "Dest.", "Feat.",
          {"GJ_featuredCoin_001.png", "GJ_starsIcon_001.png", nullptr} },
        { "foryou.prefs_rating_epic", "Epico", "Epic",
          {"GJ_epicCoin_001.png", "GJ_featuredCoin_001.png", nullptr} },
        { "foryou.prefs_rating_legendary", "Leg.", "Leg.",
          {"GJ_epicCoin2_001.png", "GJ_epicCoin_001.png", nullptr} },
        { "foryou.prefs_rating_mythic", "Mitico", "Mythic",
          {"GJ_epicCoin3_001.png", "GJ_epicCoin2_001.png", "GJ_epicCoin_001.png"} },
    }};
    if (tier < 0 || tier >= static_cast<int>(infos.size())) return infos[0];
    return infos[tier];
}

CCSprite* createRatingSprite(int tier, float targetHeight) {
    auto const& info = ratingTierInfo(tier);
    for (auto const* frameName : info.spriteFrames) {
        if (!frameName) continue;
        if (auto* spr = createFittedSprite(frameName, targetHeight)) return spr;
    }
    return createFittedSprite("GJ_bigStar_001.png", targetHeight);
}

} // namespace

ForYouPreferencesPopup* ForYouPreferencesPopup::create(std::function<void()> onConfirm) {
    if (!paimon::modules::isEnabled("paimbnails.foryou.browser")) return nullptr;

    auto ret = new ForYouPreferencesPopup();
    if (ret && ret->init(std::move(onConfirm))) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool ForYouPreferencesPopup::init(std::function<void()> onConfirm) {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;
    paimon::markDynamicPopup(this);
    this->setID("foryou-preferences-popup"_spr);

    m_onConfirm = std::move(onConfirm);

    auto& loc = Localization::get();
    this->setTitle(loc.getString("foryou.prefs_title").c_str(), "goldFont.fnt", 0.68f, 20.f);
    this->addInfoButton(
        loc.getString("foryou.prefs_title"),
        paimon::loc::tx(
            "<cy>Dificultad</c>: elige la dificultad base. Si eliges <cr>Demon</c>, podras filtrar por subdificultad.\n"
            "<cy>Modo de juego</c>: niveles <cg>Clasico</c>, <cg>Platformer</c> o <cg>Ambos</c>.\n"
            "<cy>Duracion</c>: largo aproximado del nivel.\n"
            "<cy>Calidad</c>: tier minimo (cada nivel incluye los anteriores).\n"
            "<cb>Etiquetas</c>: prioriza o evita estilos y mecanicas especificas.",
            "<cy>Difficulty</c>: pick your base difficulty. Choosing <cr>Demon</c> unlocks sub-difficulty filters.\n"
            "<cy>Game Mode</c>: <cg>Classic</c>, <cg>Platformer</c>, or <cg>Both</c>.\n"
            "<cy>Length</c>: preferred level duration.\n"
            "<cy>Rating</c>: minimum quality tier (each tier includes earlier ones).\n"
            "<cb>Tags</c>: prioritise or avoid specific styles and gameplay tags."
        )
    );

    auto makePillOption = [&](CCMenu* menu, int value, CCSize size, CCPoint pos,
                              char const* text, char const* iconFrame, char const* iconFallback,
                              float iconH, float labelScale, SEL_MenuHandler sel,
                              std::vector<OptionControl>& out) {
        auto* face = CCNode::create();
        face->setContentSize(size);

        auto* idleBg = makeGDFrame("GJ_button_04.png", size, 0.34f, 235);
        auto* activeBg = makeGDFrame("GJ_button_02.png", size, 0.34f, 255);
        if (idleBg) face->addChild(idleBg, 0);
        if (activeBg) {
            activeBg->setVisible(false);
            face->addChild(activeBg, 1);
        }

        CCSprite* icon = nullptr;
        if (iconFrame) {
            icon = createFittedSpriteFallback(iconFrame, iconFallback, iconH);
        }

        float const padX = 10.f;
        float const gap = 4.f;
        float const iconReserve = icon ? (icon->getScaledContentSize().width + gap) : 0.f;
        float const maxLabelW = std::max(14.f, size.width - padX - iconReserve);

        auto* label = CCLabelBMFont::create(text ? text : "", "bigFont.fnt");
        label->limitLabelWidth(maxLabelW, labelScale, 0.11f);
        label->setColor(kLabelIdle);

        if (icon) {
            float const iw = icon->getScaledContentSize().width;
            float const lw = label->getScaledContentSize().width;
            float const leftX = (size.width - (iw + gap + lw)) * 0.5f;
            icon->setPosition({leftX + iw * 0.5f, size.height * 0.5f});
            label->setPosition({leftX + iw + gap + lw * 0.5f, size.height * 0.5f});
            face->addChild(icon, 2);
        } else {
            label->setPosition({size.width * 0.5f, size.height * 0.5f});
        }
        face->addChild(label, 2);

        auto* btn = CCMenuItemSpriteExtra::create(face, this, sel);
        btn->setTag(value);
        btn->setPosition(pos);
        btn->setScale(1.f);
        btn->m_baseScale = 1.f;
        btn->m_scaleMultiplier = 1.05f;
        menu->addChild(btn);

        out.push_back(OptionControl{value, btn, idleBg, activeBg, icon, label});
    };

    // -------------------------------------------------------------------------
    // Card 1: Difficulty & Demon Sub-Difficulty (y = 174..264, height = 90)
    // -------------------------------------------------------------------------
    addCard(m_mainLayer, 174.f, 90.f);
    {
        float const headerY = 253.f;
        if (auto* hdrIcon = createFittedSpriteFallback("diffIcon_04_btn_001.png", "GJ_starsIcon_001.png", 12.f)) {
            hdrIcon->setPosition({kLeftX + 14.f, headerY});
            m_mainLayer->addChild(hdrIcon, 2);
        }
        auto* hdrLabel = CCLabelBMFont::create(
            loc.getString("foryou.prefs_difficulty").c_str(), "goldFont.fnt");
        hdrLabel->setScale(0.40f);
        hdrLabel->setAnchorPoint({0.f, 0.5f});
        hdrLabel->setPosition({kLeftX + 24.f, headerY});
        paimon::ui::shrinkLabelToFit(hdrLabel, 170.f);
        m_mainLayer->addChild(hdrLabel, 2);

        m_diffSummaryLabel = CCLabelBMFont::create("", "bigFont.fnt");
        m_diffSummaryLabel->setScale(0.26f);
        m_diffSummaryLabel->setColor(paimon::ui::palette::info);
        m_diffSummaryLabel->setAnchorPoint({1.f, 0.5f});
        m_diffSummaryLabel->setPosition({kRightX - 10.f, headerY});
        m_mainLayer->addChild(m_diffSummaryLabel, 2);

        if (auto* div = paimon::ui::makeDivider(kInnerW - 16.f, paimon::ui::palette::gold, 85)) {
            div->setPosition({kCx, 243.f});
            m_mainLayer->addChild(div, 1);
        }

        // 6 Difficulty Face Cards (56 x 36, 8pt gap => 376pt total, centered at kCx)
        auto* diffMenu = paimon::ui::makeZeroMenu("difficulty-menu"_spr);
        m_mainLayer->addChild(diffMenu, 3);

        constexpr float kDiffW = 56.f;
        constexpr float kDiffH = 36.f;
        constexpr float kDiffGap = 8.f;
        float const diffStartX = kLeftX + 8.f;
        float const diffY = 222.f;

        static constexpr int kDiffValues[] = {10, 20, 30, 40, 50, 60};
        for (int i = 0; i < 6; ++i) {
            int const val = kDiffValues[i];
            float const centerX = diffStartX + kDiffW * 0.5f + i * (kDiffW + kDiffGap);

            auto* face = CCNode::create();
            face->setContentSize({kDiffW, kDiffH});

            auto* idleBg = paimon::ui::makeInset({kDiffW, kDiffH}, 65);
            auto* activeBg = makeGDFrame("GJ_button_02.png", {kDiffW, kDiffH}, 0.35f, 255);
            if (idleBg) face->addChild(idleBg, 0);
            if (activeBg) {
                activeBg->setVisible(false);
                face->addChild(activeBg, 1);
            }

            CCNode* iconNode = createFittedSprite(difficultyFrameFor(val), 20.f);
            if (!iconNode) {
                if (auto* gjSpr = GJDifficultySprite::create(difficultySpriteValueFor(val), GJDifficultyName::Short)) {
                    gjSpr->setScale(20.f / std::max(1.f, gjSpr->getContentSize().height));
                    iconNode = gjSpr;
                }
            }
            if (iconNode) {
                iconNode->setPosition({kDiffW * 0.5f, 23.f});
                face->addChild(iconNode, 2);
            }

            auto* lbl = CCLabelBMFont::create(difficultyShortLabel(val), "bigFont.fnt");
            lbl->limitLabelWidth(kDiffW - 8.f, 0.22f, 0.12f);
            lbl->setColor(kLabelDiffIdle);
            lbl->setPosition({kDiffW * 0.5f, 7.f});
            face->addChild(lbl, 2);

            auto* btn = CCMenuItemSpriteExtra::create(
                face, this, menu_selector(ForYouPreferencesPopup::onDifficultySelect));
            btn->setTag(val);
            btn->setPosition({centerX, diffY});
            btn->setScale(1.f);
            btn->m_baseScale = 1.f;
            btn->m_scaleMultiplier = 1.05f;
            diffMenu->addChild(btn);

            m_diffOptions.push_back(OptionControl{val, btn, idleBg, activeBg, iconNode, lbl});
        }

        // Demon Sub-Difficulty Row (y = 188)
        m_demonRow = CCNode::create();
        m_demonRow->setContentSize({kPopupW, kPopupH});
        m_demonRow->setPosition({0.f, 0.f});
        m_mainLayer->addChild(m_demonRow, 3);

        m_demonMenu = paimon::ui::makeZeroMenu("demon-sub-menu"_spr);
        m_demonRow->addChild(m_demonMenu, 1);

        struct DemonOpt { int val; char const* frame; };
        static constexpr DemonOpt kDemons[] = {
            {0, "GJ_demonIcon_001.png"},
            {1, "diffIcon_07_btn_001.png"},
            {2, "diffIcon_08_btn_001.png"},
            {3, "diffIcon_06_btn_001.png"},
            {4, "diffIcon_09_btn_001.png"},
            {5, "diffIcon_10_btn_001.png"},
        };

        constexpr float kDemonW = 58.f;
        constexpr float kDemonH = 20.f;
        constexpr float kDemonGap = 5.5f;
        float const demonTotalW = 6.f * kDemonW + 5.f * kDemonGap;
        float const demonStartX = kCx - demonTotalW * 0.5f;
        for (int i = 0; i < 6; ++i) {
            float const centerX = demonStartX + kDemonW * 0.5f + i * (kDemonW + kDemonGap);
            makePillOption(
                m_demonMenu,
                kDemons[i].val,
                {kDemonW, kDemonH},
                {centerX, 188.f},
                demonSubLabel(kDemons[i].val),
                kDemons[i].frame,
                "GJ_demonIcon_001.png",
                11.f,
                0.22f,
                menu_selector(ForYouPreferencesPopup::onDemonDiffSelect),
                m_demonOptions
            );
        }

        m_demonHint = CCLabelBMFont::create(
            loc.getString("foryou.prefs_demon_hint").c_str(), "chatFont.fnt");
        m_demonHint->setScale(0.42f);
        m_demonHint->setOpacity(165);
        m_demonHint->setPosition({kCx, 188.f});
        paimon::ui::shrinkLabelToFit(m_demonHint, kInnerW - 20.f);
        m_mainLayer->addChild(m_demonHint, 2);
    }

    // -------------------------------------------------------------------------
    // Card 2: Game Mode (y = 133..169, height = 36)
    // -------------------------------------------------------------------------
    addCard(m_mainLayer, 133.f, 36.f);
    {
        float const rowY = 151.f;
        auto* lbl = CCLabelBMFont::create(
            loc.getString("foryou.prefs_gamemode").c_str(), "goldFont.fnt");
        lbl->setScale(0.38f);
        lbl->setAnchorPoint({0.f, 0.5f});
        lbl->setPosition({kLeftX + 12.f, rowY});
        paimon::ui::shrinkLabelToFit(lbl, 106.f);
        m_mainLayer->addChild(lbl, 2);

        auto* modeMenu = paimon::ui::makeZeroMenu("gamemode-menu"_spr);
        m_mainLayer->addChild(modeMenu, 3);

        struct ModeDef { char const* key; int val; char const* icon; };
        static constexpr ModeDef kModes[] = {
            {"foryou.prefs_classic",    0, "GJ_starsIcon_001.png"},
            {"foryou.prefs_platformer", 1, "GJ_moonsIcon_001.png"},
            {"foryou.prefs_both",       2, nullptr},
        };

        constexpr float kModeW = 88.5f;
        constexpr float kModeH = 24.f;
        constexpr float kModeGap = 5.f;
        float const modeStartX = 132.f;
        for (int i = 0; i < 3; ++i) {
            float const centerX = modeStartX + kModeW * 0.5f + i * (kModeW + kModeGap);
            makePillOption(
                modeMenu,
                kModes[i].val,
                {kModeW, kModeH},
                {centerX, rowY},
                loc.getString(kModes[i].key).c_str(),
                kModes[i].icon,
                nullptr,
                11.f,
                0.27f,
                menu_selector(ForYouPreferencesPopup::onGameModeSelect),
                m_modeOptions
            );
        }
    }

    // -------------------------------------------------------------------------
    // Card 3: Length (y = 92..128, height = 36)
    // -------------------------------------------------------------------------
    addCard(m_mainLayer, 92.f, 36.f);
    {
        float const rowY = 110.f;
        if (auto* timeIcon = createFittedSprite("GJ_timeIcon_001.png", 12.f)) {
            timeIcon->setPosition({kLeftX + 15.f, rowY});
            m_mainLayer->addChild(timeIcon, 2);
        }
        auto* lbl = CCLabelBMFont::create(
            loc.getString("foryou.prefs_length").c_str(), "goldFont.fnt");
        lbl->setScale(0.38f);
        lbl->setAnchorPoint({0.f, 0.5f});
        lbl->setPosition({kLeftX + 25.f, rowY});
        paimon::ui::shrinkLabelToFit(lbl, 74.f);
        m_mainLayer->addChild(lbl, 2);

        auto* lenMenu = paimon::ui::makeZeroMenu("length-menu"_spr);
        m_mainLayer->addChild(lenMenu, 3);

        struct LenDef { char const* key; int val; float w; };
        static constexpr LenDef kLengths[] = {
            {"foryou.prefs_tiny",       0, 46.f},
            {"foryou.prefs_short",      1, 46.f},
            {"foryou.prefs_medium",     2, 46.f},
            {"foryou.prefs_long",       3, 46.f},
            {"foryou.prefs_xl",         4, 34.f},
            {"foryou.prefs_any_length", 5, 58.f},
        };

        float cursorX = 112.f;
        constexpr float kLenH = 24.f;
        constexpr float kLenGap = 4.f;
        for (auto const& l : kLengths) {
            makePillOption(
                lenMenu,
                l.val,
                {l.w, kLenH},
                {cursorX + l.w * 0.5f, rowY},
                loc.getString(l.key).c_str(),
                nullptr,
                nullptr,
                0.f,
                0.25f,
                menu_selector(ForYouPreferencesPopup::onLengthSelect),
                m_lengthOptions
            );
            cursorX += l.w + kLenGap;
        }
    }

    // -------------------------------------------------------------------------
    // Card 4: Minimum Rating Tier (y = 43..87, height = 44)
    // -------------------------------------------------------------------------
    addCard(m_mainLayer, 43.f, 44.f);
    {
        auto* hdr = CCLabelBMFont::create(
            loc.getString("foryou.prefs_rating").c_str(), "goldFont.fnt");
        hdr->setScale(0.38f);
        hdr->setAnchorPoint({0.f, 0.5f});
        hdr->setPosition({kLeftX + 12.f, 72.f});
        paimon::ui::shrinkLabelToFit(hdr, 102.f);
        m_mainLayer->addChild(hdr, 2);

        m_ratingName = CCLabelBMFont::create(
            loc.getString("foryou.prefs_rating_star").c_str(), "bigFont.fnt");
        m_ratingName->setScale(0.25f);
        m_ratingName->setColor(paimon::ui::palette::info);
        m_ratingName->setAnchorPoint({0.f, 0.5f});
        m_ratingName->setPosition({kLeftX + 12.f, 56.f});
        m_mainLayer->addChild(m_ratingName, 2);

        auto* ratingMenu = paimon::ui::makeZeroMenu("rating-menu"_spr);
        m_mainLayer->addChild(ratingMenu, 3);

        constexpr float kRateW = 52.4f;
        constexpr float kRateH = 32.f;
        constexpr float kRateGap = 5.f;
        float const rateStartX = 126.f;
        float const rateY = 65.f;

        for (int t = 0; t < static_cast<int>(RatingTier::Count); ++t) {
            auto const& info = ratingTierInfo(t);
            float const centerX = rateStartX + kRateW * 0.5f + t * (kRateW + kRateGap);

            auto* face = CCNode::create();
            face->setContentSize({kRateW, kRateH});

            auto* idleBg = makeGDFrame("GJ_button_04.png", {kRateW, kRateH}, 0.35f, 235);
            auto* activeBg = makeGDFrame("GJ_button_02.png", {kRateW, kRateH}, 0.35f, 255);
            if (idleBg) face->addChild(idleBg, 0);
            if (activeBg) {
                activeBg->setVisible(false);
                face->addChild(activeBg, 1);
            }

            auto* icon = createRatingSprite(t, 16.f);
            if (icon) {
                icon->setPosition({kRateW * 0.5f, 20.5f});
                face->addChild(icon, 2);
            }

            auto* lbl = CCLabelBMFont::create(
                paimon::loc::tx(info.shortEs, info.shortEn), "bigFont.fnt");
            lbl->limitLabelWidth(kRateW - 8.f, 0.19f, 0.11f);
            lbl->setColor(kLabelIdle);
            lbl->setPosition({kRateW * 0.5f, 6.5f});
            face->addChild(lbl, 2);

            auto* btn = CCMenuItemSpriteExtra::create(
                face, this, menu_selector(ForYouPreferencesPopup::onRatingSelect));
            btn->setTag(t);
            btn->setPosition({centerX, rateY});
            btn->setScale(1.f);
            btn->m_baseScale = 1.f;
            btn->m_scaleMultiplier = 1.05f;
            ratingMenu->addChild(btn);

            m_ratingOptions.push_back(OptionControl{t, btn, idleBg, activeBg, icon, lbl});
        }
    }

    // -------------------------------------------------------------------------
    // Footer Bar (y = 21)
    // -------------------------------------------------------------------------
    {
        float const footerY = 21.f;
        constexpr float kBtnW = 126.f;
        constexpr float kBtnH = 24.f;

        // Left: Tags button (blue when empty, cyan when pinned tags > 0)
        {
            auto* face = CCNode::create();
            face->setContentSize({kBtnW, kBtnH});

            m_tagsIdleBg = makeGDFrame("GJ_button_05.png", {kBtnW, kBtnH}, 0.36f, 255);
            m_tagsActiveBg = makeGDFrame("GJ_button_02.png", {kBtnW, kBtnH}, 0.36f, 255);
            if (m_tagsIdleBg) face->addChild(m_tagsIdleBg, 0);
            if (m_tagsActiveBg) {
                m_tagsActiveBg->setVisible(false);
                face->addChild(m_tagsActiveBg, 1);
            }

            if (auto* icon = createFittedSpriteFallback("GJ_sMagicIcon_001.png", "GJ_colorBtn_001.png", 12.f)) {
                icon->setPosition({16.f, kBtnH * 0.5f});
                face->addChild(icon, 2);
            }

            m_tagsLabel = CCLabelBMFont::create(
                loc.getString("foryou.tags_button").c_str(), "goldFont.fnt");
            m_tagsLabel->limitLabelWidth(kBtnW - 34.f, 0.46f, 0.20f);
            m_tagsLabel->setPosition({71.f, kBtnH * 0.5f + 0.5f});
            face->addChild(m_tagsLabel, 2);

            m_tagsBtn = CCMenuItemSpriteExtra::create(
                face, this, menu_selector(ForYouPreferencesPopup::onTagPreferences));
            m_tagsBtn->setPosition({kLeftX + kBtnW * 0.5f, footerY});
            m_tagsBtn->setScale(1.f);
            m_tagsBtn->m_baseScale = 1.f;
            m_tagsBtn->m_scaleMultiplier = 1.05f;
            m_buttonMenu->addChild(m_tagsBtn);
        }

        // Right: Confirm button (green)
        {
            auto* face = CCNode::create();
            face->setContentSize({kBtnW, kBtnH});

            if (auto* bg = makeGDFrame("GJ_button_01.png", {kBtnW, kBtnH}, 0.36f, 255)) {
                face->addChild(bg, 0);
            }
            if (auto* icon = createFittedSpriteFallback("GJ_completesIcon_001.png", "GJ_checkOn_001.png", 12.f)) {
                icon->setPosition({16.f, kBtnH * 0.5f});
                face->addChild(icon, 2);
            }

            auto* lbl = CCLabelBMFont::create(
                loc.getString("foryou.prefs_confirm").c_str(), "goldFont.fnt");
            lbl->limitLabelWidth(kBtnW - 34.f, 0.48f, 0.20f);
            lbl->setPosition({71.f, kBtnH * 0.5f + 0.5f});
            face->addChild(lbl, 2);

            auto* confirmBtn = CCMenuItemSpriteExtra::create(
                face, this, menu_selector(ForYouPreferencesPopup::onConfirm));
            confirmBtn->setPosition({kRightX - kBtnW * 0.5f, footerY});
            confirmBtn->setScale(1.f);
            confirmBtn->m_baseScale = 1.f;
            confirmBtn->m_scaleMultiplier = 1.05f;
            m_buttonMenu->addChild(confirmBtn);
        }
    }

    auto const prefs = TasteProfile::get().currentPreferences();
    m_difficulty = prefs.difficulty;
    m_demonDiff = prefs.demonDifficulty;
    if (prefs.platformerRatio >= 0.75f) m_gameMode = 1;
    else if (prefs.platformerRatio >= 0.35f) m_gameMode = 2;
    else m_gameMode = 0;
    m_length = prefs.length;
    m_ratingTier = std::clamp(prefs.minRatingTier, 0, static_cast<int>(RatingTier::Count) - 1);

    refreshDifficultyButtons();
    refreshDemonButtons();
    refreshGameModeButtons();
    refreshLengthButtons();
    refreshRatingTier();
    refreshDemonRowVisibility();
    refreshTagsButton();

    return true;
}

void ForYouPreferencesPopup::onDifficultySelect(CCObject* sender) {
    if (!sender) return;
    m_difficulty = sender->getTag();
    refreshDifficultyButtons();
    refreshDemonRowVisibility();
}

void ForYouPreferencesPopup::onDemonDiffSelect(CCObject* sender) {
    if (!sender) return;
    m_demonDiff = sender->getTag();
    refreshDemonButtons();
    refreshDifficultySummary();
}

void ForYouPreferencesPopup::onGameModeSelect(CCObject* sender) {
    if (!sender) return;
    m_gameMode = sender->getTag();
    refreshGameModeButtons();
}

void ForYouPreferencesPopup::onLengthSelect(CCObject* sender) {
    if (!sender) return;
    m_length = sender->getTag();
    refreshLengthButtons();
}

void ForYouPreferencesPopup::onRatingSelect(CCObject* sender) {
    if (!sender) return;
    m_ratingTier = std::clamp(sender->getTag(), 0, static_cast<int>(RatingTier::Count) - 1);
    refreshRatingTier();
}

void ForYouPreferencesPopup::onTagPreferences(CCObject*) {
    WeakRef<ForYouPreferencesPopup> weak = this;
    if (auto* popup = TagPreferencesPopup::create([weak]() {
            if (auto self = weak.lock()) {
                self->refreshTagsButton();
            }
        })) {
        popup->show();
    }
}

void ForYouPreferencesPopup::onConfirm(CCObject*) {
    float platformerRatio = 0.f;
    if (m_gameMode == 1) platformerRatio = 1.f;
    else if (m_gameMode == 2) platformerRatio = 0.5f;

    bool const starRated = m_ratingTier >= static_cast<int>(RatingTier::StarRated);
    bool const featured  = m_ratingTier >= static_cast<int>(RatingTier::Featured);
    bool const epic      = m_ratingTier >= static_cast<int>(RatingTier::Epic);

    TasteProfile::get().seedPreferences(
        m_difficulty, platformerRatio,
        m_length, starRated, featured, epic, m_demonDiff, m_ratingTier
    );
    TasteProfile::get().save();

    this->onClose(nullptr);
    if (m_onConfirm) m_onConfirm();
}

void ForYouPreferencesPopup::refreshDifficultyButtons() {
    for (auto const& opt : m_diffOptions) {
        bool const sel = opt.value == m_difficulty;
        if (opt.idleBg) opt.idleBg->setVisible(!sel);
        if (opt.activeBg) opt.activeBg->setVisible(sel);
        if (opt.icon) setSpritesOpacityRecursive(opt.icon, sel ? 255 : 165);
        if (opt.label) opt.label->setColor(sel ? kLabelSelected : kLabelDiffIdle);
    }
    refreshDifficultySummary();
}

void ForYouPreferencesPopup::refreshDemonButtons() {
    for (auto const& opt : m_demonOptions) {
        bool const sel = opt.value == m_demonDiff;
        if (opt.idleBg) opt.idleBg->setVisible(!sel);
        if (opt.activeBg) opt.activeBg->setVisible(sel);
        if (opt.icon) setSpritesOpacityRecursive(opt.icon, sel ? 255 : 185);
        if (opt.label) opt.label->setColor(sel ? kLabelSelected : kLabelIdle);
    }
}

void ForYouPreferencesPopup::refreshGameModeButtons() {
    for (auto const& opt : m_modeOptions) {
        bool const sel = opt.value == m_gameMode;
        if (opt.idleBg) opt.idleBg->setVisible(!sel);
        if (opt.activeBg) opt.activeBg->setVisible(sel);
        if (opt.icon) setSpritesOpacityRecursive(opt.icon, sel ? 255 : 185);
        if (opt.label) opt.label->setColor(sel ? kLabelSelected : kLabelIdle);
    }
}

void ForYouPreferencesPopup::refreshLengthButtons() {
    for (auto const& opt : m_lengthOptions) {
        bool const sel = opt.value == m_length;
        if (opt.idleBg) opt.idleBg->setVisible(!sel);
        if (opt.activeBg) opt.activeBg->setVisible(sel);
        if (opt.label) opt.label->setColor(sel ? kLabelSelected : kLabelIdle);
    }
}

void ForYouPreferencesPopup::refreshRatingTier() {
    for (auto const& opt : m_ratingOptions) {
        bool const sel = opt.value == m_ratingTier;
        if (opt.idleBg) opt.idleBg->setVisible(!sel);
        if (opt.activeBg) opt.activeBg->setVisible(sel);
        if (opt.icon) setSpritesOpacityRecursive(opt.icon, sel ? 255 : 185);
        if (opt.label) opt.label->setColor(sel ? kLabelSelected : kLabelIdle);
    }
    if (m_ratingName) {
        m_ratingName->setString(
            Localization::get().getString(ratingTierInfo(m_ratingTier).labelKey).c_str());
        m_ratingName->setScale(0.25f);
        paimon::ui::shrinkLabelToFit(m_ratingName, 104.f);
    }
}

void ForYouPreferencesPopup::refreshDemonRowVisibility() {
    bool const isDemon = m_difficulty == 60;
    if (m_demonRow) m_demonRow->setVisible(isDemon);
    if (m_demonMenu) {
        m_demonMenu->setEnabled(isDemon);
        m_demonMenu->setTouchEnabled(isDemon);
    }
    if (m_demonHint) m_demonHint->setVisible(!isDemon);
    refreshDifficultySummary();
}

void ForYouPreferencesPopup::refreshDifficultySummary() {
    if (!m_diffSummaryLabel) return;
    std::string summary = difficultyShortLabel(m_difficulty);
    if (m_difficulty == 60) {
        summary = fmt::format("Demon - {}", demonSubLabel(m_demonDiff));
    }
    m_diffSummaryLabel->setString(summary.c_str());
    m_diffSummaryLabel->setScale(0.26f);
    paimon::ui::shrinkLabelToFit(m_diffSummaryLabel, 180.f);
}

void ForYouPreferencesPopup::refreshTagsButton() {
    auto const [loved, avoided] = TasteProfile::get().pinnedTagCounts();
    int const total = loved + avoided;
    bool const hasActive = total > 0;

    if (m_tagsIdleBg) m_tagsIdleBg->setVisible(!hasActive);
    if (m_tagsActiveBg) m_tagsActiveBg->setVisible(hasActive);

    if (m_tagsLabel) {
        auto const base = Localization::get().getString("foryou.tags_button");
        std::string text = hasActive ? fmt::format("{} ({})", base, total) : base;
        m_tagsLabel->setString(text.c_str());
        m_tagsLabel->limitLabelWidth(92.f, 0.46f, 0.20f);
    }
}
