#include "PaimonModsPanel.hpp"
#include "ModDetailPopup.hpp"
#include "ModPublishPopup.hpp"
#include "ModSettingsPopup.hpp"
#include "../../forge/PaiForgeLayer.hpp"
#include "../../kernel/PaimonKernel.hpp"
#include "../../kernel/StarterMods.hpp"

#include "../../../../core/ModAuthFlow.hpp"
#include "../../../../ui/PaimonUI.hpp"
#include "../../../../utils/FileDialog.hpp"
#include "../../../../utils/Localization.hpp"
#include "../../../../utils/PaimonNotification.hpp"

#include <Geode/binding/GJAccountManager.hpp>
#include <algorithm>

using namespace geode::prelude;

namespace paimon::mods {

namespace {

using paimon::loc::tx;

float getScrollFromTop(ScrollLayer* s) {
    if (!s || !s->m_contentLayer) return 0.f;
    float minY = std::min(0.f, s->getContentSize().height - s->m_contentLayer->getContentSize().height);
    return std::max(0.f, s->m_contentLayer->getPositionY() - minY);
}

void restoreScrollFromTop(ScrollLayer* s, float fromTop, bool resetToTop) {
    if (!s || !s->m_contentLayer) return;
    if (resetToTop) {
        s->moveToTop();
        return;
    }
    float minY = std::min(0.f, s->getContentSize().height - s->m_contentLayer->getContentSize().height);
    s->m_contentLayer->setPositionY(std::clamp(minY + fromTop, minY, 0.f));
}

} // namespace

PaimonModsPanel* PaimonModsPanel::create(CCSize size, bool gdMode) {
    auto ret = new PaimonModsPanel();
    if (ret && ret->init(size, gdMode)) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool PaimonModsPanel::init(CCSize size, bool gdMode) {
    if (!CCNodeRGBA::init()) return false;
    m_gdMode = gdMode;
    setContentSize(size);
    setAnchorPoint({0.f, 0.f});
    buildUI();
    return true;
}

void PaimonModsPanel::setupGlassChrome() {}

bool PaimonModsPanel::handleScrollWheel(float vertical, float) {
    if (!m_scroll || !m_scroll->getParent() || !m_scroll->m_contentLayer) return false;
    CCPoint local = m_scroll->convertToNodeSpace(geode::cocos::getMousePos());
    CCRect rect{{0.f, 0.f}, m_scroll->getContentSize()};
    if (!rect.containsPoint(local)) return false;
    m_scroll->enableScrollWheel(false);
    if (std::abs(vertical) < 0.001f) return true;
    auto* content = m_scroll->m_contentLayer;
    float minY = std::min(0.f, m_scroll->getContentSize().height - content->getContentSize().height);
    float ny = std::clamp(content->getPositionY() + vertical, minY, 0.f);
    content->setPositionY(ny);
    return true;
}

void PaimonModsPanel::onTabActivated() {
    PaimonKernel::get().boot();
    if (!m_hasActivated) {
        m_hasActivated = true;
        PaimonModsClient::get().checkUpdatesAndQuarantine();
    }
    refreshCurrentTab(true);
}

void PaimonModsPanel::buildUI() {
    auto const W = getContentSize().width;
    auto const H = getContentSize().height;

    m_topMenu = paimon::ui::makeZeroMenu("paimon-mods-top-menu"_spr);
    addChild(m_topMenu, 6);

    float topY = H - 15.f;
    m_tabStoreBtn = paimon::ui::makeButton(tx("Tienda", "Store"), [this] { switchSubTab(SubTab::Store); },
        paimon::ui::Btn::Green, 62.f, 0.44f);
    m_tabInstBtn = paimon::ui::makeButton(tx("Instalados", "Installed"), [this] { switchSubTab(SubTab::Installed); },
        paimon::ui::Btn::Gray, 78.f, 0.44f);
    m_tabMineBtn = paimon::ui::makeButton(tx("Mis Mods", "My Mods"), [this] { switchSubTab(SubTab::Mine); },
        paimon::ui::Btn::Gray, 70.f, 0.44f);
    m_tabModBtn = paimon::ui::makeButton(tx("Pendientes", "Pending"), [this] { switchSubTab(SubTab::Moderation); },
        paimon::ui::Btn::Pink, 78.f, 0.44f);
    m_tabModBtn->setVisible(false);

    m_tabStoreBtn->setPosition({38.f, topY});
    m_tabInstBtn->setPosition({112.f, topY});
    m_tabMineBtn->setPosition({190.f, topY});
    m_tabModBtn->setPosition({268.f, topY});
    m_topMenu->addChild(m_tabStoreBtn);
    m_topMenu->addChild(m_tabInstBtn);
    m_topMenu->addChild(m_tabMineBtn);
    m_topMenu->addChild(m_tabModBtn);

    // Right actions: Local .pmod import + PaiForge
    auto* importBtn = paimon::ui::makeButton("+ .pmod", [this] { onImportLocalPmod(); },
        paimon::ui::Btn::Cyan, 68.f, 0.44f);
    auto* forgeBtn = paimon::ui::makeButton("+ PaiForge", [this] { onNewModForge(); },
        paimon::ui::Btn::Blue, 80.f, 0.44f);
    forgeBtn->setPosition({W - 46.f, topY});
    importBtn->setPosition({W - 124.f, topY});
    m_topMenu->addChild(importBtn);
    m_topMenu->addChild(forgeBtn);

    // Filter bar (search + sort + FairPlay)
    float filterY = H - 41.f;
    m_searchInput = TextInput::create(180.f, tx("Buscar mods...", "Search mods..."), "chatFont.fnt");
    m_searchInput->setScale(0.78f);
    m_searchInput->setPosition({78.f, filterY});
    m_searchInput->setCallback([this](std::string const& txt) {
        m_query = txt;
        if (m_subTab == SubTab::Store) fetchStore(true);
        else if (m_subTab == SubTab::Installed) rebuildInstalledList(true);
    });
    addChild(m_searchInput, 5);

    m_filterMenu = paimon::ui::makeZeroMenu("paimon-mods-filter-menu"_spr);
    addChild(m_filterMenu, 6);

    m_sortBtn = paimon::ui::makeButton(tx("Destacados", "Featured"), [this] { onCycleSort(); },
        paimon::ui::Btn::Gray, 82.f, 0.40f);
    m_sortBtn->setPosition({205.f, filterY});
    m_filterMenu->addChild(m_sortBtn);

    m_fairBtn = paimon::ui::makeButton("Fair Play", [this] {
        m_fairPlayOnly = !m_fairPlayOnly;
        paimon::ui::setButtonSkin(m_fairBtn, m_fairPlayOnly ? paimon::ui::Btn::Green : paimon::ui::Btn::Gray);
        if (m_subTab == SubTab::Store) fetchStore(true);
    }, paimon::ui::Btn::Gray, 70.f, 0.40f);
    m_fairBtn->setPosition({285.f, filterY});
    m_filterMenu->addChild(m_fairBtn);

    auto* refreshBtn = paimon::ui::makeButton(tx("Actualizar", "Refresh"), [this] { refreshCurrentTab(false, true); },
        paimon::ui::Btn::Cyan, 74.f, 0.40f);
    refreshBtn->setPosition({W - 44.f, filterY});
    m_filterMenu->addChild(refreshBtn);

    // Main list area
    float listH = H - 64.f;
    auto* listBg = paimon::ui::makeInset({W - 8.f, listH}, 88);
    listBg->setPosition({4.f, 4.f});
    addChild(listBg, 1);

    m_scroll = ScrollLayer::create({W - 14.f, listH - 6.f});
    m_scroll->setAnchorPoint({0.f, 0.f});
    m_scroll->setPosition({7.f, 7.f});
    m_scroll->setStealingTouches(true);
    addChild(m_scroll, 3);

    m_statusLbl = paimon::ui::makeLabel("", W - 40.f, 0.36f, paimon::ui::palette::muted);
    m_statusLbl->setPosition({W * 0.5f, listH * 0.5f});
    addChild(m_statusLbl, 4);

    updateSubTabButtons();
}

void PaimonModsPanel::switchSubTab(SubTab tab) {
    m_subTab = tab;
    updateSubTabButtons();
    refreshCurrentTab(true);
}

void PaimonModsPanel::updateSubTabButtons() {
    paimon::ui::setButtonSkin(m_tabStoreBtn, m_subTab == SubTab::Store ? paimon::ui::Btn::Green : paimon::ui::Btn::Gray);
    paimon::ui::setButtonSkin(m_tabInstBtn, m_subTab == SubTab::Installed ? paimon::ui::Btn::Green : paimon::ui::Btn::Gray);
    paimon::ui::setButtonSkin(m_tabMineBtn, m_subTab == SubTab::Mine ? paimon::ui::Btn::Green : paimon::ui::Btn::Gray);
    if (m_tabModBtn) {
        m_tabModBtn->setVisible(m_canModerate);
        paimon::ui::setButtonSkin(m_tabModBtn, m_subTab == SubTab::Moderation ? paimon::ui::Btn::Green : paimon::ui::Btn::Pink);
    }
}

void PaimonModsPanel::refreshCurrentTab(bool resetScroll, bool forceRefresh) {
    switch (m_subTab) {
        case SubTab::Store:      fetchStore(resetScroll, forceRefresh); break;
        case SubTab::Installed:  rebuildInstalledList(resetScroll); break;
        case SubTab::Mine:       fetchMine(resetScroll, forceRefresh); break;
        case SubTab::Moderation: fetchQueue(resetScroll, forceRefresh); break;
    }
}

void PaimonModsPanel::onCycleSort() {
    if (m_sort == "featured") { m_sort = "top"; }
    else if (m_sort == "top") { m_sort = "new"; }
    else if (m_sort == "new") { m_sort = "downloads"; }
    else { m_sort = "featured"; }

    char const* label = tx("Destacados", "Featured");
    if (m_sort == "top") label = "Top *";
    else if (m_sort == "new") label = tx("Nuevos", "New");
    else if (m_sort == "downloads") label = tx("Descargas", "Downloads");
    if (auto* sp = typeinfo_cast<ButtonSprite*>(m_sortBtn->getNormalImage())) {
        sp->setString(label);
    }
    if (m_subTab == SubTab::Store) fetchStore(true);
}

void PaimonModsPanel::fetchStore(bool resetScroll, bool forceRefresh) {
    float savedScroll = getScrollFromTop(m_scroll);
    bool hasCached = !m_storeMods.empty() && m_query.empty();
    if (hasCached) {
        rebuildStoreList(m_storeMods, tx("Aun no hay mods aprobados. Crea uno en PaiForge!", "No approved mods yet. Create one in PaiForge!"), resetScroll);
    } else {
        m_statusLbl->setVisible(true);
        m_statusLbl->setString(tx("Cargando tienda de Paimon Mods...", "Loading Paimon Mods store..."));
        m_scroll->m_contentLayer->removeAllChildren();
    }

    WeakRef<PaimonModsPanel> self = this;
    PaimonModsClient::get().listMods(m_sort, m_category, m_fairPlayOnly, m_query, 0, 24,
        [self, resetScroll, savedScroll, hasCached](StoreListResult const& res) {
            auto p = self.lock();
            if (!p) return;
            p->m_canModerate = res.viewer.canModerate || paimon::modauth::isVerified(false);
            p->updateSubTabButtons();
            if (!res.ok) {
                if (hasCached && p->m_subTab == SubTab::Store) {
                    PaimonNotify::show(res.error, NotificationIcon::Warning);
                } else {
                    p->m_statusLbl->setVisible(true);
                    p->m_statusLbl->setString(res.error.c_str());
                }
                return;
            }
            p->m_storeMods = res.mods;
            if (p->m_subTab == SubTab::Store) {
                p->rebuildStoreList(p->m_storeMods, tx("Aun no hay mods aprobados. Crea uno en PaiForge!", "No approved mods yet. Create one in PaiForge!"), resetScroll);
                if (!resetScroll) restoreScrollFromTop(p->m_scroll, savedScroll, false);
            }
        }, forceRefresh);
}

void PaimonModsPanel::fetchMine(bool resetScroll, bool forceRefresh) {
    float savedScroll = getScrollFromTop(m_scroll);
    bool hasCached = !m_myMods.empty();
    if (hasCached) {
        rebuildStoreList(m_myMods, tx("No has publicado mods aun. Usa + PaiForge!", "You haven't published any mods yet. Use + PaiForge!"), resetScroll);
    } else {
        m_statusLbl->setVisible(true);
        m_statusLbl->setString(tx("Cargando tus mods enviados...", "Loading your submitted mods..."));
        m_scroll->m_contentLayer->removeAllChildren();
    }

    WeakRef<PaimonModsPanel> self = this;
    PaimonModsClient::get().listMine([self, resetScroll, savedScroll, hasCached](StoreListResult const& res) {
        auto p = self.lock();
        if (!p) return;
        if (!res.ok) {
            if (hasCached && p->m_subTab == SubTab::Mine) {
                PaimonNotify::show(res.error, NotificationIcon::Warning);
            } else {
                p->m_statusLbl->setVisible(true);
                p->m_statusLbl->setString(res.error.c_str());
            }
            return;
        }
        p->m_myMods = res.mods;
        if (p->m_subTab == SubTab::Mine) {
            p->rebuildStoreList(p->m_myMods, tx("No has publicado mods aun. Usa + PaiForge!", "You haven't published any mods yet. Use + PaiForge!"), resetScroll);
            if (!resetScroll) restoreScrollFromTop(p->m_scroll, savedScroll, false);
        }
    }, forceRefresh);
}

void PaimonModsPanel::fetchQueue(bool resetScroll, bool forceRefresh) {
    float savedScroll = getScrollFromTop(m_scroll);
    bool hasCached = !m_queueMods.empty();
    if (hasCached) {
        rebuildStoreList(m_queueMods, tx("Cola de pendientes limpia!", "Pending queue is clear!"), resetScroll);
    } else {
        m_statusLbl->setVisible(true);
        m_statusLbl->setString(tx("Cargando cola de pendientes...", "Loading pending queue..."));
        m_scroll->m_contentLayer->removeAllChildren();
    }

    WeakRef<PaimonModsPanel> self = this;
    PaimonModsClient::get().listModerationQueue([self, resetScroll, savedScroll, hasCached](StoreListResult const& res) {
        auto p = self.lock();
        if (!p) return;
        if (!res.ok) {
            if (hasCached && p->m_subTab == SubTab::Moderation) {
                PaimonNotify::show(res.error, NotificationIcon::Warning);
            } else {
                p->m_statusLbl->setVisible(true);
                p->m_statusLbl->setString(res.error.c_str());
            }
            return;
        }
        p->m_queueMods = res.mods;
        if (p->m_subTab == SubTab::Moderation) {
            p->rebuildStoreList(p->m_queueMods, tx("Cola de pendientes limpia!", "Pending queue is clear!"), resetScroll);
            if (!resetScroll) restoreScrollFromTop(p->m_scroll, savedScroll, false);
        }
    }, forceRefresh);
}

void PaimonModsPanel::rebuildStoreList(std::vector<StoreModSummary> const& items, char const* emptyMsg, bool resetScroll) {
    float savedScroll = getScrollFromTop(m_scroll);
    auto* content = m_scroll->m_contentLayer;
    content->removeAllChildren();

    if (items.empty()) {
        m_statusLbl->setVisible(true);
        m_statusLbl->setString(emptyMsg);
        return;
    }
    m_statusLbl->setVisible(false);

    float const W = m_scroll->getContentSize().width;
    float const H = m_scroll->getContentSize().height;
    float const cardH = 54.f;
    float const gap = 6.f;
    float totalH = std::max(H, static_cast<float>(items.size()) * (cardH + gap) + 8.f);
    content->setContentSize({W, totalH});

    auto* menu = paimon::ui::makeZeroMenu();
    menu->setContentSize({W, totalH});
    content->addChild(menu, 5);

    float y = totalH - 6.f;
    for (auto const& m : items) {
        auto* card = paimon::ui::makeInset({W - 6.f, cardH}, 95);
        card->setPosition({3.f, y - cardH});
        content->addChild(card, 1);

        std::string head = m.title;
        if (m.status == "featured") head = "[*] " + head;
        else if (m.status == "pending") head = tx("[Pendiente] ", "[Pending] ") + head;
        else if (m.status == "rejected") head = tx("[Rechazado] ", "[Rejected] ") + head;

        auto* titleLbl = paimon::ui::makeLabel(head.c_str(), W - 180.f, 0.36f, paimon::ui::palette::text);
        titleLbl->setAnchorPoint({0.f, 0.5f});
        titleLbl->setPosition({12.f, y - 13.f});
        content->addChild(titleLbl, 2);

        std::string sub = fmt::format(
            fmt::runtime(tx("por {} | v{} | {:.1f}* ({}) | {} desc | {} com",
                            "by {} | v{} | {:.1f}* ({}) | {} dl | {} com")),
            m.username, m.version, m.ratingAvg, m.ratingCount, m.downloads, m.commentCount);
        auto* subLbl = paimon::ui::makeLabel(sub.c_str(), W - 180.f, 0.27f, paimon::ui::palette::muted);
        subLbl->setAnchorPoint({0.f, 0.5f});
        subLbl->setPosition({12.f, y - 28.f});
        content->addChild(subLbl, 2);

        std::string tagLine = (m.isFairPlay ? "[Fair Play] " : "[Safe Mode] ") +
            (m.tagline.empty() ? m.category : m.tagline);
        auto* tagLbl = paimon::ui::makeLabel(tagLine.c_str(), W - 180.f, 0.27f,
            m.isFairPlay ? paimon::ui::palette::success : paimon::ui::palette::warning);
        tagLbl->setAnchorPoint({0.f, 0.5f});
        tagLbl->setPosition({12.f, y - 42.f});
        content->addChild(tagLbl, 2);

        std::string mid = m.id;
        auto* openBtn = paimon::ui::makeButton(tx("Ver / Comentar", "View / Comment"), [this, mid] {
            WeakRef<PaimonModsPanel> self = this;
            if (auto* pop = ModDetailPopup::create(mid, [self] {
                if (auto p = self.lock()) p->refreshCurrentTab();
            })) {
                pop->show();
            }
        }, paimon::ui::Btn::Cyan, 102.f, 0.40f);
        openBtn->setPosition({W - 60.f, y - 16.f});
        menu->addChild(openBtn);

        bool alreadyInstalled = PaimonKernel::get().findByStoreId(mid) != nullptr;
        auto* instBtn = paimon::ui::makeButton(alreadyInstalled ? tx("Instalado", "Installed") : tx("Instalar", "Install"), [this, mid] {
            WeakRef<PaimonModsPanel> self = this;
            PaimonModsClient::get().fetchBundle(mid, [self, mid](StoreOpResult const& r) {
                if (!r.ok || r.bundleJson.empty()) {
                    PaimonNotify::show(r.error.empty() ? tx("No se pudo descargar el mod", "Could not download mod") : r.error, NotificationIcon::Error);
                    return;
                }
                auto kr = PaimonKernel::get().installFromJson(r.bundleJson, true, mid);
                if (!kr.ok) {
                    PaimonNotify::show(kr.error, NotificationIcon::Error);
                    return;
                }
                PaimonModsClient::get().pingInstall(mid);
                PaimonNotify::show(tx("Mod instalado y activo en caliente!", "Mod installed and hot-activated!"), NotificationIcon::Success);
                if (auto p = self.lock()) p->refreshCurrentTab();
            });
        }, alreadyInstalled ? paimon::ui::Btn::Gray : paimon::ui::Btn::Green, 102.f, 0.40f);
        instBtn->setPosition({W - 60.f, y - 39.f});
        menu->addChild(instBtn);

        y -= (cardH + gap);
    }
    restoreScrollFromTop(m_scroll, savedScroll, resetScroll);
}

void PaimonModsPanel::rebuildInstalledList(bool resetScroll) {
    float savedScroll = getScrollFromTop(m_scroll);
    auto* content = m_scroll->m_contentLayer;
    content->removeAllChildren();
    auto mods = PaimonKernel::get().listMods();

    // Filter by search query if present
    std::vector<InstalledModEntry const*> filtered;
    std::string qLow = geode::utils::string::toLower(m_query);
    for (auto const* m : mods) {
        if (m->isEphemeral) continue;
        if (!qLow.empty()) {
            auto nLow = geode::utils::string::toLower(m->document.manifest.name);
            if (nLow.find(qLow) == std::string::npos) continue;
        }
        filtered.push_back(m);
    }

    if (filtered.empty()) {
        m_statusLbl->setVisible(true);
        m_statusLbl->setString(tx("No hay mods locales. Importa un .pmod o crea uno en PaiForge!",
                                  "No local mods. Import a .pmod or create one in PaiForge!"));
        return;
    }
    m_statusLbl->setVisible(false);

    float const W = m_scroll->getContentSize().width;
    float const H = m_scroll->getContentSize().height;
    float const cardH = 54.f;
    float const gap = 6.f;
    float totalH = std::max(H, static_cast<float>(filtered.size()) * (cardH + gap) + 8.f);
    content->setContentSize({W, totalH});

    auto* menu = paimon::ui::makeZeroMenu();
    menu->setContentSize({W, totalH});
    content->addChild(menu, 5);

    float y = totalH - 6.f;
    for (auto const* m : filtered) {
        auto* card = paimon::ui::makeInset({W - 6.f, cardH}, 95);
        card->setPosition({3.f, y - cardH});
        content->addChild(card, 1);

        std::string title = m->document.manifest.name + (m->isBuiltIn ? tx(" [Ejemplo]", " [Sample]") : "");
        auto* titleLbl = paimon::ui::makeLabel(title.c_str(), W - 250.f, 0.36f, paimon::ui::palette::text);
        titleLbl->setAnchorPoint({0.f, 0.5f});
        titleLbl->setPosition({12.f, y - 14.f});
        content->addChild(titleLbl, 2);

        std::string meta = fmt::format(
            fmt::runtime(tx("v{} | {} | {} bloques{}", "v{} | {} | {} blocks{}")),
            m->document.manifest.version,
            m->isFairPlay ? "Fair Play" : "Safe Mode",
            m->document.scripts.size(),
            (m->vm && m->vm->isFaulted()) ? tx(" | DETENIDO", " | STOPPED") : "");
        auto* subLbl = paimon::ui::makeLabel(meta.c_str(), W - 250.f, 0.27f,
            m->isFairPlay ? paimon::ui::palette::success : paimon::ui::palette::warning);
        subLbl->setAnchorPoint({0.f, 0.5f});
        subLbl->setPosition({12.f, y - 34.f});
        content->addChild(subLbl, 2);

        std::string modId = m->id;
        // Hot ON/OFF toggle (preserves scroll position and defers rebuild safely)
        auto* tog = paimon::ui::makeToggle(m->enabled, [this, modId](bool on) {
            auto r = PaimonKernel::get().setEnabled(modId, on);
            if (!r.ok) {
                PaimonNotify::show(r.error, NotificationIcon::Error);
            } else {
                PaimonNotify::show(on ? tx("Mod activado en caliente!", "Mod hot-enabled!") : tx("Mod desactivado limpiamente.", "Mod cleanly disabled."), NotificationIcon::Info);
            }
            Ref<PaimonModsPanel> self = this;
            geode::queueInMainThread([self] {
                if (self && self->getParent()) self->rebuildInstalledList(false);
            });
        }, 0.65f);
        tog->setPosition({W - 22.f, y - 27.f});
        menu->addChild(tog);

        auto* editBtn = paimon::ui::makeButton(tx("Bloques", "Blocks"), [this, modId] {
            if (auto const* e = PaimonKernel::get().findMod(modId)) {
                WeakRef<PaimonModsPanel> self = this;
                PaiForgeLayer::open(e->document, [self] {
                    if (auto p = self.lock()) p->rebuildInstalledList();
                });
            }
        }, paimon::ui::Btn::Blue, 58.f, 0.38f);
        editBtn->setPosition({W - 76.f, y - 15.f});
        menu->addChild(editBtn);

        auto* cfgBtn = paimon::ui::makeButton(tx("Ajustes", "Settings"), [modId] {
            if (auto* pop = ModSettingsPopup::create(modId)) pop->show();
        }, paimon::ui::Btn::Gray, 58.f, 0.38f);
        cfgBtn->setPosition({W - 76.f, y - 38.f});
        menu->addChild(cfgBtn);

        auto* pubBtn = paimon::ui::makeButton(tx("Subir", "Upload"), [this, modId] {
            if (auto const* e = PaimonKernel::get().findMod(modId)) {
                WeakRef<PaimonModsPanel> self = this;
                if (auto* pop = ModPublishPopup::create(e->document, [self] {
                    if (auto p = self.lock()) p->refreshCurrentTab();
                })) pop->show();
            }
        }, paimon::ui::Btn::Green, 52.f, 0.38f);
        pubBtn->setPosition({W - 138.f, y - 15.f});
        menu->addChild(pubBtn);

        auto* expBtn = paimon::ui::makeButton(".pmod", [modId] {
            pt::savePmod(modId + ".pmod", [modId](Result<std::optional<std::filesystem::path>> res) {
                if (res.isErr() || !res.unwrap().has_value()) return;
                auto r = PaimonKernel::get().exportToFile(modId, *res.unwrap());
                PaimonNotify::show(r.ok ? tx("Archivo .pmod exportado!", ".pmod file exported!") : r.error,
                    r.ok ? NotificationIcon::Success : NotificationIcon::Error);
            });
        }, paimon::ui::Btn::Cyan, 52.f, 0.38f);
        expBtn->setPosition({W - 138.f, y - 38.f});
        menu->addChild(expBtn);

        if (!m->isBuiltIn) {
            auto* delBtn = paimon::ui::makeButton("X", [this, modId] {
                PaimonKernel::get().uninstall(modId);
                PaimonNotify::show(tx("Mod desinstalado en caliente.", "Mod hot-uninstalled."), NotificationIcon::Info);
                Ref<PaimonModsPanel> self = this;
                geode::queueInMainThread([self] {
                    if (self && self->getParent()) self->rebuildInstalledList(false);
                });
            }, paimon::ui::Btn::Red, 24.f, 0.38f);
            delBtn->setPosition({W - 182.f, y - 27.f});
            menu->addChild(delBtn);
        }

        y -= (cardH + gap);
    }
    restoreScrollFromTop(m_scroll, savedScroll, resetScroll);
}

void PaimonModsPanel::onImportLocalPmod() {
    WeakRef<PaimonModsPanel> self = this;
    pt::pickPmod([self](Result<std::optional<std::filesystem::path>> res) {
        if (res.isErr() || !res.unwrap().has_value()) return;
        auto kr = PaimonKernel::get().importLocalFile(*res.unwrap(), true);
        if (!kr.ok) {
            PaimonNotify::show(std::string(tx("Error al importar .pmod: ", "Error importing .pmod: ")) + kr.error, NotificationIcon::Error);
            return;
        }
        PaimonNotify::show(tx("Mod local .pmod cargado en caliente!", "Local .pmod mod hot-loaded!"), NotificationIcon::Success);
        if (auto p = self.lock()) {
            p->switchSubTab(SubTab::Installed);
        }
    });
}

void PaimonModsPanel::onNewModForge() {
    std::string author = "Local";
    int accId = 0;
    if (auto* acc = GJAccountManager::sharedState()) {
        if (!acc->m_username.empty()) author = acc->m_username;
        accId = acc->m_accountID;
    }
    auto doc = makeEmptyModTemplate(tx("Mi Mod en Bloques", "My Block Mod"), author, accId, paimon::loc::isSpanish());
    WeakRef<PaimonModsPanel> self = this;
    PaiForgeLayer::open(std::move(doc), [self] {
        if (auto p = self.lock()) p->switchSubTab(SubTab::Installed);
    });
}

} // namespace paimon::mods
