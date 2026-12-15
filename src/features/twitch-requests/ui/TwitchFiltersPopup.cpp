#include "../../../ui/PaimonPopup.hpp"
#include "TwitchFiltersPopup.hpp"

#include "../TwitchRequestFilters.hpp"
#include "../TwitchRequestManager.hpp"
#include "../../../ui/PaiConfigKit.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/UnicodeLabel.hpp"

#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/binding/GJDifficultySprite.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <memory>

using namespace cocos2d;
using namespace geode::prelude;

namespace kit = paimon::configkit;
namespace ui = paimon::ui;

namespace paimon::twitch {

namespace {

using paimon::loc::tx;

constexpr ccColor3B kTwitch = {145, 90, 255};
constexpr ccColor3B kOnColor = {255, 255, 255};
constexpr ccColor3B kOffColor = {96, 102, 120};

int childTouchPrio() {
    return CCDirector::get()->getTouchDispatcher()->getTargetPrio() - 2;
}

void applyFilters(std::function<void(RequestFilters&)> const& change) {
    auto& manager = TwitchRequestManager::get();
    auto filters = manager.filters();
    change(filters);
    manager.setFilters(filters);
}

void tintIcon(CCNode* node, bool on) {
    if (!node) return;
    if (auto* sprite = typeinfo_cast<CCSprite*>(node)) {
        sprite->setColor(on ? kOnColor : kOffColor);
        sprite->setOpacity(on ? 255 : 110);
    } else if (auto* label = typeinfo_cast<CCLabelBMFont*>(node)) {
        label->setColor(on ? kOnColor : kOffColor);
        label->setOpacity(on ? 255 : 110);
    }
    if (auto* children = node->getChildren()) {
        for (auto* child : CCArrayExt<CCNode*>(children)) tintIcon(child, on);
    }
}

CCLabelBMFont* makeTitle(char const* text, float maxWidth) {
    auto* label = CCLabelBMFont::create(text, "bigFont.fnt");
    label->setAnchorPoint({0.f, 1.f});
    label->setColor(kit::kTitleColor);
    label->limitLabelWidth(maxWidth, 0.40f, 0.1f);
    return label;
}

CCLabelBMFont* makeDesc(char const* text, float wrapWidth) {
    constexpr float kScale = 0.46f;
    auto* label = CCLabelBMFont::create(text, "chatFont.fnt", wrapWidth / kScale,
        kCCTextAlignmentLeft);
    label->setScale(kScale);
    label->setAnchorPoint({0.f, 1.f});
    label->setColor(kit::kDescColor);
    label->setOpacity(230);
    return label;
}

CCNode* makeChip(char const* text) {
    auto* label = CCLabelBMFont::create(text, "bigFont.fnt");
    label->setScale(0.5f);

    auto* holder = CCNode::create();
    auto const size = label->getScaledContentSize();
    holder->setContentSize({size.width + 12.f, 26.f});
    holder->setAnchorPoint({0.5f, 0.5f});
    holder->ignoreAnchorPointForPosition(false);
    label->setPosition(holder->getContentSize() / 2.f);
    holder->addChild(label);
    return holder;
}

std::string formatPerUser(double value) {
    int const count = static_cast<int>(std::lround(value));
    if (count == 0) return tx("Sin limite", "No limit");
    return count == 1 ? std::string(tx("1 nivel", "1 level")) : fmt::format(fmt::runtime(tx("{} niveles", "{} levels")), count);
}

std::string formatCooldown(double value) {
    int const seconds = static_cast<int>(std::lround(value));
    if (seconds == 0) return tx("Apagado", "Off");
    if (seconds < 60) return fmt::format("{} s", seconds);
    if (seconds % 60 == 0) return fmt::format("{} min", seconds / 60);
    return fmt::format("{}m {}s", seconds / 60, seconds % 60);
}

// row of checkable options: scale is applied to the CCMenuItemSpriteExtra (never inner sprite)
// so hitboxes match visuals accurately.
CCNode* makeMultiRow(
    float width,
    char const* title,
    char const* desc,
    std::vector<CCNode*> icons,
    uint32_t mask,
    std::function<void(uint32_t)> onChange,
    bool preventEmpty = false
) {
    constexpr float kPad = 6.f;
    constexpr float kGap = 4.f;

    auto* titleLabel = makeTitle(title, width - 20.f);
    auto* descLabel = desc && desc[0] != '\0' ? makeDesc(desc, width - 20.f) : nullptr;

    float iconWidth = 0.f;
    float iconHeight = 0.f;
    for (auto* icon : icons) {
        iconWidth = std::max(iconWidth, icon->getContentSize().width);
        iconHeight = std::max(iconHeight, icon->getContentSize().height);
    }

    float const count = static_cast<float>(std::max<size_t>(icons.size(), 1));
    float const room = width - 16.f - kGap * (count - 1.f);
    float const scale = std::min(0.85f, room / (count * std::max(iconWidth, 1.f)));
    // Extra +12px room so GJDifficultyName::Short text labels under sprites do not clip.
    float const bandHeight = iconHeight * scale + 12.f;

    float const titleHeight = titleLabel->getScaledContentSize().height;
    float const descHeight = descLabel ? descLabel->getScaledContentSize().height + 2.f : 0.f;
    float const rowHeight = kPad + titleHeight + descHeight + 4.f + bandHeight + kPad;

    auto* row = CCNode::create();
    row->setAnchorPoint({0.f, 0.f});
    row->setContentSize({width, rowHeight});
    row->addChild(ui::makeInset({width, rowHeight}, kit::kRowAlpha), -1);

    titleLabel->setPosition({10.f, rowHeight - kPad});
    row->addChild(titleLabel);
    if (descLabel) {
        descLabel->setPosition({10.f, rowHeight - kPad - titleHeight - 1.f});
        row->addChild(descLabel);
    }

    auto* menu = CCMenu::create();
    menu->setPosition({width / 2.f, bandHeight / 2.f + kPad + 2.f});
    menu->setContentSize({width - 12.f, bandHeight});
    menu->setTouchPriority(childTouchPrio());
    row->addChild(menu, 5);

    auto state = std::make_shared<uint32_t>(mask);
    auto items = std::make_shared<std::vector<CCNode*>>();
    auto restyle = [state, items] {
        for (size_t slot = 0; slot < items->size(); ++slot) {
            bool const on = (*state == 0) || (*state & (1u << slot));
            tintIcon((*items)[slot], on);
        }
    };

    for (size_t slot = 0; slot < icons.size(); ++slot) {
        auto* icon = icons[slot];
        items->push_back(icon);

        auto* button = CCMenuItemExt::createSpriteExtra(icon,
            [state, items, restyle, onChange, slot, preventEmpty](CCMenuItemSpriteExtra*) {
                uint32_t const all = (1u << items->size()) - 1;
                uint32_t const current = (*state == 0) ? all : (*state & all);
                uint32_t next = current ^ (1u << slot);
                if (next == 0) {
                    if (preventEmpty) return;
                    next = all;
                }
                *state = next;
                restyle();
                if (onChange) onChange(next);
            });
        button->setScale(scale);
        button->m_baseScale = scale;
        menu->addChild(button);
    }

    menu->setLayout(RowLayout::create()
        ->setGap(kGap)
        ->setAutoScale(false)
        ->setAxisAlignment(AxisAlignment::Center));
    restyle();
    return row;
}

class AddVideoRulePopup : public PaimonPopup {
public:
    static AddVideoRulePopup* create(std::function<void()> onAdded) {
        auto* ret = new AddVideoRulePopup();
        if (ret->init(std::move(onAdded))) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

protected:
    bool init(std::function<void()> onAdded) {
        if (!PaimonPopup::init(410.f, 270.f)) return false;
        m_onAdded = std::move(onAdded);
        setTitle(tx("Agregar regla de video", "Add Video Rule"));
        addCorners();
        paimon::markDynamicPopup(this);

        auto const content = m_mainLayer->getContentSize();
        float const innerW = kit::cardInnerWidth(content.width - 24.f);

        std::vector<CCNode*> faces;
        for (int slot = 0; slot < kDifficultySlotCount; ++slot) {
            CCNode* icon = GJDifficultySprite::create(
                difficultySlotSprite(slot), GJDifficultyName::Short);
            if (!icon) icon = makeChip(difficultySlotName(slot));
            faces.push_back(icon);
        }

        std::vector<CCNode*> rows;
        rows.push_back(kit::makeSelectRow(
            innerW,
            tx("Tipo de nivel", "Level type"),
            tx("Clasico, Plataformas o Todos.", "Classic, Platformer, or All."),
            modeFilterNames(), static_cast<int>(m_mode),
            [this](int index) {
                m_mode = static_cast<ModeFilter>(std::clamp(index, 0, kModeFilterCount - 1));
            }
        ));

        rows.push_back(makeMultiRow(
            innerW,
            tx("Dificultades (min. 1)", "Difficulties (min. 1)"),
            tx("Dificultades que exigiran enlace a video.", "Difficulties that require a video link."),
            std::move(faces), m_difficulties,
            [this](uint32_t mask) {
                m_difficulties = mask;
            },
            true
        ));

        rows.push_back(kit::makeButtonRow(
            innerW,
            tx("Guardar regla", "Save rule"),
            tx("Agregar regla a los filtros.", "Add rule to filters."),
            tx("Agregar", "Add"),
            [this] {
                applyFilters([this](RequestFilters& filters) {
                    VideoRequirementRule rule;
                    rule.mode = m_mode;
                    rule.difficulties = m_difficulties ? m_difficulties : (1u << 6);
                    filters.videoRules.push_back(rule);
                });
                auto cb = m_onAdded;
                onClose(nullptr);
                if (cb) cb();
            }
        ));

        auto* card = kit::makeCard(content.width - 24.f, tx("Nueva regla", "New rule"), {255, 120, 150}, rows);
        card->setPosition({12.f, 14.f});
        m_mainLayer->addChild(card);
        return true;
    }

    ModeFilter m_mode = ModeFilter::All;
    uint32_t m_difficulties = (1u << 6);
    std::function<void()> m_onAdded;
};

} // namespace

TwitchFiltersPopup* TwitchFiltersPopup::create() {
    auto* ret = new TwitchFiltersPopup();
    if (ret->init()) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

TwitchFiltersPopup::~TwitchFiltersPopup() {
    ui::detachGeodeTextInputsRecursive(this);
}

bool TwitchFiltersPopup::init() {
    if (!PaimonPopup::init(430.f, 300.f)) return false;
    setTitle(tx("Filtros y bloqueos", "Filters & Blocklist"));
    addCorners();
    addInfoButton(tx("Filtros y bloqueos", "Filters & Blocklist"),
        tx("Decide que niveles entran en la cola.\n\n"
        "<cg>Niveles:</c> filtra modo, dificultades y duracion. Lo oculto sigue guardado "
        "y se puede limpiar aparte.\n"
        "<co>Limites y video:</c> exige video en ciertas dificultades, cuentas verificadas "
        "o cooldown por persona.\n"
        "<cr>Bloqueados:</c> bloquea usuarios o IDs de nivel permanentes para que no entren.",
        "Choose which levels can enter the queue.\n\n"
        "<cg>Levels:</c> filter mode, difficulties, and length. Hidden entries remain saved "
        "and can be cleared separately.\n"
        "<co>Limits & video:</c> require video for certain difficulties, verified accounts, "
        "or per-user cooldown.\n"
        "<cr>Blocked:</c> permanently block users or level IDs from entering."));
    paimon::markDynamicPopup(this);

    auto const content = m_mainLayer->getContentSize();
    auto* tabs = kit::makeTabBar(content.width - 24.f,
        {tx("Niveles", "Levels"), tx("Limites y video", "Limits & video"), tx("Bloqueados", "Blocked")}, m_tab, [this](int idx) {
            m_tab = idx;
            scheduleRebuild();
        });
    if (tabs) {
        tabs->setPosition({12.f, content.height - 62.f});
        m_mainLayer->addChild(tabs, 5);
    }

    rebuild();
    scheduleUpdate();
    return true;
}

void TwitchFiltersPopup::scheduleRebuild() {
    Ref<TwitchFiltersPopup> self = this;
    Loader::get()->queueInMainThread([self] {
        if (self && self->getParent()) self->rebuild();
    });
}

void TwitchFiltersPopup::rebuild() {
    ui::detachGeodeTextInputsRecursive(m_scroll);
    m_blockLevelInput = nullptr;
    m_blockUserInput = nullptr;

    if (m_scroll) {
        m_scroll->removeFromParent();
        m_scroll = nullptr;
    }
    m_wheelTargetSet = false;

    auto& manager = TwitchRequestManager::get();
    auto const filters = manager.filters();
    auto const content = m_mainLayer->getContentSize();
    float const scrollW = content.width - 24.f;
    float const scrollH = content.height - 76.f;
    float const innerW = kit::cardInnerWidth(scrollW);

    std::vector<CCNode*> items;

    if (m_tab == 0) {
        std::vector<CCNode*> faces;
        for (int slot = 0; slot < kDifficultySlotCount; ++slot) {
            CCNode* icon = GJDifficultySprite::create(
                difficultySlotSprite(slot), GJDifficultyName::Short);
            if (!icon) icon = makeChip(difficultySlotName(slot));
            faces.push_back(icon);
        }

        std::vector<CCNode*> chips;
        for (int slot = 0; slot < kLengthSlotCount; ++slot) {
            chips.push_back(makeChip(lengthSlotName(slot)));
        }

        std::vector<CCNode*> rows;
        rows.push_back(kit::makeSelectRow(
            innerW,
            tx("Modo", "Mode"),
            tx("Solo clasicos, solo plataformas o los dos.", "Classic only, platformer only, or both."),
            modeFilterNames(), static_cast<int>(filters.mode),
            [](int index) {
                applyFilters([index](RequestFilters& f) {
                    f.mode = static_cast<ModeFilter>(
                        std::clamp(index, 0, kModeFilterCount - 1));
                });
            }
        ));

        rows.push_back(makeMultiRow(
            innerW,
            tx("Dificultad", "Difficulty"),
            tx("Sin rate usa las estrellas pedidas; con rate usa la dificultad actual.", "Unrated uses requested stars; rated uses current difficulty."),
            std::move(faces), filters.difficulties,
            [](uint32_t mask) {
                applyFilters([mask](RequestFilters& f) { f.difficulties = mask; });
            }
        ));

        // Quick preset buttons for difficulties.
        auto* presetRow = CCNode::create();
        presetRow->setAnchorPoint({0.f, 0.f});
        presetRow->setContentSize({innerW, 28.f});
        presetRow->addChild(ui::makeInset({innerW, 28.f}, kit::kRowAlpha), -1);
        auto* pMenu = ui::makeZeroMenu("diff-presets-menu");
        pMenu->setTouchPriority(childTouchPrio());
        presetRow->addChild(pMenu, 5);
        std::vector<CCMenuItem*> pBtns;
        auto addPreset = [&](char const* lbl, uint32_t mask, ui::Btn skin) {
            if (auto* b = ui::makeButton(lbl, [this, mask] {
                    applyFilters([mask](RequestFilters& f) { f.difficulties = mask; });
                    this->scheduleRebuild();
                }, skin, 0.f, 0.52f)) {
                pMenu->addChild(b);
                pBtns.push_back(b);
            }
        };
        addPreset(tx("Todas", "All"), kAllDifficulties, ui::Btn::Green);
        addPreset(tx("Sin Demons", "No Demons"), kAllDifficulties & ~(1u << 6), ui::Btn::Cyan);
        addPreset(tx("Solo Demons", "Demons Only"), (1u << 6), ui::Btn::Pink);
        ui::layoutButtonRow(pBtns, 8.f, innerW - 8.f, 14.f, 6.f, ui::RowAlign::Center);
        rows.push_back(presetRow);

        rows.push_back(makeMultiRow(
            innerW,
            tx("Longitud", "Length"),
            tx("Solo cuenta en niveles clasicos.", "Only applies to classic levels."),
            std::move(chips), filters.lengths,
            [](uint32_t mask) {
                applyFilters([mask](RequestFilters& f) { f.lengths = mask; });
            }
        ));

        items.push_back(kit::makeCard(scrollW, tx("Que niveles aceptas", "Accepted Levels"), kTwitch, rows));

        items.push_back(kit::makeCard(scrollW, tx("Ocultos en la cola", "Hidden in Queue"), {115, 215, 255}, {
            kit::makeButtonRow(
                innerW,
                tx("Quitar los ocultos", "Remove hidden"),
                fmt::format(fmt::runtime(tx("Ahora hay {} pedidos fuera del filtro.", "Currently {} requests fail the filters.")),
                    manager.filteredCount()).c_str(),
                tx("Quitar", "Remove"),
                [this] { this->onRemoveFiltered(); },
                ui::Btn::Red
            ),
        }));
    } else if (m_tab == 1) {
        std::vector<CCNode*> videoRows;
        for (size_t i = 0; i < filters.videoRules.size(); ++i) {
            auto const& rule = filters.videoRules[i];
            videoRows.push_back(kit::makeButtonRow(
                innerW,
                fmt::format(fmt::runtime(tx("Regla #{}", "Rule #{}")), i + 1).c_str(),
                videoRuleSummary(rule).c_str(),
                tx("Quitar", "Remove"),
                [this, i] {
                    applyFilters([i](RequestFilters& f) {
                        if (i < f.videoRules.size()) {
                            f.videoRules.erase(f.videoRules.begin() + static_cast<std::ptrdiff_t>(i));
                        }
                    });
                    this->scheduleRebuild();
                },
                ui::Btn::Red
            ));
        }

        videoRows.push_back(kit::makeButtonRow(
            innerW,
            tx("Agregar regla de video", "Add video rule"),
            tx("Exige video obligatorio para tipos o dificultades concretas.", "Require a video link for specific types or difficulties."),
            tx("Agregar", "Add"),
            [this] {
                WeakRef<TwitchFiltersPopup> self = this;
                auto* popup = AddVideoRulePopup::create([self] {
                    if (auto locked = self.lock(); locked && locked->getParent()) {
                        locked->scheduleRebuild();
                    }
                });
                kit::showAbove(popup, this);
            },
            ui::Btn::Green
        ));

        items.push_back(kit::makeCard(scrollW, tx("Video obligatorio", "Required Video"), {255, 120, 150}, videoRows));

        items.push_back(kit::makeCard(scrollW, tx("Limites por usuario", "User Limits"), {255, 175, 95}, {
            kit::makeToggleRow(
                innerW,
                tx("Solo usuarios verificados", "Verified users only"),
                tx("Exige una cuenta de GD verificada por la pagina web.", "Requires a GD account verified via the web page."),
                filters.verifiedOnly,
                [](bool value) {
                    applyFilters([value](RequestFilters& f) { f.verifiedOnly = value; });
                }
            ),
            kit::makeSliderRow(
                innerW,
                tx("Niveles por usuario", "Levels per user"),
                tx("Maximo de pedidos pendientes a la vez.", "Max pending requests at once."),
                filters.maxPerUser, 0.0, 20.0,
                formatPerUser,
                [](double value) {
                    int const count = static_cast<int>(std::lround(value));
                    applyFilters([count](RequestFilters& f) { f.maxPerUser = count; });
                }
            ),
            kit::makeSliderRow(
                innerW,
                tx("Cooldown por usuario", "User cooldown"),
                tx("Espera entre dos pedidos aceptados de la misma persona.", "Wait time between two accepted requests from the same user."),
                filters.cooldownSeconds, 0.0, 300.0,
                formatCooldown,
                [](double value) {
                    int const seconds = static_cast<int>(std::lround(value));
                    applyFilters([seconds](RequestFilters& f) { f.cooldownSeconds = seconds; });
                }
            ),
            kit::makeToggleRow(
                innerW,
                tx("Bloquear niveles repetidos", "Block duplicate levels"),
                tx("No deja que la misma ID entre dos veces en la cola.", "Prevents the same ID from entering the queue twice."),
                filters.blockDuplicates,
                [](bool value) {
                    applyFilters([value](RequestFilters& f) { f.blockDuplicates = value; });
                }
            ),
        }));
    } else {
        // Blocklist tab
        auto addBlockLevelRow = [&]() -> CCNode* {
            auto* row = CCNode::create();
            row->setAnchorPoint({0.f, 0.f});
            row->setContentSize({innerW, 38.f});
            row->addChild(ui::makeInset({innerW, 38.f}, kit::kRowAlpha), -1);

            m_blockLevelInput = TextInput::create(innerW - 110.f, tx("ID del nivel a bloquear...", "Level ID to block..."), "chatFont.fnt");
            if (m_blockLevelInput) {
                m_blockLevelInput->setCommonFilter(CommonFilter::Uint);
                m_blockLevelInput->setMaxCharCount(12);
                m_blockLevelInput->setPosition({(innerW - 110.f) / 2.f + 8.f, 19.f});
                row->addChild(m_blockLevelInput);
            }
            auto* menu = ui::makeZeroMenu("block-level-menu");
            menu->setTouchPriority(childTouchPrio());
            row->addChild(menu, 5);
            if (auto* btn = ui::makeButton(tx("Bloquear ID", "Block ID"), [this] {
                    if (!m_blockLevelInput) return;
                    std::string s(m_blockLevelInput->getString());
                    int id = 0;
                    auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), id);
                    if (ec != std::errc{} || ptr != s.data() + s.size() || id <= 0) {
                        PaimonNotify::show(tx("Escribe una ID numerica valida", "Enter a valid numeric ID"), NotificationIcon::Warning);
                        return;
                    }
                    TwitchRequestManager::get().blockLevel(id);
                    m_blockLevelInput->setString("");
                    this->scheduleRebuild();
                }, ui::Btn::Red, 88.f, 0.56f)) {
                btn->setPosition({innerW - 50.f, 19.f});
                menu->addChild(btn);
            }
            return row;
        };

        auto addBlockUserRow = [&]() -> CCNode* {
            auto* row = CCNode::create();
            row->setAnchorPoint({0.f, 0.f});
            row->setContentSize({innerW, 38.f});
            row->addChild(ui::makeInset({innerW, 38.f}, kit::kRowAlpha), -1);

            m_blockUserInput = TextInput::create(innerW - 110.f, tx("Usuario a bloquear...", "User to block..."), "chatFont.fnt");
            if (m_blockUserInput) {
                ui::enableUnicodeTextInput(m_blockUserInput, CommonFilter::Text);
                m_blockUserInput->setMaxCharCount(64);
                m_blockUserInput->setPosition({(innerW - 110.f) / 2.f + 8.f, 19.f});
                row->addChild(m_blockUserInput);
            }
            auto* menu = ui::makeZeroMenu("block-user-menu");
            menu->setTouchPriority(childTouchPrio());
            row->addChild(menu, 5);
            if (auto* btn = ui::makeButton(tx("Bloquear", "Block"), [this] {
                    if (!m_blockUserInput) return;
                    std::string who(m_blockUserInput->getString());
                    if (who.empty()) {
                        PaimonNotify::show(tx("Escribe un nombre de usuario", "Enter a username"), NotificationIcon::Warning);
                        return;
                    }
                    TwitchRequestManager::get().blockUser(platformFromIndex(m_blockPlatformIdx), std::move(who));
                    m_blockUserInput->setString("");
                    this->scheduleRebuild();
                }, ui::Btn::Red, 88.f, 0.56f)) {
                btn->setPosition({innerW - 50.f, 19.f});
                menu->addChild(btn);
            }
            return row;
        };

        items.push_back(kit::makeCard(scrollW, tx("Agregar a lista negra", "Add to Blocklist"), ui::palette::danger, {
            addBlockLevelRow(),
            kit::makeSelectRow(
                innerW,
                tx("Plataforma del usuario", "User platform"),
                "",
                {"Twitch", "YouTube", "Kick", "TikTok", "Web"},
                m_blockPlatformIdx,
                [this](int idx) { m_blockPlatformIdx = idx; }
            ),
            addBlockUserRow(),
        }));

        std::vector<CCNode*> blockedRows;
        for (auto const& user : manager.blockedUsers()) {
            blockedRows.push_back(kit::makeButtonRow(
                innerW,
                ("@" + user.label).c_str(),
                platformName(user.platform),
                tx("Quitar", "Remove"),
                [this, p = user.platform, k = user.key] {
                    TwitchRequestManager::get().unblockUser(p, k);
                    this->scheduleRebuild();
                },
                ui::Btn::Red
            ));
        }
        for (int id : manager.blockedLevels()) {
            blockedRows.push_back(kit::makeButtonRow(
                innerW,
                fmt::format(fmt::runtime(tx("Nivel ID {}", "Level ID {}")), id).c_str(),
                tx("Nivel bloqueado", "Blocked level"),
                tx("Quitar", "Remove"),
                [this, id] {
                    TwitchRequestManager::get().unblockLevel(id);
                    this->scheduleRebuild();
                },
                ui::Btn::Red
            ));
        }
        if (blockedRows.empty()) {
            blockedRows.push_back(kit::makeHint(innerW,
                tx("No hay usuarios ni niveles bloqueados.", "No blocked users or levels.")));
        } else {
            blockedRows.push_back(kit::makeButtonRow(
                innerW,
                tx("Vaciar bloqueos", "Clear blocklist"),
                tx("Permite que todos vuelvan a enviar pedidos.", "Allows everyone to send requests again."),
                tx("Vaciar", "Clear"),
                [this] {
                    TwitchRequestManager::get().clearBlocklist();
                    this->scheduleRebuild();
                },
                ui::Btn::Red
            ));
        }
        items.push_back(kit::makeCard(scrollW, tx("Lista de bloqueados", "Blocklist"), {255, 175, 95}, blockedRows));
    }

