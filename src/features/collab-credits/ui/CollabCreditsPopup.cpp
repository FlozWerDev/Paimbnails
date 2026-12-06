#include "CollabCreditsPopup.hpp"

#include "../services/CollabCreditsService.hpp"
#include "../../community-base/services/CommunityClient.hpp"
#include "../../../core/ModAuthFlow.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/SpriteHelper.hpp"

#include <Geode/binding/GJAccountManager.hpp>
#include <Geode/binding/ProfilePage.hpp>

using namespace geode::prelude;

namespace paimon::collabs {

namespace {

namespace ui = paimon::ui;
using community::tx;

constexpr float kPopupW = 420.f;
constexpr float kPopupH = 290.f;
constexpr float kListW = 384.f;
constexpr float kListH = 152.f;
constexpr float kRowH = 30.f;
constexpr float kRowGap = 4.f;
constexpr float kRoleBtnW = 118.f;
constexpr float kRoleBtnScale = 0.5f;

struct RolePreset {
    char const* value;
    char const* es;
    char const* en;
};

constexpr RolePreset kRoles[] = {
    {"", "Rol: Ninguno", "Role: None"},
    {"Gameplay", "Rol: Gameplay", "Role: Gameplay"},
    {"Deco", "Rol: Deco", "Role: Deco"},
    {"Layout", "Rol: Layout", "Role: Layout"},
    {"Effects", "Rol: Efectos", "Role: Effects"},
    {"Verifier", "Rol: Verifier", "Role: Verifier"},
    {"Host", "Rol: Host", "Role: Host"},
    {"Sync", "Rol: Sync", "Role: Sync"},
};

bool isSpanish() {
    return std::string_view(tx("es", "en")) == "es";
}

std::string trimString(std::string const& s) {
    auto a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    auto b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

void setButtonEnabled(CCMenuItemSpriteExtra* btn, bool on) {
    if (!btn) return;
    btn->setEnabled(on);
    if (auto* rgba = typeinfo_cast<CCNodeRGBA*>(btn->getNormalImage())) {
        rgba->setCascadeOpacityEnabled(true);
        rgba->setOpacity(on ? 255 : 100);
    }
}

} // namespace

CollabCreditsPopup* CollabCreditsPopup::create(
    int levelID,
    std::string const& levelName,
    int creatorAccountID,
    std::string const& creatorName,
    ChangedCallback onChanged
) {
    return create(levelID, levelName, creatorAccountID, creatorName, std::nullopt, std::move(onChanged));
}

CollabCreditsPopup* CollabCreditsPopup::create(
    int levelID,
    std::string const& levelName,
    int creatorAccountID,
    std::string const& creatorName,
    std::optional<CollabLevelInfo> localLevelMeta,
    ChangedCallback onChanged
) {
    auto* ret = new CollabCreditsPopup();
    if (ret->init(levelID, levelName, creatorAccountID, creatorName, std::move(localLevelMeta), std::move(onChanged))) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

CollabCreditsPopup* CollabCreditsPopup::create(GJGameLevel* level, ChangedCallback onChanged) {
    if (!level) return nullptr;
    auto meta = CollabCreditsService::extractLevelMeta(level);
    return create(
        meta.levelID,
        meta.levelName,
        meta.creatorAccountID,
        meta.creatorName,
        meta,
        std::move(onChanged)
    );
}

bool CollabCreditsPopup::init(
    int levelID,
    std::string const& levelName,
    int creatorAccountID,
    std::string const& creatorName,
    std::optional<CollabLevelInfo> localLevelMeta,
    ChangedCallback onChanged
) {
    if (levelID <= 0) return false;
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;
    paimon::markDynamicPopup(this);

    m_levelID = levelID;
    m_levelName = levelName.empty() ? fmt::format("Level {}", levelID) : levelName;
    m_creatorAccountID = creatorAccountID;
    m_creatorName = creatorName;
    if (localLevelMeta && localLevelMeta->levelID == levelID) {
        m_localLevelMeta = std::move(localLevelMeta);
        if (m_creatorAccountID <= 0 && m_localLevelMeta->creatorAccountID > 0) {
            m_creatorAccountID = m_localLevelMeta->creatorAccountID;
        }
        if (m_creatorName.empty() && !m_localLevelMeta->creatorName.empty()) {
            m_creatorName = m_localLevelMeta->creatorName;
        }
    }
    m_onChanged = std::move(onChanged);

    this->setID("collab-credits-popup"_spr);
    this->setTitle(tx("Participantes del Collab", "Collab Participants"));
    this->addInfoButton(
        tx("Sistema de Collabs", "Collab System"),
        tx(
            "Aqui aparecen los jugadores que participaron en este nivel.\n\n"
            "<cy>Puntos por rate:</c>\n"
            "Star Rate: <cg>+1</c> | Featured: <cg>+2</c> | Epic: <co>+3</c> | "
            "Legendary: <cp>+4</c> | Mythic: <cb>+5</c>\n\n"
            "El <cy>creador que subio el nivel</c> no suma Collab Points en su propio nivel.\n"
            "Solo <cg>admins, moderadores</c> o el <cy>creador verificado</c> pueden modificar esta lista.",
            "Players who participated in this collab level appear here.\n\n"
            "<cy>Points by rate:</c>\n"
            "Star Rate: <cg>+1</c> | Featured: <cg>+2</c> | Epic: <co>+3</c> | "
            "Legendary: <cp>+4</c> | Mythic: <cb>+5</c>\n\n"
            "The <cy>host who uploaded the level</c> does not earn Collab Points for their own level.\n"
            "Only <cg>admins, moderators</c>, or the <cy>verified level creator</c> can edit this list."
        )
    );

    // Subtitle / level header bar
    auto* headerPanel = ui::makeInset({kListW, 30.f}, 95);
    headerPanel->setPosition({(kPopupW - kListW) * 0.5f, kPopupH - 72.f});
    m_mainLayer->addChild(headerPanel, 2);

    auto* lvlTitle = ui::makeLabel(m_levelName.c_str(), 190.f, 0.42f, ui::palette::gold);
    lvlTitle->setAnchorPoint({0.f, 0.5f});
    lvlTitle->setPosition({10.f, 15.f});
    headerPanel->addChild(lvlTitle);

    m_rateLabel = ui::makeLabel("", 115.f, 0.34f, ui::palette::muted);
    m_rateLabel->setAnchorPoint({1.f, 0.5f});
    m_rateLabel->setPosition({kListW - 36.f, 15.f});
    headerPanel->addChild(m_rateLabel);

    m_countLabel = ui::makeLabel("", 90.f, 0.3f, ui::palette::dim);
    m_countLabel->setAnchorPoint({0.5f, 0.5f});
    m_countLabel->setPosition({kPopupW * 0.5f, kPopupH - 80.f});
    m_mainLayer->addChild(m_countLabel, 3);

    auto* headerMenu = ui::makeZeroMenu();
    m_mainLayer->addChild(headerMenu, 5);
    if (auto* refSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_updateBtn_001.png")) {
        refSpr->setScale(0.45f);
        m_refreshBtn = CCMenuItemExt::createSpriteExtra(refSpr, [this](CCMenuItemSpriteExtra*) {
            onRefreshMeta();
        });
        m_refreshBtn->setPosition({(kPopupW + kListW) * 0.5f - 18.f, kPopupH - 57.f});
        m_refreshBtn->setVisible(false);
        headerMenu->addChild(m_refreshBtn);
    }

    // List container inset + ScrollLayer
    auto* listPanel = ui::makeInset({kListW, kListH}, 90);
    listPanel->setPosition({(kPopupW - kListW) * 0.5f, 54.f});
    m_mainLayer->addChild(listPanel, 2);

    m_scroll = ScrollLayer::create({kListW - 8.f, kListH - 8.f});
    if (m_scroll) m_scroll->setAnchorPoint({0.f, 0.f});
    m_scroll->setPosition({(kPopupW - kListW) * 0.5f + 4.f, 58.f});
    m_mainLayer->addChild(m_scroll, 4);

    m_statusLabel = ui::makeLabel(tx("Cargando participantes...", "Loading participants..."), kListW - 24.f, 0.35f, ui::palette::muted);
    m_statusLabel->setPosition({kPopupW * 0.5f, 54.f + kListH * 0.5f});
    m_mainLayer->addChild(m_statusLabel, 6);

    // Bottom editor container (rebuilt once permissions are known)
    m_editorContainer = CCNode::create();
    m_editorContainer->setPosition({0.f, 0.f});
    m_mainLayer->addChild(m_editorContainer, 5);

    load(true);

    if (!m_localLevelMeta || m_localLevelMeta->creatorAccountID <= 0) {
        WeakRef<CollabCreditsPopup> selfRef = this;
        m_levelLookupToken = CollabCreditsService::get().lookupLevelInGD(
            m_levelID,
            [selfRef](bool ok, CollabLevelInfo const& freshMeta, std::string const&) {
                auto self = selfRef.lock();
                if (!self) return;
                self->m_levelLookupToken = 0;
                if (!ok || freshMeta.levelID != self->m_levelID) return;
                self->m_localLevelMeta = freshMeta;
                if (self->m_creatorAccountID <= 0 && freshMeta.creatorAccountID > 0) {
                    self->m_creatorAccountID = freshMeta.creatorAccountID;
                }
                if (self->m_creatorName.empty() && !freshMeta.creatorName.empty()) {
                    self->m_creatorName = freshMeta.creatorName;
                }
                if (self->m_loaded && !self->m_data.canEdit && !self->m_busy) {
                    self->load(true);
                }
            }
        );
    }

    return true;
}

void CollabCreditsPopup::onClose(CCObject* sender) {
    CollabCreditsService::get().cancelGdLookup(m_userLookupToken);
    CollabCreditsService::get().cancelGdLookup(m_levelLookupToken);
    m_userLookupToken = 0;
    m_levelLookupToken = 0;
    paimon::ui::detachGeodeTextInputsRecursive(this);
    m_userInput = nullptr;
    PaimonPopup::onClose(sender);
}

void CollabCreditsPopup::load(bool force) {
    m_busy = true;
    if (m_statusLabel) {
        m_statusLabel->setVisible(true);
        m_statusLabel->setString(tx("Cargando participantes...", "Loading participants..."));
        m_statusLabel->setColor(ui::palette::muted);
    }

    WeakRef<CollabCreditsPopup> selfRef = this;
    CollabCreditsService::get().fetchLevelCollabs(
        m_levelID,
        [selfRef](bool ok, LevelCollabResponse const& data, std::string const& error) {
            auto self = selfRef.lock();
            if (!self) return;
            self->m_busy = false;
            if (!ok) {
                if (self->m_statusLabel) {
                    self->m_statusLabel->setVisible(true);
                    self->m_statusLabel->setString(error.empty() ? tx("Error al cargar.", "Failed to load.") : error.c_str());
                    self->m_statusLabel->setColor(ui::palette::danger);
                }
                self->renderEditorBar();
                return;
            }
            self->m_loaded = true;
            self->m_data = data;
            self->render();
        },
        force,
        m_creatorAccountID
    );
}

void CollabCreditsPopup::render() {
    bool const es = isSpanish();
    auto const tier = m_data.level.rateTier;
    int const pts = m_data.level.collabPoints;

    if (m_rateLabel) {
        std::string txt = pts > 0
            ? fmt::format("{} (+{} CP)", rateTierName(tier, es), pts)
            : std::string(rateTierName(tier, es));
        m_rateLabel->setString(txt.c_str());
        m_rateLabel->setColor(rateTierColor(tier));
        ui::shrinkLabelToFit(m_rateLabel, 125.f);
    }

    if (m_countLabel) {
        std::string cnt = es
            ? fmt::format("{} participante{}", m_data.participants.size(), m_data.participants.size() == 1 ? "" : "s")
            : fmt::format("{} participant{}", m_data.participants.size(), m_data.participants.size() == 1 ? "" : "s");
        if (m_data.canEdit && !m_data.editorRole.empty()) {
            cnt += fmt::format("  [{}]", m_data.editorRole);
        }
        m_countLabel->setString(cnt.c_str());
    }

    if (m_refreshBtn) {
        m_refreshBtn->setVisible(m_data.canEdit && m_data.exists);
        setButtonEnabled(m_refreshBtn, !m_busy);
    }

    renderList();
    renderEditorBar();

    if (m_onChanged) {
        m_onChanged(static_cast<int>(m_data.participants.size()));
    }
}

void CollabCreditsPopup::renderList() {
    if (!m_scroll || !m_scroll->m_contentLayer) return;
    auto* content = m_scroll->m_contentLayer;
    content->removeAllChildren();

    if (m_data.participants.empty()) {
        if (m_statusLabel) {
            m_statusLabel->setVisible(true);
            m_statusLabel->setString(
                m_data.canEdit
                    ? tx("Sin participantes aun. Agrega uno abajo.", "No participants yet. Add one below.")
                    : tx("Este nivel no tiene participantes registrados.", "No collab participants registered for this level.")
            );
            m_statusLabel->setColor(ui::palette::muted);
        }
        content->setContentSize({m_scroll->getContentWidth(), m_scroll->getContentHeight()});
        m_scroll->moveToTop();
        return;
    }

    if (m_statusLabel) m_statusLabel->setVisible(false);

    float const rowW = m_scroll->getContentWidth();
    size_t const n = m_data.participants.size();
    float const totalH = std::max(
        m_scroll->getContentHeight(),
        static_cast<float>(n) * (kRowH + kRowGap) + kRowGap
    );
    content->setContentSize({rowW, totalH});

    auto* rowMenu = ui::makeZeroMenu();
    rowMenu->setContentSize({rowW, totalH});
    content->addChild(rowMenu, 2);

    bool const es = isSpanish();
    float y = totalH - kRowGap - kRowH;

    for (size_t i = 0; i < n; ++i) {
        auto const& p = m_data.participants[i];

        auto* bg = ui::makeInset({rowW - 4.f, kRowH}, (i % 2 == 0) ? 95 : 65);
        bg->setPosition({2.f, y});
        content->addChild(bg, 1);

        // Clickable player name -> opens GD ProfilePage
        auto* nameLbl = ui::makeLabel(p.username.c_str(), 145.f, 0.4f, p.isHost ? ui::palette::gold : ui::palette::text);
        int accID = p.accountID;
        auto* nameBtn = CCMenuItemExt::createSpriteExtra(nameLbl, [accID](CCMenuItemSpriteExtra*) {
            if (accID <= 0) return;
            int ownID = GJAccountManager::get() ? GJAccountManager::get()->m_accountID : 0;
            if (auto* page = ProfilePage::create(accID, ownID == accID)) {
                paimon::community::showOnTop(page);
            }
        });
        nameBtn->setAnchorPoint({0.f, 0.5f});
        nameBtn->setPosition({12.f, y + kRowH * 0.5f});
        rowMenu->addChild(nameBtn);

        // Role badge
        if (!p.role.empty()) {
            auto* roleLbl = ui::makeLabel(p.role.c_str(), 88.f, 0.32f, ui::palette::info);
            roleLbl->setAnchorPoint({0.5f, 0.5f});
            roleLbl->setPosition({rowW * 0.54f, y + kRowH * 0.5f});
            content->addChild(roleLbl, 3);
        }

        // Earned points / Host indicator
        float const ptsX = m_data.canEdit ? (rowW - 40.f) : (rowW - 14.f);
        std::string ptsText;
        ccColor3B ptsColor = ui::palette::dim;
        if (p.isHost) {
            ptsText = es ? "Host (0 CP)" : "Host (0 CP)";
            ptsColor = ui::palette::warning;
        } else if (p.earnedPoints > 0) {
            ptsText = fmt::format("+{} CP", p.earnedPoints);
            ptsColor = rateTierColor(m_data.level.rateTier);
        } else {
            ptsText = es ? "Sin rate" : "0 CP";
            ptsColor = ui::palette::dim;
        }
        auto* ptsLbl = ui::makeLabel(ptsText.c_str(), 78.f, 0.34f, ptsColor);
        ptsLbl->setAnchorPoint({1.f, 0.5f});
        ptsLbl->setPosition({ptsX, y + kRowH * 0.5f});
        content->addChild(ptsLbl, 3);

        // Remove button for editors
        if (m_data.canEdit) {
            auto* delSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_deleteIcon_001.png");
            if (!delSpr) delSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_trashBtn_001.png");
            if (delSpr) {
                delSpr->setScale(0.55f);
                std::string uname = p.username;
                auto* delBtn = CCMenuItemExt::createSpriteExtra(delSpr, [this, accID, uname](CCMenuItemSpriteExtra*) {
                    onRemoveParticipant(accID, uname);
                });
                delBtn->setPosition({rowW - 18.f, y + kRowH * 0.5f});
                rowMenu->addChild(delBtn);
            }
        }

        y -= (kRowH + kRowGap);
    }

    m_scroll->moveToTop();
}

void CollabCreditsPopup::renderEditorBar() {
    if (!m_editorContainer) return;
    paimon::ui::detachGeodeTextInputsRecursive(m_editorContainer);
    m_editorContainer->removeAllChildren();
    m_userInput = nullptr;
    m_roleBtn = nullptr;
    m_addBtn = nullptr;

    float const barY = 27.f;

    if (m_data.canEdit) {
        auto* menu = ui::makeZeroMenu();
        m_editorContainer->addChild(menu, 2);

        m_userInput = TextInput::create(160.f, tx("Usuario GD...", "GD username..."), "chatFont.fnt");
        if (m_userInput) {
            m_userInput->setScale(0.85f);
            m_userInput->setMaxCharCount(24);
            m_userInput->setCommonFilter(CommonFilter::Text);
            m_userInput->setPosition({(kPopupW - kListW) * 0.5f + 72.f, barY});
            m_editorContainer->addChild(m_userInput, 3);
        }

        m_roleBtn = ui::makeButton(
            tx(kRoles[m_roleIndex].es, kRoles[m_roleIndex].en),
            [this] { onCycleRole(); },
            ui::Btn::Blue, kRoleBtnW, kRoleBtnScale, "bigFont.fnt"
        );
        m_roleBtn->setPosition({kPopupW * 0.5f + 38.f, barY});
        menu->addChild(m_roleBtn);

        m_addBtn = ui::makeButton(
            tx("Agregar", "Add"),
            [this] { onAddParticipant(); },
            ui::Btn::Green, 86.f, 0.5f, "bigFont.fnt"
        );
        m_addBtn->setPosition({(kPopupW + kListW) * 0.5f - 46.f, barY});
        menu->addChild(m_addBtn);
        setButtonEnabled(m_addBtn, !m_busy);
        return;
    }

    // Check if the logged-in user is the level creator (or local mod/admin) who hasn't verified yet
    auto identity = community::currentIdentity();
    bool const isLocalCreator = identity && m_creatorAccountID > 0 && identity->accountID == m_creatorAccountID;
    bool const isLocalMod = paimon::modauth::isVerified(false);
    if ((isLocalCreator || isLocalMod) && !community::hasAccountProof()) {
        auto* menu = ui::makeZeroMenu();
        m_editorContainer->addChild(menu, 2);
        auto* verifyBtn = ui::makeButton(
            tx("Verificar cuenta para editar", "Verify account to edit"),
            [this] {
                community::promptVerification();
            },
            ui::Btn::Cyan, 230.f, 0.5f, "bigFont.fnt"
        );
        verifyBtn->setPosition({kPopupW * 0.5f, barY});
        menu->addChild(verifyBtn);
        return;
    }

    auto* hint = ui::makeLabel(
        tx(
            "Solo admins, moderadores o el creador verificado pueden editar.",
            "Only admins, moderators, or the verified creator can edit."
        ),
        kListW - 12.f, 0.3f, ui::palette::dim
    );
    hint->setPosition({kPopupW * 0.5f, barY});
    m_editorContainer->addChild(hint, 2);
}

void CollabCreditsPopup::onCycleRole() {
    constexpr int kRoleCount = static_cast<int>(sizeof(kRoles) / sizeof(kRoles[0]));
    m_roleIndex = (m_roleIndex + 1) % kRoleCount;
    updateRoleLabel();
}

void CollabCreditsPopup::updateRoleLabel() {
    if (!m_roleBtn) return;
    auto const& preset = kRoles[m_roleIndex];
    if (auto* spr = ui::makeButtonSprite(tx(preset.es, preset.en), ui::Btn::Blue, kRoleBtnW, kRoleBtnScale, "bigFont.fnt")) {
        // m_roleBtn already carries kRoleBtnScale from ui::makeButton; avoid double-scaling.
        spr->setScale(1.f);
        m_roleBtn->setSprite(spr);
    }
}

void CollabCreditsPopup::onAddParticipant() {
    if (m_busy || !m_userInput) return;
    std::string username = trimString(m_userInput->getString());
    if (username.empty()) {
        PaimonNotify::show(tx("Escribe un nombre de usuario de GD.", "Enter a GD username."), NotificationIcon::Warning);
        return;
    }

    m_busy = true;
    setButtonEnabled(m_addBtn, false);
    std::string role = kRoles[m_roleIndex].value;

    auto submitAdd = [](Ref<CollabCreditsPopup> const& self, ResolvedGdUser const& gdUser, std::string const& selectedRole) {
        WeakRef<CollabCreditsPopup> innerRef = self.data();
        CollabCreditsService::get().addParticipant(
            self->m_levelID,
            gdUser.accountID,
            gdUser.username,
            selectedRole,
            self->m_localLevelMeta,
            [innerRef](bool ok, LevelCollabResponse const& data, std::string const& error) {
                auto popup = innerRef.lock();
                if (!popup) return;
                popup->m_busy = false;
                setButtonEnabled(popup->m_addBtn, true);
                if (!ok) {
                    PaimonNotify::show(error, NotificationIcon::Error);
                    return;
                }
                if (popup->m_userInput) popup->m_userInput->setString("");
                popup->m_data = data;
                popup->m_loaded = true;
                popup->render();
                PaimonNotify::show(tx("Participante guardado.", "Participant saved."), NotificationIcon::Success);
            }
        );
    };

    CollabCreditsService::get().cancelGdLookup(m_userLookupToken);
    CollabCreditsService::get().cancelGdLookup(m_levelLookupToken);
    m_userLookupToken = 0;
    m_levelLookupToken = 0;

    WeakRef<CollabCreditsPopup> selfRef = this;
    m_userLookupToken = CollabCreditsService::get().lookupUserInGD(
        username,
        [selfRef, role, submitAdd](bool ok, ResolvedGdUser const& gdUser, std::string const& error) {
            auto self = selfRef.lock();
            if (!self) return;
            self->m_userLookupToken = 0;
            if (!ok) {
                self->m_busy = false;
                setButtonEnabled(self->m_addBtn, true);
                PaimonNotify::show(error, NotificationIcon::Error);
                return;
            }

            if (self->m_localLevelMeta && self->m_localLevelMeta->levelID == self->m_levelID && self->m_localLevelMeta->creatorAccountID > 0) {
                submitAdd(self, gdUser, role);
                return;
            }

            CollabCreditsService::get().cancelGdLookup(self->m_levelLookupToken);
            self->m_levelLookupToken = CollabCreditsService::get().lookupLevelInGD(
                self->m_levelID,
                [selfRef, gdUser, role, submitAdd](bool levelOk, CollabLevelInfo const& freshMeta, std::string const&) {
                    auto popup = selfRef.lock();
                    if (!popup) return;
                    popup->m_levelLookupToken = 0;
                    if (levelOk && freshMeta.levelID == popup->m_levelID) {
                        popup->m_localLevelMeta = freshMeta;
                        if (popup->m_creatorAccountID <= 0 && freshMeta.creatorAccountID > 0) {
                            popup->m_creatorAccountID = freshMeta.creatorAccountID;
                        }
                        if (popup->m_creatorName.empty() && !freshMeta.creatorName.empty()) {
                            popup->m_creatorName = freshMeta.creatorName;
                        }
                    }
                    submitAdd(popup, gdUser, role);
                }
            );
        }
    );
}

void CollabCreditsPopup::onRemoveParticipant(int accountID, std::string const& username) {
    if (m_busy) return;
    m_busy = true;
    setButtonEnabled(m_addBtn, false);

    WeakRef<CollabCreditsPopup> selfRef = this;
    CollabCreditsService::get().removeParticipant(
        m_levelID,
        accountID,
        username,
        m_localLevelMeta,
        [selfRef](bool ok, LevelCollabResponse const& data, std::string const& error) {
            auto self = selfRef.lock();
            if (!self) return;
            self->m_busy = false;
            setButtonEnabled(self->m_addBtn, true);
            if (!ok) {
                PaimonNotify::show(error, NotificationIcon::Error);
                return;
            }
            self->m_data = data;
            self->render();
            PaimonNotify::show(tx("Participante eliminado.", "Participant removed."), NotificationIcon::Info);
        }
    );
}

void CollabCreditsPopup::onRefreshMeta() {
    if (m_busy) return;
    m_busy = true;
    setButtonEnabled(m_refreshBtn, false);

    CollabCreditsService::get().cancelGdLookup(m_levelLookupToken);
    m_levelLookupToken = 0;

    WeakRef<CollabCreditsPopup> selfRef = this;
    m_levelLookupToken = CollabCreditsService::get().lookupLevelInGD(
        m_levelID,
        [selfRef](bool levelOk, CollabLevelInfo const& freshMeta, std::string const&) {
            auto self = selfRef.lock();
            if (!self) return;
            self->m_levelLookupToken = 0;
            if (levelOk && freshMeta.levelID == self->m_levelID) {
                self->m_localLevelMeta = freshMeta;
                if (self->m_creatorAccountID <= 0 && freshMeta.creatorAccountID > 0) {
                    self->m_creatorAccountID = freshMeta.creatorAccountID;
                }
                if (self->m_creatorName.empty() && !freshMeta.creatorName.empty()) {
                    self->m_creatorName = freshMeta.creatorName;
                }
            }
            CollabCreditsService::get().refreshLevelMeta(
                self->m_levelID,
                self->m_localLevelMeta,
                [selfRef](bool ok, LevelCollabResponse const& data, std::string const& error) {
                    auto popup = selfRef.lock();
                    if (!popup) return;
                    popup->m_busy = false;
                    setButtonEnabled(popup->m_refreshBtn, true);
                    if (!ok) {
                        PaimonNotify::show(error, NotificationIcon::Error);
                        return;
                    }
                    popup->m_data = data;
                    popup->render();
                    PaimonNotify::show(tx("Rate y estadisticas actualizadas.", "Rate and stats refreshed."), NotificationIcon::Success);
                }
            );
        },
        true
    );
}

} // namespace paimon::collabs