    m_scroll = kit::makeScrollStack({scrollW, scrollH}, items);
    if (m_scroll) {
        m_scroll->setPosition({12.f, 8.f});
        m_mainLayer->addChild(m_scroll);
    }
}

void TwitchFiltersPopup::onRemoveFiltered() {
    size_t const removed = TwitchRequestManager::get().removeFiltered();
    if (removed == 0) {
        PaimonNotify::show(tx("No hay pedidos ocultos", "No hidden requests"), NotificationIcon::Info);
        return;
    }
    PaimonNotify::show(
        fmt::format(fmt::runtime(tx("{} pedidos quitados", "Removed {} requests")), removed), NotificationIcon::Success);
    scheduleRebuild();
}

void TwitchFiltersPopup::update(float dt) {
    if (!kit::hasPopupAbove(this)) {
        kit::stepWheelScroll(m_scroll, m_wheelTargetY, m_wheelTargetSet, dt);
    }
}

bool TwitchFiltersPopup::scrollWheel(float x, float y) {
    if (kit::hasPopupAbove(this)) return false;
    if (kit::queueWheelScroll(m_scroll, x, y, m_wheelTargetY, m_wheelTargetSet)) return true;
    return PaimonPopup::scrollWheel(x, y);
}

} // namespace paimon::twitch
