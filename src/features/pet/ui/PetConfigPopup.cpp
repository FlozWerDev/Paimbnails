#include "../../../ui/PaimonPopup.hpp"
#include "PetConfigPopup.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "PaimonShopPopup.hpp"
#include "PetEditorsPopup.hpp"
#include "../services/PetManager.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/FileDialog.hpp"
#include "../../../utils/ImageLoadHelper.hpp"
#include "../../../utils/InfoButton.hpp"
#include "../../../ui/PaiConfigKit.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/Localization.hpp"
#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/ui/ColorPickPopup.hpp>
#include <Geode/ui/NineSlice.hpp>
#include <Geode/ui/PopupManager.hpp>
#include <Geode/utils/cocos.hpp>
#include <algorithm>
#include <unordered_map>

using namespace geode::prelude;
using namespace cocos2d;

namespace {
namespace kit = paimon::configkit;
using paimon::loc::tx;

class ViewportClippedMenu : public CCMenu {
public:
    static ViewportClippedMenu* create(CCNode* viewportNode) {
        auto* ret = new ViewportClippedMenu();
        if (ret && ret->init()) {
            ret->m_viewport = viewportNode;
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

    bool ccTouchBegan(CCTouch* touch, CCEvent* event) override {
        if (!touch || !m_viewport) return CCMenu::ccTouchBegan(touch, event);
        for (auto* n = m_viewport; n; n = n->getParent()) {
            if (!n->isVisible()) return false;
        }
        auto const sz = m_viewport->getContentSize();
        auto const bl = m_viewport->convertToWorldSpace({0.f, 0.f});
        auto const tr = m_viewport->convertToWorldSpace({sz.width, sz.height});
        float const minX = std::min(bl.x, tr.x);
        float const maxX = std::max(bl.x, tr.x);
        float const minY = std::min(bl.y, tr.y);
        float const maxY = std::max(bl.y, tr.y);
        auto const pt = touch->getLocation();
        if (pt.x < minX || pt.x > maxX || pt.y < minY || pt.y > maxY) {
            return false;
        }
        return CCMenu::ccTouchBegan(touch, event);
    }

private:
    CCNode* m_viewport = nullptr;
};

std::string const& petLayerLabel(std::string const& layerName) {
    static std::unordered_map<std::string, std::string> const labelsEs = {
        {"MenuLayer", "Menu principal"},
        {"LevelBrowserLayer", "Explorar niveles"},
        {"LevelInfoLayer", "Informacion del nivel"},
        {"CreatorLayer", "Crear"},
        {"LevelSearchLayer", "Buscar niveles"},
        {"GauntletSelectLayer", "Elegir gauntlet"},
        {"ProfilePage", "Perfil"},
        {"LevelListLayer", "Lista de niveles"},
        {"LevelEditorLayer", "Editor de niveles"},
        {"GJGarageLayer", "Iconos"},
        {"GJShopLayer", "Tienda"},
        {"SecretLayer", "Sala secreta"},
        {"TreasureRoomLayer", "Sala del tesoro"},
        {"ChallengesLayer", "Retos"},
        {"LevelAreaLayer", "Zona del nivel"},
        {"DailyLevelLayer", "Nivel diario"},
        {"WeeklyLevelLayer", "Nivel semanal"},
        {"GauntletLayer", "Gauntlet"},
        {"LeaderboardLayer", "Clasificacion general"},
        {"LevelLeaderboard", "Clasificacion del nivel"},
        {"CommentListLayer", "Comentarios"},
        {"InfoLayer", "Informacion"},
        {"SongInfoLayer", "Informacion de la cancion"},
        {"CustomSongLayer", "Canciones personalizadas"},
        {"GJMoreGamesLayer", "Mas juegos"},
        {"GJOptionsLayer", "Opciones de GD"},
        {"OptionsLayer", "Opciones"},
        {"MoreOptionsLayer", "Mas opciones"},
        {"AccountLayer", "Cuenta"},
        {"AccountLoginLayer", "Iniciar sesion"},
        {"GJAccountSettingsLayer", "Ajustes de cuenta"},
        {"GJScoreLayer", "Puntuacion del jugador"},
        {"FLAlertLayer", "Avisos"},
        {"GJDropDownLayer", "Menu desplegable"},
        {"SelectItemLayer", "Elegir objeto"},
        {"GJLocalLevelSelector", "Niveles locales"},
        {"TowerSelectorLayer", "Elegir torre"},
        {"GJPathsLayer", "Caminos"},
        {"GJPathPage", "Pagina de caminos"},
        {"GJMapPackLayer", "Packs de mapas"},
        {"PromoArtLayer", "Arte promocional"},
        {"SupportLayer", "Ayuda"},
        {"CreditsLayer", "Creditos"},
        {"GJChallengeLayer", "Desafio"},
        {"GJRewardLayer", "Recompensas"},
        {"LevelSelectLayer", "Elegir nivel"},
        {"GJFriendsLayer", "Amigos"},
        {"GJScoresLayer", "Marcadores"},
        {"LeaderboardsLayer", "Tablas de clasificacion"},
        {"GJCommentListLayer", "Comentarios del nivel"},
        {"FRequestProfilePage", "Solicitud de amistad"},
        {"GJLevelScoreCell", "Puntuacion del nivel"},
    };
    static std::unordered_map<std::string, std::string> const labelsEn = {
        {"MenuLayer", "Main Menu"},
        {"LevelBrowserLayer", "Browse Levels"},
        {"LevelInfoLayer", "Level Info"},
        {"CreatorLayer", "Creator"},
        {"LevelSearchLayer", "Search Levels"},
        {"GauntletSelectLayer", "Gauntlet Select"},
        {"ProfilePage", "Profile"},
        {"LevelListLayer", "Level Lists"},
        {"LevelEditorLayer", "Level Editor"},
        {"GJGarageLayer", "Icon Kit"},
        {"GJShopLayer", "Shop"},
        {"SecretLayer", "The Vault"},
        {"TreasureRoomLayer", "Treasure Room"},
        {"ChallengesLayer", "Quests"},
        {"LevelAreaLayer", "The Tower"},
        {"DailyLevelLayer", "Daily Level"},
        {"WeeklyLevelLayer", "Weekly Demon"},
        {"GauntletLayer", "Gauntlet"},
        {"LeaderboardLayer", "Leaderboard"},
        {"LevelLeaderboard", "Level Leaderboard"},
        {"CommentListLayer", "Comments"},
        {"InfoLayer", "Info"},
        {"SongInfoLayer", "Song Info"},
        {"CustomSongLayer", "Custom Songs"},
        {"GJMoreGamesLayer", "More Games"},
        {"GJOptionsLayer", "GD Options"},
        {"OptionsLayer", "Options"},
        {"MoreOptionsLayer", "More Options"},
        {"AccountLayer", "Account"},
        {"AccountLoginLayer", "Account Login"},
        {"GJAccountSettingsLayer", "Account Settings"},
        {"GJScoreLayer", "Player Scores"},
        {"FLAlertLayer", "Alerts"},
        {"GJDropDownLayer", "Dropdown Menu"},
        {"SelectItemLayer", "Select Item"},
        {"GJLocalLevelSelector", "Local Levels"},
        {"TowerSelectorLayer", "Tower Select"},
        {"GJPathsLayer", "Paths"},
        {"GJPathPage", "Path Page"},
        {"GJMapPackLayer", "Map Packs"},
        {"PromoArtLayer", "Promo Art"},
        {"SupportLayer", "Support"},
        {"CreditsLayer", "Credits"},
        {"GJChallengeLayer", "Challenge"},
        {"GJRewardLayer", "Rewards"},
        {"LevelSelectLayer", "Level Select"},
        {"GJFriendsLayer", "Friends"},
        {"GJScoresLayer", "Scores"},
        {"LeaderboardsLayer", "Leaderboards"},
        {"GJCommentListLayer", "Level Comments"},
        {"FRequestProfilePage", "Friend Request"},
        {"GJLevelScoreCell", "Level Score"},
    };
    auto const& labels = paimon::loc::isSpanish() ? labelsEs : labelsEn;
    auto const it = labels.find(layerName);
    return it == labels.end() ? layerName : it->second;
}

bool allNonGameplayLayersSelected(std::set<std::string> const& selectedLayers) {
    for (auto const& opt : PET_LAYER_OPTIONS) {
        if (isPetGameplayLayer(opt)) continue;
        if (selectedLayers.count(opt) == 0) {
            return false;
        }
    }
    return true;
}

// vertical is the first scrollWheel argument (cocos hands over the vertical
// delta first). The travel already arrives smoothed and in pixels.
bool scrollLayerWithWheel(ScrollLayer* scrollLayer, float vertical, float horizontal) {
#if !defined(GEODE_IS_WINDOWS) && !defined(GEODE_IS_MACOS)
    (void)scrollLayer;
    (void)vertical;
    (void)horizontal;
    return false;
#else
    (void)horizontal;
    if (!scrollLayer) return false;

    CCPoint mousePos = geode::cocos::getMousePos();
    CCRect scrollRect = scrollLayer->boundingBox();
    scrollRect.origin = scrollLayer->getParent()->convertToWorldSpace(scrollRect.origin);
    if (!scrollRect.containsPoint(mousePos)) return false;

    auto* contentLayer = scrollLayer->m_contentLayer;
    if (!contentLayer) return false;

    float const minY = std::min(0.f, scrollLayer->getContentSize().height - contentLayer->getContentSize().height);
    float const newY = std::clamp(contentLayer->getPositionY() + vertical, minY, 0.f);

    contentLayer->setPositionY(newY);
    return true;
#endif
}

class PetLayerPickerPopup final : public PaimonPopup {
protected:
    WeakRef<PetConfigPopup> m_owner;
    ScrollLayer* m_scrollLayer = nullptr;
    std::vector<CCMenuItemToggler*> m_layerToggles;

    bool init(PetConfigPopup* owner) {
        if (!PaimonPopup::init(320.f, 250.f)) return false;

        m_owner = owner;
        this->setTitle(tx("Elegir pantallas", "Choose screens"));
        this->setMouseEnabled(true);

        auto content = m_mainLayer->getContentSize();

        auto menu = CCMenu::create();
        menu->setPosition({0.f, 0.f});
        m_mainLayer->addChild(menu, 10);

        if (auto infoBtn = PaimonInfo::createInfoBtn(
                tx("Elegir pantallas", "Choose screens"),
                tx("Marca las pantallas (fuera del gameplay) donde quieres ver la mascota.\n"
                   "Al elegir una, se desactiva <cy>En todos los menus</c>.\n"
                   "El gameplay se controla aparte con <cg>Durante el juego</c>.",
                   "Check the screens (outside gameplay) where you want to see the pet.\n"
                   "Choosing one turns off <cy>In all menus</c>.\n"
                   "Gameplay is controlled separately by <cg>During gameplay</c>."),
                this, 0.42f)) {
            infoBtn->setPosition({content.width / 2.f + 78.f, content.height - 20.f});
            menu->addChild(infoBtn);
        }

        auto* hint = CCLabelBMFont::create(tx("Elige donde aparece fuera del juego.", "Pick where it appears outside gameplay."), "chatFont.fnt");
        hint->setColor({255, 222, 150});
        hint->limitLabelWidth(content.width - 36.f, 0.48f, 0.1f);
        hint->setPosition({content.width / 2.f, 216.f});
        m_mainLayer->addChild(hint);

        m_scrollLayer = ScrollLayer::create({content.width - 16.f, content.height - 74.f});
        if (m_scrollLayer) m_scrollLayer->setAnchorPoint({0.f, 0.f});
        m_scrollLayer->setPosition({8.f, 28.f});
        m_mainLayer->addChild(m_scrollLayer, 5);

        size_t nonGameplayCount = 0;
        for (auto const& layerName : PET_LAYER_OPTIONS) {
            if (!isPetGameplayLayer(layerName)) {
                ++nonGameplayCount;
            }
        }

        CCNode* sc = m_scrollLayer->m_contentLayer;
        float totalH = std::max(260.f, 16.f * static_cast<float>(nonGameplayCount) + 24.f);
        sc->setContentSize({content.width - 16.f, totalH});

        auto scrollContent = CCLayer::create();
        scrollContent->setContentSize({content.width - 16.f, totalH});
        sc->addChild(scrollContent);
        sc = scrollContent;

        auto navMenu = ViewportClippedMenu::create(m_scrollLayer);
        navMenu->setPosition({0.f, 0.f});
        scrollContent->addChild(navMenu, 10);

        float cx = (content.width - 16.f) / 2.f;
        float y = totalH - 12.f;

        auto const& selectedLayers = PetManager::get().config().visibleLayers;
        for (auto const& layerName : PET_LAYER_OPTIONS) {
            if (isPetGameplayLayer(layerName)) continue;

            auto lbl = CCLabelBMFont::create(petLayerLabel(layerName).c_str(), "bigFont.fnt");
            lbl->limitLabelWidth(190.f, 0.34f, 0.1f);
            lbl->setAnchorPoint({0.f, 0.5f});
            lbl->setPosition({cx - 105.f, y});
            sc->addChild(lbl);

            auto toggle = CCMenuItemToggler::createWithStandardSprites(
                this, menu_selector(PetLayerPickerPopup::onLayerToggled), 0.32f);
            toggle->setPosition({cx + 105.f, y});
            toggle->toggle(selectedLayers.count(layerName) > 0);
            toggle->setUserObject(CCString::create(layerName));
            navMenu->addChild(toggle);
            m_layerToggles.push_back(toggle);

            y -= 16.f;
        }

        auto selectAllBtn = paimon::ui::makeButton(
            tx("Todas", "All"), [this] { onSelectAll(nullptr); },
            paimon::ui::Btn::Green, 68.f, 0.56f, "goldFont.fnt");
        selectAllBtn->setPosition({content.width / 2.f - 52.f, 16.f});
        menu->addChild(selectAllBtn);

        auto clearBtn = paimon::ui::makeButton(
            tx("Ninguna", "None"), [this] { onClearAll(nullptr); },
            paimon::ui::Btn::Red, 76.f, 0.56f, "goldFont.fnt");
        clearBtn->setPosition({content.width / 2.f + 52.f, 16.f});
        menu->addChild(clearBtn);

        m_scrollLayer->scrollToTop();
        return true;
    }

    void syncOwner() {
        auto owner = m_owner.lock();
        if (!owner) return;
        static_cast<PetConfigPopup*>(owner.data())->refreshVisibleLayerControls();
        static_cast<PetConfigPopup*>(owner.data())->applyLive();
    }

    void onLayerToggled(CCObject* sender) {
        auto toggle = typeinfo_cast<CCMenuItemToggler*>(sender);
        if (!toggle) return;

        auto* nameStr = typeinfo_cast<CCString*>(toggle->getUserObject());
        if (!nameStr) return;

        auto& config = PetManager::get().config();
        auto& layers = config.visibleLayers;
        std::string const layerName = nameStr->getCString();
        bool const turnOn = !toggle->isToggled();

        if (turnOn) {
            layers.insert(layerName);
        } else {
            layers.erase(layerName);
        }

        config.allLayers = false;
        syncOwner();
    }

    void onSelectAll(CCObject*) {
        auto& config = PetManager::get().config();
        auto& layers = config.visibleLayers;
        for (auto const& layerName : PET_LAYER_OPTIONS) {
            if (isPetGameplayLayer(layerName)) continue;
            layers.insert(layerName);
        }
        for (auto* toggle : m_layerToggles) {
            if (toggle) toggle->toggle(true);
        }
        config.allLayers = true;
        syncOwner();
    }

    void onClearAll(CCObject*) {
        auto& config = PetManager::get().config();
        auto& layers = config.visibleLayers;
        for (auto const& layerName : PET_LAYER_OPTIONS) {
            if (isPetGameplayLayer(layerName)) continue;
            layers.erase(layerName);
        }
        for (auto* toggle : m_layerToggles) {
            if (toggle) toggle->toggle(false);
        }
        config.allLayers = false;
        syncOwner();
    }

    bool scrollWheel(float x, float y) override {
        return scrollLayerWithWheel(m_scrollLayer, x, y);
    }

public:
    static PetLayerPickerPopup* create(PetConfigPopup* owner) {
        auto ret = new PetLayerPickerPopup();
        if (ret && ret->init(owner)) {
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }
};

constexpr int kIconStateCount = 4;
char const* iconStateName(int idx) {
    switch (idx) {
        case 0: return tx("Normal", "Idle");
        case 1: return tx("Caminando", "Walking");
        case 2: return tx("Durmiendo", "Sleeping");
        case 3: return tx("Reaccionando", "Reacting");
        default: return tx("Normal", "Idle");
    }
}
PetIconState kIconStateEnums[kIconStateCount] = {
    PetIconState::Idle, PetIconState::Walk, PetIconState::Sleep, PetIconState::React
};

void addTabIntro(CCNode* tab, float width, float y, char const* text) {
    auto* label = CCLabelBMFont::create(text, "chatFont.fnt");
    label->setColor({255, 229, 166});
    label->limitLabelWidth(width - 36.f, 0.52f, 0.1f);
    label->setPosition({width / 2.f, y});
    tab->addChild(label);
}

}


PetConfigPopup* PetConfigPopup::create() {
    auto ret = new PetConfigPopup();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}


bool PetConfigPopup::init() {
    if (!PaimonPopup::init(460.f, 300.f)) return false;

    this->setTitle(tx("Mascota", "Pet"), "goldFont.fnt", 0.68f, 18.f);
    this->setMouseEnabled(true);
    this->addInfoButton(
        tx("Mascota", "Pet"),
        tx("1. <cg>Importa</c> una imagen o GIF, o descarga una desde <cb>Tienda</c>.\n"
           "2. Toca una tarjeta para seleccionarla como tu mascota.\n"
           "3. Usa el interruptor en <cy>Vista previa</c> (o en <co>Ajustes</c>) para activarla.\n"
           "4. Toca la <cr>X</c> arriba a la derecha de una tarjeta o <cr>Quitar imagen</c> para borrarla.",
           "1. <cg>Import</c> an image or GIF, or download one from the <cb>Shop</c>.\n"
           "2. Tap a card to select it as your pet.\n"
           "3. Use the switch under <cy>Preview</c> (or in <co>Settings</c>) to enable it.\n"
           "4. Tap the top-right <cr>X</c> on a card or <cr>Remove image</c> to delete it."));

    auto content = m_mainLayer->getContentSize();

    m_galleryTab = CCNode::create();
    m_galleryTab->setID("gallery-tab"_spr);
    m_galleryTab->setContentSize(content);
    m_mainLayer->addChild(m_galleryTab, 5);

    m_settingsTab = CCNode::create();
    m_settingsTab->setID("settings-tab"_spr);
    m_settingsTab->setContentSize(content);
    m_settingsTab->setVisible(false);
    m_mainLayer->addChild(m_settingsTab, 5);

    m_advancedTab = CCNode::create();
    m_advancedTab->setID("advanced-tab"_spr);
    m_advancedTab->setContentSize(content);
    m_advancedTab->setVisible(false);
    m_mainLayer->addChild(m_advancedTab, 5);

    createTabButtons();
    buildGalleryTab();
    buildSettingsTab();
    buildAdvancedTab();

    this->schedule(schedule_selector(PetConfigPopup::updateSmoothScroll));

    paimon::markDynamicPopup(this);
    return true;
}

void PetConfigPopup::onExit() {
    this->unschedule(schedule_selector(PetConfigPopup::updateSmoothScroll));
    Popup::onExit();
}

bool PetConfigPopup::scrollWheel(float x, float y) {
    if (m_currentTab == 0 &&
        kit::queueWheelScroll(m_galleryScroll, x, y, m_galleryScrollTargetY, m_galleryScrollTargetSet)) return true;
    if (m_currentTab == 1 &&
        kit::queueWheelScroll(m_scrollLayer, x, y, m_settingsScrollTargetY, m_settingsScrollTargetSet)) return true;
    if (m_currentTab == 2 &&
        kit::queueWheelScroll(m_advancedScroll, x, y, m_advancedScrollTargetY, m_advancedScrollTargetSet)) return true;
    return false;
}

void PetConfigPopup::updateSmoothScroll(float dt) {
    kit::stepWheelScroll(m_galleryScroll, m_galleryScrollTargetY, m_galleryScrollTargetSet, dt);
    kit::stepWheelScroll(m_scrollLayer, m_settingsScrollTargetY, m_settingsScrollTargetSet, dt);
    kit::stepWheelScroll(m_advancedScroll, m_advancedScrollTargetY, m_advancedScrollTargetSet, dt);
}


void PetConfigPopup::createTabButtons() {
    auto content = m_mainLayer->getContentSize();
    float const topY = content.height - 40.f;
    float const cx = content.width / 2.f;

    auto menu = paimon::ui::makeZeroMenu("tab-buttons-menu"_spr);
    m_mainLayer->addChild(menu, 10);

    auto tab1 = paimon::ui::makeButton(
        tx("1. Imagen", "1. Image"), [this] {},
        paimon::ui::Btn::Gray, 118.f, 0.62f, "goldFont.fnt");
    tab1->setTarget(this, menu_selector(PetConfigPopup::onTabSwitch));
    tab1->setTag(0);
    tab1->setID("pet-gallery-tab-btn"_spr);
    menu->addChild(tab1);
    m_tabs.push_back(tab1);

    auto tab2 = paimon::ui::makeButton(
        tx("2. Ajustes", "2. Settings"), [this] {},
        paimon::ui::Btn::Gray, 118.f, 0.62f, "goldFont.fnt");
    tab2->setTarget(this, menu_selector(PetConfigPopup::onTabSwitch));
    tab2->setTag(1);
    tab2->setID("pet-settings-tab-btn"_spr);
    menu->addChild(tab2);
    m_tabs.push_back(tab2);

    auto tab3 = paimon::ui::makeButton(
        tx("3. Extras", "3. Extras"), [this] {},
        paimon::ui::Btn::Gray, 118.f, 0.62f, "goldFont.fnt");
    tab3->setTarget(this, menu_selector(PetConfigPopup::onTabSwitch));
    tab3->setTag(2);
    tab3->setID("pet-advanced-tab-btn"_spr);
    menu->addChild(tab3);
    m_tabs.push_back(tab3);

    paimon::ui::matchButtonLabels(m_tabs);
    paimon::ui::layoutButtonRow(
        {tab1, tab2, tab3}, 16.f, content.width - 16.f, topY, 8.f, paimon::ui::RowAlign::Center);

    auto* divider = paimon::ui::makeDivider(content.width - 36.f, paimon::ui::palette::gold, 110);
    divider->setPosition({cx, content.height - 54.f});
    m_mainLayer->addChild(divider, 6);

    onTabSwitch(tab1);
}

void PetConfigPopup::onTabSwitch(CCObject* sender) {
    auto btn = typeinfo_cast<CCMenuItemSpriteExtra*>(sender);
    if (!btn) return;
    m_currentTab = btn->getTag();

    m_galleryTab->setVisible(m_currentTab == 0);
    m_settingsTab->setVisible(m_currentTab == 1);
    m_advancedTab->setVisible(m_currentTab == 2);
    if (m_currentTab == 0 && m_galleryScroll) refreshGallery();

    for (auto* tab : m_tabs) {
        bool selected = tab->getTag() == m_currentTab;
        float const baseScale = tab->m_baseScale;
        paimon::ui::setButtonSkin(tab, selected ? paimon::ui::Btn::Green : paimon::ui::Btn::Gray);
        tab->updateSprite();
        tab->setScale(baseScale);
        tab->m_baseScale = baseScale;
    }
}

void PetConfigPopup::syncEnableToggles() {
    bool const enabled = PetManager::get().config().enabled;
    if (m_quickEnableToggle) m_quickEnableToggle->toggle(enabled);
    if (m_settingsEnableToggle) m_settingsEnableToggle->toggle(enabled);
}

void PetConfigPopup::queueRefreshGallery() {
    WeakRef<PetConfigPopup> self = this;
    Loader::get()->queueInMainThread([self] {
        auto popup = self.lock();
        if (!popup || !popup->getParent()) return;
        static_cast<PetConfigPopup*>(popup.data())->refreshGallery();
    });
}


void PetConfigPopup::buildGalleryTab() {
    auto content = m_mainLayer->getContentSize();

    int cleaned = PetManager::get().cleanupInvalidImages();
    if (cleaned > 0) {
        log::info("[PetConfig] Cleaned up {} invalid image files from gallery", cleaned);
    }

    constexpr float kCardY = 44.f;
    constexpr float kCardH = 192.f;
    constexpr float kLeftX = 16.f;
    constexpr float kLeftW = 150.f;
    constexpr float kLeftCX = kLeftX + kLeftW * 0.5f; // 91
    constexpr float kRightX = 174.f;
    constexpr float kRightW = 270.f;
    constexpr float kRightCX = kRightX + kRightW * 0.5f; // 309

    // Left panel: native GD showcase card for the currently selected pet.
    auto* previewCard = NineSlice::create("GJ_square05.png");
    previewCard->setScaleMultiplier(0.5f);
    previewCard->setAnchorPoint({0.f, 0.f});
    previewCard->setContentSize({kLeftW, kCardH});
    previewCard->setPosition({kLeftX, kCardY});
    m_galleryTab->addChild(previewCard, 0);

    auto* previewCardBorder = NineSlice::create("GJ_square07.png");
    previewCardBorder->setScaleMultiplier(0.5f);
    previewCardBorder->setAnchorPoint({0.f, 0.f});
    previewCardBorder->setContentSize({kLeftW, kCardH});
    previewCardBorder->setPosition({kLeftX, kCardY});
    previewCardBorder->setOpacity(120);
    m_galleryTab->addChild(previewCardBorder, 1);

    auto* previewTitle = paimon::ui::makeTitle(tx("Vista previa", "Preview"), 130.f, 0.50f);
    previewTitle->setPosition({kLeftCX, 222.f});
    m_galleryTab->addChild(previewTitle, 2);

    auto* previewDiv = paimon::ui::makeDivider(130.f, paimon::ui::palette::gold, 90);
    previewDiv->setPosition({kLeftCX, 209.f});
    m_galleryTab->addChild(previewDiv, 2);

    // Mid-contrast recessed frame so both light and dark pets stay legible.
    auto* previewFrame = paimon::ui::makeInset({96.f, 76.f}, 115, {170, 180, 195});
    previewFrame->setPosition({kLeftCX - 48.f, 162.f - 38.f});
    m_galleryTab->addChild(previewFrame, 1);

    auto* previewFrameBorder = NineSlice::create("GJ_square07.png");
    previewFrameBorder->setScaleMultiplier(0.45f);
    previewFrameBorder->setAnchorPoint({0.f, 0.f});
    previewFrameBorder->setContentSize({96.f, 76.f});
    previewFrameBorder->setPosition({kLeftCX - 48.f, 162.f - 38.f});
    previewFrameBorder->setOpacity(150);
    m_galleryTab->addChild(previewFrameBorder, 2);

    m_emptyPreviewIcon = paimon::SpriteHelper::safeCreateWithFrameName("GJ_plusBtn_001.png");
    if (m_emptyPreviewIcon) {
        m_emptyPreviewIcon->setScale(0.55f);
        m_emptyPreviewIcon->setOpacity(165);
        m_emptyPreviewIcon->setPosition({kLeftCX, 162.f});
        m_galleryTab->addChild(m_emptyPreviewIcon, 3);
    }

    m_selectedLabel = CCLabelBMFont::create(tx("Sin imagen", "No image"), "bigFont.fnt");
    m_selectedLabel->setPosition({kLeftCX, 113.f});
    m_selectedLabel->limitLabelWidth(134.f, 0.28f, 0.1f);
    m_galleryTab->addChild(m_selectedLabel, 3);

    m_galleryMenu = paimon::ui::makeZeroMenu("gallery-menu"_spr);
    m_galleryTab->addChild(m_galleryMenu, 10);

    bool const enabled = PetManager::get().config().enabled;
    m_quickEnableToggle = paimon::ui::makeToggle(
        enabled,
        [this](bool v) {
            auto& c = PetManager::get().config();
            c.enabled = v;
            syncEnableToggles();
            applyLive();
            if (v && c.selectedImage.empty()) {
                PaimonNotify::show(
                    tx("Elige una imagen de la galeria primero.",
                       "Pick an image from the gallery first."),
                    NotificationIcon::Info);
            }
        },
        0.52f);
    m_quickEnableToggle->setPosition({kLeftX + 26.f, 92.f});
    m_galleryMenu->addChild(m_quickEnableToggle);

    m_galleryStatusLabel = CCLabelBMFont::create(tx("Activa", "Enabled"), "bigFont.fnt");
    m_galleryStatusLabel->setAnchorPoint({0.f, 0.5f});
    m_galleryStatusLabel->setPosition({kLeftX + 44.f, 92.f});
    m_galleryStatusLabel->limitLabelWidth(94.f, 0.26f, 0.1f);
    m_galleryTab->addChild(m_galleryStatusLabel, 3);

    m_deleteSelectedBtn = paimon::ui::makeButton(
        tx("Quitar imagen", "Remove image"),
        [this] { onDeleteSelectedImage(nullptr); },
        paimon::ui::Btn::Red, 126.f, 0.50f, "goldFont.fnt");
    m_deleteSelectedBtn->setPosition({kLeftCX, 63.f});
    m_galleryMenu->addChild(m_deleteSelectedBtn);

    // Right panel: recessed gallery well with header, scroll grid, and native scrollbar.
    auto* galleryPanel = paimon::ui::makeInset({kRightW, kCardH}, 105);
    galleryPanel->setPosition({kRightX, kCardY});
    m_galleryTab->addChild(galleryPanel, 0);

    auto* galleryBorder = NineSlice::create("GJ_square07.png");
    galleryBorder->setScaleMultiplier(0.5f);
    galleryBorder->setAnchorPoint({0.f, 0.f});
    galleryBorder->setContentSize({kRightW, kCardH});
    galleryBorder->setPosition({kRightX, kCardY});
    galleryBorder->setOpacity(140);
    m_galleryTab->addChild(galleryBorder, 4);

    m_galleryCountLabel = CCLabelBMFont::create(tx("Tus imagenes", "Your images"), "goldFont.fnt");
    m_galleryCountLabel->setAnchorPoint({0.f, 0.5f});
    m_galleryCountLabel->setPosition({kRightX + 10.f, 222.f});
    m_galleryCountLabel->limitLabelWidth(214.f, 0.48f, 0.1f);
    m_galleryTab->addChild(m_galleryCountLabel, 3);

    auto* refreshBtn = paimon::ui::makeFrameButton("GJ_updateBtn_001.png", 0.44f, [this] {
        refreshGallery();
    });
    refreshBtn->setPosition({kRightX + kRightW - 15.f, 222.f});
    m_galleryMenu->addChild(refreshBtn);

    auto* galleryDiv = paimon::ui::makeDivider(kRightW - 20.f, paimon::ui::palette::gold, 90);
    galleryDiv->setPosition({kRightCX, 209.f});
    m_galleryTab->addChild(galleryDiv, 3);

    m_galleryScroll = ScrollLayer::create({248.f, 156.f});
    if (m_galleryScroll) m_galleryScroll->setAnchorPoint({0.f, 0.f});
    m_galleryScroll->setID("pet-gallery-scroll"_spr);
    m_galleryScroll->setPosition({kRightX + 6.f, kCardY + 5.f});
    m_galleryTab->addChild(m_galleryScroll, 2);

    if (auto* sb = geode::Scrollbar::create(m_galleryScroll)) {
        sb->setPosition({kRightX + kRightW - 8.f, kCardY + 5.f + 78.f});
        m_galleryTab->addChild(sb, 5);
    }

    m_galleryHintLabel = CCLabelBMFont::create(
        tx("Toca una tarjeta para seleccionarla.", "Tap a card to select it."), "chatFont.fnt");
    m_galleryHintLabel->setAnchorPoint({0.5f, 0.5f});
    m_galleryHintLabel->setColor({255, 222, 150});
    m_galleryHintLabel->setPosition({kRightCX, kCardY + 80.f});
    m_galleryHintLabel->limitLabelWidth(220.f, 0.45f, 0.1f);
    m_galleryHintLabel->setVisible(false);
    m_galleryTab->addChild(m_galleryHintLabel, 3);

    auto* addBtn = paimon::ui::makeButton(
        tx("Importar", "Import"), [this] { onAddImage(nullptr); },
        paimon::ui::Btn::Green, 98.f, 0.58f, "goldFont.fnt");
    auto* shopBtn = paimon::ui::makeButton(
        tx("Tienda", "Shop"), [this] { onOpenShop(nullptr); },
        paimon::ui::Btn::Cyan, 90.f, 0.58f, "goldFont.fnt");
    auto* delAllBtn = paimon::ui::makeButton(
        tx("Borrar todo", "Delete all"), [this] { onDeleteAllImages(nullptr); },
        paimon::ui::Btn::Red, 108.f, 0.58f, "goldFont.fnt");
    auto* nextBtn = paimon::ui::makeButton(
        tx("Ajustes >", "Settings >"), [this] { onNextStep(nullptr); },
        paimon::ui::Btn::Blue, 100.f, 0.58f, "goldFont.fnt");

    paimon::ui::matchButtonLabels({addBtn, shopBtn, delAllBtn, nextBtn});
    paimon::ui::layoutButtonRow(
        {addBtn, shopBtn, delAllBtn, nextBtn},
        16.f, content.width - 16.f, 22.f, 6.f, paimon::ui::RowAlign::Center);
    m_galleryMenu->addChild(addBtn);
    m_galleryMenu->addChild(shopBtn);
    m_galleryMenu->addChild(delAllBtn);
    m_galleryMenu->addChild(nextBtn);

    refreshGallery();
}

void PetConfigPopup::refreshGallery() {
    if (!m_galleryScroll || !m_galleryScroll->m_contentLayer) return;

    auto* scrollContent = m_galleryScroll->m_contentLayer;
    scrollContent->removeAllChildren();

    auto& pet = PetManager::get();
    auto images = pet.getGalleryImages();
    auto const& cfg = pet.config();

    if (m_galleryCountLabel) {
        m_galleryCountLabel->setString(
            fmt::format(fmt::runtime(tx("Tus imagenes ({})", "Your images ({})")), images.size()).c_str());
        m_galleryCountLabel->limitLabelWidth(214.f, 0.48f, 0.1f);
    }
    if (m_galleryHintLabel) m_galleryHintLabel->setVisible(false);

    float const scrollW = m_galleryScroll->getContentSize().width;
    float const scrollH = m_galleryScroll->getContentSize().height;
    constexpr float cellW = 76.f;
    constexpr float cellH = 68.f;
    constexpr float gap = 6.f;
    constexpr int cols = 3;
    int const rows = (static_cast<int>(images.size()) + cols - 1) / cols;
    float const gridH = std::max(scrollH, 10.f + rows * cellH + std::max(0, rows - 1) * gap);
    scrollContent->setContentSize({scrollW, gridH});

    if (images.empty()) {
        auto* empty = CCLabelBMFont::create(
            tx("Aun no hay imagenes.\nUsa Importar o Tienda abajo.",
               "No images yet.\nUse Import or Shop below."), "chatFont.fnt");
        empty->setAlignment(kCCTextAlignmentCenter);
        empty->setColor({255, 229, 180});
        empty->setScale(0.55f);
        empty->setPosition({scrollW / 2.f, scrollH / 2.f});
        scrollContent->addChild(empty);
    }

    float const left = (scrollW - (cols * cellW + (cols - 1) * gap)) / 2.f;
    for (int i = 0; i < static_cast<int>(images.size()); ++i) {
        float const x = left + (i % cols) * (cellW + gap);
        float const y = gridH - 5.f - (i / cols) * (cellH + gap) - cellH;
        bool const selected = images[i] == cfg.selectedImage;

        auto* cell = CCNode::create();
        cell->setContentSize({cellW, cellH});
        cell->setPosition({x, y});
        scrollContent->addChild(cell);

        auto* bg = NineSlice::create("GJ_square05.png");
        bg->setScaleMultiplier(0.4f);
        bg->setAnchorPoint({0.f, 0.f});
        bg->setContentSize({cellW, cellH});
        bg->setPosition({0.f, 0.f});
        cell->addChild(bg, 0);

        auto* border = NineSlice::create("GJ_square07.png");
        border->setScaleMultiplier(0.4f);
        border->setAnchorPoint({0.f, 0.f});
        border->setContentSize({cellW, cellH});
        border->setPosition({0.f, 0.f});
        border->setColor(selected ? ccColor3B{115, 245, 130} : ccColor3B{255, 255, 255});
        border->setOpacity(selected ? 235 : 90);
        cell->addChild(border, 4);

        auto* thumbWell = paimon::ui::makeInset({cellW - 10.f, 36.f}, 75, {180, 190, 205});
        thumbWell->setPosition({5.f, 15.f});
        cell->addChild(thumbWell, 1);

        if (auto* tex = pet.loadGalleryThumb(images[i])) {
            if (auto* thumb = CCSprite::createWithTexture(tex)) {
                float const maxDim = std::max(thumb->getContentSize().width, thumb->getContentSize().height);
                if (maxDim > 0.f) thumb->setScale(32.f / maxDim);
                thumb->setPosition({cellW / 2.f, 33.f});
                cell->addChild(thumb, 2);
            }
            tex->release();
        }

        auto* nameLbl = CCLabelBMFont::create(images[i].c_str(), "bigFont.fnt");
        nameLbl->limitLabelWidth(cellW - 10.f, 0.20f, 0.1f);
        nameLbl->setColor(selected ? paimon::ui::palette::success : paimon::ui::palette::text);
        nameLbl->setPosition({cellW / 2.f, 8.f});
        cell->addChild(nameLbl, 3);

        if (selected) {
            if (auto* check = paimon::SpriteHelper::safeCreateWithFrameName("GJ_checkOn_001.png")) {
                check->setScale(0.28f);
                check->setPosition({10.f, cellH - 8.f});
                cell->addChild(check, 5);
            }
        } else if (ImageLoadHelper::isAnimatedImage(pet.galleryDir() / images[i])) {
            auto* gif = CCLabelBMFont::create("GIF", "bigFont.fnt");
            gif->setColor({255, 190, 95});
            gif->setScale(0.20f);
            gif->setPosition({14.f, cellH - 8.f});
            cell->addChild(gif, 5);
        }

        auto* cellMenu = ViewportClippedMenu::create(m_galleryScroll);
        cellMenu->setPosition({0.f, 0.f});
        cellMenu->setContentSize({cellW, cellH});
        cell->addChild(cellMenu, 6);

        // Top 16pt strip belongs exclusively to the X delete button; select sits strictly below it.
        if (auto* deleteBtn = paimon::ui::makeFrameButton("GJ_deleteIcon_001.png", 0.42f,
                [this, fname = images[i]] { deleteGalleryImage(fname); })) {
            deleteBtn->setPosition({cellW - 9.f, cellH - 8.f});
            cellMenu->addChild(deleteBtn, 10);
        }

        constexpr float kSelectH = cellH - 16.f;
        auto* selectArea = CCNode::create();
        selectArea->setContentSize({cellW, kSelectH});
        auto* selectBtn = CCMenuItemSpriteExtra::create(selectArea, this, menu_selector(PetConfigPopup::onSelectImage));
        selectBtn->setContentSize({cellW, kSelectH});
        selectBtn->setPosition({cellW / 2.f, kSelectH / 2.f});
        selectBtn->setUserObject(CCString::create(images[i]));
        cellMenu->addChild(selectBtn, 0);
    }

    m_galleryScroll->scrollToTop();
    m_galleryScrollTargetSet = false;

    if (m_previewSprite) {
        m_previewSprite->removeFromParent();
        m_previewSprite = nullptr;
    }
    if (!cfg.selectedImage.empty()) {
        if (auto* tex = pet.loadGalleryThumb(cfg.selectedImage)) {
            m_previewSprite = CCSprite::createWithTexture(tex);
            if (m_previewSprite) {
                float const maxDim = std::max(
                    m_previewSprite->getContentSize().width, m_previewSprite->getContentSize().height);
                if (maxDim > 0.f) m_previewSprite->setScale(60.f / maxDim);
                m_previewSprite->setPosition({91.f, 162.f});
                m_galleryTab->addChild(m_previewSprite, 5);
            }
            tex->release();
        }
    }
    if (m_emptyPreviewIcon) m_emptyPreviewIcon->setVisible(m_previewSprite == nullptr);
    if (m_selectedLabel) {
        m_selectedLabel->setString(cfg.selectedImage.empty() ? tx("Sin imagen", "No image") : cfg.selectedImage.c_str());
        m_selectedLabel->limitLabelWidth(134.f, 0.28f, 0.1f);
    }
    syncEnableToggles();
    if (m_galleryStatusLabel) {
        if (cfg.selectedImage.empty()) {
            m_galleryStatusLabel->setString(tx("Sin imagen", "No image"));
            m_galleryStatusLabel->setColor(paimon::ui::palette::muted);
        } else if (cfg.enabled) {
            m_galleryStatusLabel->setString(tx("Activa", "Enabled"));
            m_galleryStatusLabel->setColor(paimon::ui::palette::success);
        } else {
            m_galleryStatusLabel->setString(tx("Desactivada", "Disabled"));
            m_galleryStatusLabel->setColor(paimon::ui::palette::muted);
        }
        m_galleryStatusLabel->limitLabelWidth(94.f, 0.26f, 0.1f);
    }
    if (m_deleteSelectedBtn) {
        bool const hasSelected = !cfg.selectedImage.empty();
        float const baseScale = m_deleteSelectedBtn->m_baseScale;
        paimon::ui::setButtonSkin(
            m_deleteSelectedBtn, hasSelected ? paimon::ui::Btn::Red : paimon::ui::Btn::Gray);
        if (auto* bs = typeinfo_cast<ButtonSprite*>(m_deleteSelectedBtn->getNormalImage()); bs && bs->m_label) {
            bs->m_label->setColor(hasSelected ? ccColor3B{255, 255, 255} : ccColor3B{170, 170, 170});
        }
        m_deleteSelectedBtn->updateSprite();
        m_deleteSelectedBtn->setScale(baseScale);
        m_deleteSelectedBtn->m_baseScale = baseScale;
        m_deleteSelectedBtn->setEnabled(hasSelected);
    }
}

void PetConfigPopup::onAddImage(CCObject*) {
    WeakRef<PetConfigPopup> self = this;
    pt::pickImage([self](geode::Result<std::optional<std::filesystem::path>> result) {
        auto popup = self.lock();
        if (!popup) return;
        auto pathOpt = std::move(result).unwrapOr(std::nullopt);
        if (!pathOpt || pathOpt->empty()) return;

        auto filename = PetManager::get().addToGallery(*pathOpt);
        if (!filename.empty()) {
            PaimonNotify::show(tx("Imagen añadida a la galeria!", "Image added to gallery!"), NotificationIcon::Success);
            if (PetManager::get().config().selectedImage.empty()) {
                PetManager::get().setImage(filename);
            }
            popup->refreshGallery();
        } else {
            PaimonNotify::show(tx("No se pudo añadir la imagen", "Could not add image"), NotificationIcon::Error);
        }
    });
}

void PetConfigPopup::deleteGalleryImage(std::string const& filename) {
    if (filename.empty()) return;

    WeakRef<PetConfigPopup> self = this;
    PopupManager::get().quickPopup(
        tx("Borrar Imagen", "Delete Image"),
        std::string(tx("Seguro que quieres <cr>borrar</c> esta imagen?\n<cy>",
                       "Are you sure you want to <cr>delete</c> this image?\n<cy>")) + filename + "</c>",
        tx("Cancelar", "Cancel"), tx("Borrar", "Delete"),
        [self, filename](auto*, bool confirmed) {
            if (!confirmed) return;
            auto popup = self.lock();
            if (!popup || !popup->getParent()) return;
            PetManager::get().removeFromGallery(filename);
            PaimonNotify::show(tx("Imagen eliminada", "Image deleted"), NotificationIcon::Info);
            auto* p = static_cast<PetConfigPopup*>(popup.data());
            p->refreshGallery();
            p->applyLive();
        }
    ).showInstant();
}

void PetConfigPopup::onDeleteImage(CCObject* sender) {
    auto btn = typeinfo_cast<CCMenuItemSpriteExtra*>(sender);
    if (!btn) return;
    auto nameObj = typeinfo_cast<CCString*>(btn->getUserObject());
    if (!nameObj) return;

    deleteGalleryImage(nameObj->getCString());
}

void PetConfigPopup::onDeleteSelectedImage(CCObject*) {
    auto const& selected = PetManager::get().config().selectedImage;
    if (selected.empty()) {
        PaimonNotify::show(tx("No hay ninguna imagen seleccionada", "No image selected"), NotificationIcon::Info);
        return;
    }
    deleteGalleryImage(selected);
}

void PetConfigPopup::onDeleteAllImages(CCObject*) {
    auto images = PetManager::get().getGalleryImages();
    if (images.empty()) {
        PaimonNotify::show(tx("La galeria ya esta vacia", "Gallery is already empty"), NotificationIcon::Info);
        return;
    }

    std::string msg = fmt::format(
        fmt::runtime(tx("Seguro que quieres <cr>borrar TODAS</c> las {} imagenes?\nEsto no se puede deshacer!",
                        "Are you sure you want to <cr>delete ALL</c> {} images?\nThis cannot be undone!")),
        images.size()
    );

    WeakRef<PetConfigPopup> self = this;
    PopupManager::get().quickPopup(
        tx("Borrar Todas", "Delete All"),
        msg,
        tx("Cancelar", "Cancel"), tx("Borrar todo", "Delete all"),
        [self](auto*, bool confirmed) {
            if (!confirmed) return;
            auto popup = self.lock();
            if (!popup || !popup->getParent()) return;

            int cleaned = PetManager::get().cleanupInvalidImages();
            PetManager::get().removeAllFromGallery();

            std::string note = tx("Todas las imagenes borradas!", "All images deleted!");
            if (cleaned > 0) {
                note += fmt::format(fmt::runtime(tx(" ({} archivos corruptos eliminados)", " ({} corrupt files removed)")), cleaned);
            }
            PaimonNotify::show(note, NotificationIcon::Success);
            static_cast<PetConfigPopup*>(popup.data())->refreshGallery();
        }
    ).showInstant();
}

void PetConfigPopup::onSelectImage(CCObject* sender) {
    auto btn = typeinfo_cast<CCMenuItemSpriteExtra*>(sender);
    if (!btn) return;
    auto nameObj = typeinfo_cast<CCString*>(btn->getUserObject());
    if (!nameObj) return;

    std::string filename = nameObj->getCString();
    PetManager::get().setImage(filename);
    PaimonNotify::show(tx("Mascota elegida!", "Pet selected!"), NotificationIcon::Success);
    queueRefreshGallery();
}

void PetConfigPopup::onOpenShop(CCObject*) {
    auto shop = PaimonShopPopup::create();
    if (shop) shop->show();
}

void PetConfigPopup::onNextStep(CCObject*) {
    if (m_tabs.size() > 1) onTabSwitch(m_tabs[1]);
}


void PetConfigPopup::buildSettingsTab() {
    auto content = m_mainLayer->getContentSize();
    float scrollW = content.width - 24.f;
    float scrollH = content.height - 92.f;
    float innerW = kit::cardInnerWidth(scrollW);

    addTabIntro(m_settingsTab, content.width, content.height - 66.f,
                tx("Activa la mascota y decide donde quieres verla.",
                   "Enable the pet and choose where you want to see it."));

    auto& cfg = PetManager::get().config();

    auto fmtTimes = [](double v) { return fmt::format("x{:.2f}", v); };
    auto fmtPlain = [](double v) { return fmt::format("{:.2f}", v); };
    auto fmtInt   = [](double v) { return fmt::format("{:.0f}", v); };
    auto fmtPct255 = [](double v) {
        return fmt::format("{}%", static_cast<int>(v / 255.0 * 100.0));
    };

    auto* hero = kit::makeHeroToggle(scrollW,
        tx("Activar mascota", "Enable pet"),
        tx("Tu imagen elegida seguira al cursor.", "Your chosen image will follow the cursor."),
        cfg.enabled,
        [this](bool v) {
            auto& c = PetManager::get().config();
            c.enabled = v;
            syncEnableToggles();
            applyLive();
            if (v && c.selectedImage.empty()) {
                PaimonNotify::show(
                    tx("Elige primero una imagen en la pestaña Imagen.",
                       "Pick an image in the Image tab first."),
                    NotificationIcon::Info
                );
            }
        },
        &m_settingsEnableToggle, nullptr);

    auto* lookCard = kit::makeCard(scrollW, tx("Apariencia", "Appearance"), {120, 210, 255}, {
        kit::makeSliderRow(innerW,
            tx("Tamaño", "Size"), tx("Que tan grande se ve la mascota.", "How large the pet appears."),
            cfg.scale, 0.1, 3.0, fmtTimes,
            [this](double v) {
                PetManager::get().config().scale = static_cast<float>(v);
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Opacidad", "Opacity"), tx("100% = solida, menos = transparente.", "100% = solid, lower = transparent."),
            static_cast<double>(cfg.opacity), 0.0, 255.0, fmtPct255,
            [this](double v) {
                auto& c = PetManager::get().config();
                c.opacity = std::max(0, std::min(255, static_cast<int>(v)));
                applyLive();
            }),
    });

    auto* moveCard = kit::makeCard(scrollW, tx("Movimiento", "Movement"), {130, 240, 170}, {
        kit::makeSliderRow(innerW,
            tx("Velocidad de seguimiento", "Follow speed"),
            tx("Bajo = perezosa, alto = pegada al cursor.", "Low = lazy, high = sticks to cursor."),
            cfg.sensitivity, 0.01, 1.0, fmtPlain,
            [this](double v) {
                PetManager::get().config().sensitivity = static_cast<float>(v);
                applyLive();
            }),
        kit::makeToggleRow(innerW,
            tx("Mirar hacia donde va", "Face movement direction"),
            tx("Se voltea segun la direccion del movimiento.", "Flips based on movement direction."),
            cfg.flipOnDirection,
            [this](bool v) {
                PetManager::get().config().flipOnDirection = v;
                applyLive();
            }),
        kit::makeToggleRow(innerW,
            tx("Rebotar al moverse", "Bounce while moving"),
            tx("Da saltitos mientras sigue al cursor.", "Hops gently while following the cursor."),
            cfg.bounce,
            [this](bool v) {
                PetManager::get().config().bounce = v;
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Altura del rebote", "Bounce height"), tx("Cuanto sube en cada saltito.", "How high each hop rises."),
            cfg.bounceHeight, 0.0, 20.0, fmtInt,
            [this](double v) {
                PetManager::get().config().bounceHeight = static_cast<float>(v);
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Velocidad del rebote", "Bounce speed"), tx("Saltitos por segundo.", "Hops per second."),
            cfg.bounceSpeed, 0.5, 10.0, fmtPlain,
            [this](double v) {
                PetManager::get().config().bounceSpeed = static_cast<float>(v);
                applyLive();
            }),
    });

    auto* whereCard = kit::makeCard(scrollW, tx("Donde aparece", "Visibility"), {255, 200, 100}, {
        kit::makeToggleRow(innerW,
            tx("En todos los menus", "In all menus"),
            tx("Aparece en todos los menus y pantallas fuera del juego.",
               "Appears in all menus and screens outside gameplay."),
            cfg.allLayers,
            [this](bool v) {
                auto& c = PetManager::get().config();
                c.allLayers = v;
                if (!v && allNonGameplayLayersSelected(c.visibleLayers)) {
                    for (auto const& layerName : PET_LAYER_OPTIONS) {
                        if (isPetGameplayLayer(layerName)) continue;
                        c.visibleLayers.erase(layerName);
                    }
                }
                applyLive();
            },
            &m_allLayersToggle),
        kit::makeToggleRow(innerW,
            tx("Durante el juego", "During gameplay"),
            tx("Tambien aparece mientras juegas un nivel.", "Also appears while playing a level."),
            cfg.showInGameplay,
            [this](bool v) {
                PetManager::get().config().showInGameplay = v;
                applyLive();
            },
            &m_showInGameplayToggle),
        kit::makeButtonRow(innerW,
            tx("Elegir pantallas", "Choose screens"),
            tx("Elige una por una las pantallas fuera del juego.", "Pick non-gameplay screens one by one."),
            tx("Abrir", "Open"),
            [this] { openLayerPicker(); }),
    });

    auto* footer = kit::makeHint(scrollW,
        tx("En Extras puedes cambiar animaciones, efectos y reacciones.",
           "In Extras you can customize animations, effects, and reactions."));

    m_scrollLayer = kit::makeScrollStack({scrollW, scrollH},
        {hero, whereCard, lookCard, moveCard, footer});
    m_scrollLayer->setPosition({12.f, 12.f});
    m_settingsTab->addChild(m_scrollLayer, 5);
}


void PetConfigPopup::buildAdvancedTab() {
    auto content = m_mainLayer->getContentSize();
    float scrollW = content.width - 24.f;
    float scrollH = content.height - 92.f;
    float innerW = kit::cardInnerWidth(scrollW);

    addTabIntro(m_advancedTab, content.width, content.height - 66.f,
                tx("Opcional: ajusta los efectos y las reacciones de tu mascota.",
                   "Optional: customize your pet's effects and reactions."));

    auto& cfg = PetManager::get().config();

    auto fmtTimes = [](double v) { return fmt::format("x{:.2f}", v); };
    auto fmtPlain = [](double v) { return fmt::format("{:.2f}", v); };
    auto fmtF1    = [](double v) { return fmt::format("{:.1f}", v); };
    auto fmtInt   = [](double v) { return fmt::format("{:.0f}", v); };
    auto fmtSecs  = [](double v) { return fmt::format("{:.0f}s", v); };
    auto fmtDeg   = [](double v) { return fmt::format(fmt::runtime(tx("{:.0f} gr", "{:.0f} deg")), v); };

    auto makeStateRow = [this, innerW](int idx) -> CCNode* {
        auto* row = CCNode::create();
        row->setAnchorPoint({0.f, 0.f});
        row->setContentSize({innerW, 30.f});

        auto* title = CCLabelBMFont::create(iconStateName(idx), "bigFont.fnt");
        title->setAnchorPoint({0.f, 1.f});
        title->setColor(kit::kTitleColor);
        title->limitLabelWidth(innerW - 90.f, 0.40f, 0.1f);
        title->setPosition({10.f, 27.f});
        row->addChild(title);

        std::string current = PetManager::get().getIconStateImage(kIconStateEnums[idx]);
        auto* value = CCLabelBMFont::create(
            fmt::format(fmt::runtime(tx("Imagen: {}", "Image: {}")),
                        current.empty() ? tx("(la de la galeria)", "(from gallery)") : current.c_str()).c_str(),
            "chatFont.fnt");
        value->setAnchorPoint({0.f, 0.5f});
        value->setScale(0.42f);
        value->setColor(kit::kDescColor);
        value->limitLabelWidth(innerW - 90.f, 0.42f, 0.1f);
        value->setPosition({10.f, 8.f});
        row->addChild(value);
        m_iconStateValueLabels[static_cast<size_t>(idx)] = value;

        auto* menu = CCMenu::create();
        menu->setPosition({0.f, 0.f});
        menu->setTouchPriority(
            CCDirector::get()->getTouchDispatcher()->getTargetPrio() - 2);
        row->addChild(menu, 5);

        auto* btn = paimon::ui::makeButton(
            tx("Cambiar", "Change"), [this, idx] { pickIconStateImage(idx); },
            paimon::ui::Btn::Gray, 69.f, 0.56f, "bigFont.fnt");
        btn->setPosition({innerW - 14.f - btn->getContentSize().width * std::abs(btn->getScaleX()) / 2.f, 15.f});
        menu->addChild(btn);

        return row;
    };

    auto* statesCard = kit::makeCard(scrollW, tx("Imagenes para cada estado", "Images per state"), {255, 140, 220}, {
        kit::makeHint(innerW,
            tx("Usa una imagen distinta cuando la mascota camina, duerme o reacciona. "
               "Si un estado esta vacio, se usa la imagen de la Galeria.",
               "Use a different image when your pet walks, sleeps, or reacts. "
               "If a state is empty, the Gallery image is used.")),
        makeStateRow(0),
        makeStateRow(1),
        makeStateRow(2),
        makeStateRow(3),
    });

    auto* animCard = kit::makeCard(scrollW, tx("Animaciones extra", "Extra animations"), {120, 210, 255}, {
        kit::makeToggleRow(innerW,
            tx("Respirar en reposo", "Idle breathing"),
            tx("Crece y encoge suavemente cuando esta quieta.", "Gently scales up and down while idle."),
            cfg.idleAnimation,
            [this](bool v) {
                PetManager::get().config().idleAnimation = v;
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Cuanto respira", "Breath amount"), tx("Cuanto crece en cada respiracion.", "How much it expands each breath."),
            cfg.idleBreathScale, 0.0, 0.15,
            [](double v) { return fmt::format("{:.3f}", v); },
            [this](double v) {
                PetManager::get().config().idleBreathScale = static_cast<float>(v);
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Velocidad al respirar", "Breath speed"), tx("Respiraciones por segundo.", "Breaths per second."),
            cfg.idleBreathSpeed, 0.5, 5.0, fmtF1,
            [this](double v) {
                PetManager::get().config().idleBreathSpeed = static_cast<float>(v);
                applyLive();
            }),
        kit::makeToggleRow(innerW,
            tx("Aplastarse al frenar", "Squish on stop"),
            tx("Efecto de dibujo animado al detenerse.", "Cartoon squash effect when stopping."),
            cfg.squishOnLand,
            [this](bool v) {
                PetManager::get().config().squishOnLand = v;
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Cuanto se aplasta", "Squish amount"), tx("0 = nada, 0.5 = mucho.", "0 = none, 0.5 = heavy."),
            cfg.squishAmount, 0.0, 0.5, fmtPlain,
            [this](double v) {
                PetManager::get().config().squishAmount = static_cast<float>(v);
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Inclinacion maxima", "Max tilt"), tx("Cuanto se ladea al girar.", "How much it tilts when turning."),
            cfg.maxTilt, 0.0, 45.0, fmtDeg,
            [this](double v) {
                PetManager::get().config().maxTilt = static_cast<float>(v);
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Suavidad del giro", "Tilt smoothing"), tx("Que tan suave vuelve a enderezarse.", "How smoothly it levels back out."),
            cfg.rotationDamping, 0.0, 1.0, fmtPlain,
            [this](double v) {
                PetManager::get().config().rotationDamping = static_cast<float>(v);
                applyLive();
            }),
    });

    auto* offsetCard = kit::makeCard(scrollW, tx("Posicion respecto al cursor", "Offset from cursor"), {130, 240, 170}, {
        kit::makeSliderRow(innerW,
            tx("Desplazamiento X", "Offset X"), tx("Negativo = izquierda, positivo = derecha.", "Negative = left, positive = right."),
            cfg.offsetX, -50.0, 50.0, fmtInt,
            [this](double v) {
                PetManager::get().config().offsetX = static_cast<float>(v);
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Desplazamiento Y", "Offset Y"), tx("Positivo = por encima del cursor.", "Positive = above the cursor."),
            cfg.offsetY, -50.0, 100.0, fmtInt,
            [this](double v) {
                PetManager::get().config().offsetY = static_cast<float>(v);
                applyLive();
            }),
    });

    auto* trailCard = kit::makeCard(scrollW, tx("Estela", "Trail"), {255, 200, 100}, {
        kit::makeToggleRow(innerW,
            tx("Mostrar estela", "Show trail"),
            tx("Deja un rastro brillante al moverse.", "Leaves a glowing trail while moving."),
            cfg.showTrail,
            [this](bool v) {
                PetManager::get().config().showTrail = v;
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Largo", "Length"), tx("Cuanto dura el rastro.", "How long the trail lasts."),
            cfg.trailLength, 5.0, 100.0, fmtInt,
            [this](double v) {
                PetManager::get().config().trailLength = static_cast<float>(v);
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Grosor", "Width"), tx("Ancho de la estela.", "Width of the trail."),
            cfg.trailWidth, 1.0, 20.0, fmtF1,
            [this](double v) {
                PetManager::get().config().trailWidth = static_cast<float>(v);
                applyLive();
            }),
    });

    auto* shadowCard = kit::makeCard(scrollW, tx("Sombra", "Shadow"), {170, 170, 255}, {
        kit::makeToggleRow(innerW,
            tx("Mostrar sombra", "Show shadow"),
            tx("Una sombra suave debajo de la mascota.", "A soft shadow beneath the pet."),
            cfg.showShadow,
            [this](bool v) {
                PetManager::get().config().showShadow = v;
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Sombra X", "Shadow X"), tx("Mueve la sombra a los lados.", "Shifts shadow horizontally."),
            cfg.shadowOffsetX, -20.0, 20.0, fmtInt,
            [this](double v) {
                PetManager::get().config().shadowOffsetX = static_cast<float>(v);
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Sombra Y", "Shadow Y"), tx("Mueve la sombra arriba o abajo.", "Shifts shadow vertically."),
            cfg.shadowOffsetY, -20.0, 20.0, fmtInt,
            [this](double v) {
                PetManager::get().config().shadowOffsetY = static_cast<float>(v);
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Opacidad de la sombra", "Shadow opacity"), tx("Que tan oscura se ve.", "How dark the shadow appears."),
            static_cast<double>(cfg.shadowOpacity), 0.0, 200.0, fmtInt,
            [this](double v) {
                PetManager::get().config().shadowOpacity = static_cast<int>(v);
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Tamaño de la sombra", "Shadow size"), tx("Relativo al tamaño de la mascota.", "Relative to the pet size."),
            cfg.shadowScale, 0.5, 2.0, fmtTimes,
            [this](double v) {
                PetManager::get().config().shadowScale = static_cast<float>(v);
                applyLive();
            }),
    });

    int particleIdx = std::max(0, std::min(4, cfg.particleType));
    auto* particleCard = kit::makeCard(scrollW, tx("Particulas", "Particles"), {255, 170, 120}, {
        kit::makeToggleRow(innerW,
            tx("Soltar particulas", "Emit particles"),
            tx("La mascota emite particulas al moverse.", "The pet emits particles while moving."),
            cfg.showParticles,
            [this](bool v) {
                PetManager::get().config().showParticles = v;
                applyLive();
            }),
        kit::makeSelectRow(innerW,
            tx("Tipo", "Type"), tx("Forma de las particulas.", "Shape of the particles."),
            {tx("Chispas", "Sparkles"), tx("Corazones", "Hearts"), tx("Estrellas", "Stars"), tx("Nieve", "Snow"), tx("Burbujas", "Bubbles")}, particleIdx,
            [this](int idx) {
                PetManager::get().config().particleType = idx;
                applyLive();
            }),
        kit::makeButtonRow(innerW,
            tx("Color", "Color"), tx("Elige el color de las particulas.", "Choose the particle color."),
            tx("Elegir", "Pick"),
            [this] {
                auto& c = PetManager::get().config();
                auto currentColor = ccc4(c.particleColor.r, c.particleColor.g, c.particleColor.b, 255);
                auto* picker = geode::ColorPickPopup::create(currentColor);
                if (!picker) return;
                picker->setCallback([this](ccColor4B const& color) {
                    auto& cc = PetManager::get().config();
                    cc.particleColor = ccc3(color.r, color.g, color.b);
                    applyLive();
                });
                picker->show();
            }),
        kit::makeSliderRow(innerW,
            tx("Cantidad", "Rate"), tx("Particulas por segundo.", "Particles per second."),
            cfg.particleRate, 1.0, 30.0, fmtInt,
            [this](double v) {
                PetManager::get().config().particleRate = static_cast<float>(v);
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Tamaño", "Size"), tx("Tamaño de cada particula.", "Size of each particle."),
            cfg.particleSize, 1.0, 10.0, fmtF1,
            [this](double v) {
                PetManager::get().config().particleSize = static_cast<float>(v);
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Gravedad", "Gravity"), tx("Negativa = caen, positiva = flotan.", "Negative = fall, positive = float."),
            cfg.particleGravity, -50.0, 50.0, fmtInt,
            [this](double v) {
                PetManager::get().config().particleGravity = static_cast<float>(v);
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Duracion", "Lifetime"), tx("Segundos que vive cada particula.", "Seconds each particle lasts."),
            cfg.particleLifetime, 0.5, 5.0, fmtF1,
            [this](double v) {
                PetManager::get().config().particleLifetime = static_cast<float>(v);
                applyLive();
            }),
    });

    auto fmtPct100 = [](double v) { return fmt::format("{}%", static_cast<int>(std::lround(v * 100.0))); };

    auto* audioGestureCard = kit::makeCard(scrollW, tx("Audios y Gestos", "Audio & Gestures"), {130, 235, 255}, {
        kit::makeToggleRow(innerW,
            tx("Activar audios de la mascota", "Enable pet audio"),
            tx("Reproduce sonidos al hacer click, al acariciar o al hacer gestos.",
               "Plays sounds when clicking, petting, or doing gestures."),
            cfg.enableAudio,
            [this](bool v) {
                PetManager::get().config().enableAudio = v;
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Volumen de audio", "Audio volume"), tx("Relativo al volumen de efectos de GD.", "Relative to GD SFX volume."),
            cfg.audioVolume, 0.0, 1.0, fmtPct100,
            [this](double v) {
                PetManager::get().config().audioVolume = static_cast<float>(v);
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Variacion de tono", "Pitch variation"), tx("Cambia ligeramente el pitch para sonar mas natural.", "Slightly varies pitch for a more natural sound."),
            cfg.audioPitchRandom, 0.0, 0.35, fmtPct100,
            [this](double v) {
                PetManager::get().config().audioPitchRandom = static_cast<float>(v);
                applyLive();
            }),
        kit::makeButtonRow(innerW,
            tx("Audios de click y gestos", "Click & gesture audio"),
            tx("Añade varios audios aleatorios al click y a cada gesto.", "Add random audio clips to clicks and each gesture."),
            tx("Configurar", "Configure"),
            [this] { openAudioGesturesEditor(0); },
            paimon::ui::Btn::Cyan),
        kit::makeToggleRow(innerW,
            tx("Gestos espontaneos", "Spontaneous gestures"),
            tx("La mascota hace gestos con su audio de vez en cuando en reposo.",
               "The pet occasionally performs gestures with audio while idle."),
            cfg.enableAutoGestures,
            [this](bool v) {
                PetManager::get().config().enableAutoGestures = v;
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Cada cuanto hace un gesto", "Gesture interval"), tx("Segundos entre gestos espontaneos.", "Seconds between spontaneous gestures."),
            cfg.autoGestureInterval, 10.0, 180.0, fmtSecs,
            [this](double v) {
                PetManager::get().config().autoGestureInterval = static_cast<float>(v);
                applyLive();
            }),
        kit::makeButtonRow(innerW,
            tx("Probar gesto aleatorio", "Test random gesture"),
            tx("Lanza un gesto en vivo con animacion, particulas y audio.",
               "Triggers a live gesture with animation, particles, and audio."),
            tx("Probar", "Test"),
            [] {
                auto& pet = PetManager::get();
                if (!pet.config().enabled) {
                    PaimonNotify::show(tx("Activa primero la mascota en Ajustes.", "Enable the pet in Settings first."), NotificationIcon::Info);
                    return;
                }
                int idx = rand() % static_cast<int>(PetGesture::Count);
                pet.triggerGesture(static_cast<PetGesture>(idx), pet.config().enableSpeech, true);
            },
            paimon::ui::Btn::Green),
    });

    auto& petMgr = PetManager::get();
    std::string affectionDesc = fmt::format(
        fmt::runtime(tx("Nivel {} ({}/{} XP)  |  Clicks: {}  |  Caricias: {}",
                        "Level {} ({}/{} XP)  |  Clicks: {}  |  Pets: {}")),
        petMgr.affectionLevel(), petMgr.affectionLevelProgressXp(), petMgr.affectionLevelNeededXp(),
        cfg.totalClicks, cfg.totalPets);
    auto* funCard = kit::makeCard(scrollW, tx("Caricias, Musica y Paseo Libre", "Petting, Music & Free Roam"), {255, 165, 220}, {
        kit::makeHint(innerW, affectionDesc.c_str()),
        kit::makeToggleRow(innerW,
            tx("Modo caricias", "Petting mode"),
            tx("Frota el cursor sobre la mascota para darle caricias, corazones y subir afinidad.",
               "Rub the cursor over the pet for hearts and affection XP."),
            cfg.enablePetting,
            [this](bool v) {
                PetManager::get().config().enablePetting = v;
                applyLive();
            }),
        kit::makeToggleRow(innerW,
            tx("Paseo libre por la pantalla", "Free screen roam"),
            tx("La mascota explora libremente en lugar de ir pegada al cursor.",
               "The pet wanders freely instead of sticking to the cursor."),
            cfg.wanderMode,
            [this](bool v) {
                PetManager::get().config().wanderMode = v;
                applyLive();
            }),
        kit::makeToggleRow(innerW,
            tx("Bailar al ritmo de la musica", "Dance to music"),
            tx("Rebota suavemente siguiendo el beat del juego.",
               "Gently bounces along with the game's beat."),
            cfg.reactToMusic,
            [this](bool v) {
                PetManager::get().config().reactToMusic = v;
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Intensidad del baile", "Dance strength"), tx("Que tanto pulsa con la musica.", "How strongly it pulses to the beat."),
            cfg.musicBounceStrength, 0.04, 0.35, fmtPct100,
            [this](double v) {
                PetManager::get().config().musicBounceStrength = static_cast<float>(v);
                applyLive();
            }),
    });

    auto* speechCard = kit::makeCard(scrollW, tx("Dialogos", "Dialogue"), {170, 255, 170}, {
        kit::makeToggleRow(innerW,
            tx("Hablar de vez en cuando", "Speak occasionally"),
            tx("Muestra burbujas de dialogo segun lo que pasa en el juego.",
               "Shows speech bubbles reacting to what happens in-game."),
            cfg.enableSpeech,
            [this](bool v) {
                PetManager::get().config().enableSpeech = v;
                applyLive();
            }),
        kit::makeButtonRow(innerW,
            tx("Editar dialogos y pesos", "Edit dialogues & weights"),
            tx("Cambia textos, añade frases, ajusta probabilidades y audio por frase.",
               "Edit text, add lines, adjust weights, and set per-line audio."),
            tx("Editar", "Edit"),
            [this] { openDialoguesEditor(PetDialogueCategory::Idle); },
            paimon::ui::Btn::Green),
        kit::makeToggleRow(innerW,
            tx("Efecto maquina de escribir", "Typewriter effect"),
            tx("Las letras aparecen progresivamente en la burbuja.",
               "Letters appear gradually inside the speech bubble."),
            cfg.speechTypewriter,
            [this](bool v) {
                PetManager::get().config().speechTypewriter = v;
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Cada cuanto habla", "Speech interval"), tx("Segundos entre frases.", "Seconds between lines."),
            cfg.speechInterval, 5.0, 120.0, fmtSecs,
            [this](double v) {
                PetManager::get().config().speechInterval = static_cast<float>(v);
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Duracion de la frase", "Bubble duration"), tx("Segundos que dura la burbuja.", "Seconds the bubble stays visible."),
            cfg.speechDuration, 1.0, 10.0, fmtSecs,
            [this](double v) {
                PetManager::get().config().speechDuration = static_cast<float>(v);
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Tamaño de la burbuja", "Bubble size"), tx("Escala del globo de texto.", "Scale of the speech bubble."),
            cfg.speechBubbleScale, 0.2, 1.0, fmtTimes,
            [this](double v) {
                PetManager::get().config().speechBubbleScale = static_cast<float>(v);
                applyLive();
            }),
        kit::makeColorRow(innerW,
            tx("Color de fondo del globo", "Bubble background"), tx("Color interior de la burbuja.", "Inside color of the bubble."),
            cfg.speechBgColor,
            [this](ccColor3B col) {
                PetManager::get().config().speechBgColor = col;
                applyLive();
            }),
        kit::makeColorRow(innerW,
            tx("Color del borde del globo", "Bubble border"), tx("Color del contorno de la burbuja.", "Outline color of the bubble."),
            cfg.speechBorderColor,
            [this](ccColor3B col) {
                PetManager::get().config().speechBorderColor = col;
                applyLive();
            }),
        kit::makeColorRow(innerW,
            tx("Color del texto", "Text color"), tx("Color de las letras en la burbuja.", "Color of the text inside the bubble."),
            cfg.speechTextColor,
            [this](ccColor3B col) {
                PetManager::get().config().speechTextColor = col;
                applyLive();
            }),
    });

    auto* sleepCard = kit::makeCard(scrollW, tx("Sueño", "Sleep"), {200, 180, 255}, {
        kit::makeToggleRow(innerW,
            tx("Dormirse si no haces nada", "Sleep when idle"),
            tx("Tras un rato quieta se duerme con un Zzz. Se despierta al mover el raton.",
               "Falls asleep with Zzz after a while. Wakes up when you move the mouse."),
            cfg.enableSleep,
            [this](bool v) {
                PetManager::get().config().enableSleep = v;
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Se duerme tras", "Sleep delay"), tx("Segundos sin actividad.", "Seconds without activity."),
            cfg.sleepAfterSeconds, 10.0, 300.0, fmtSecs,
            [this](double v) {
                PetManager::get().config().sleepAfterSeconds = static_cast<float>(v);
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Balanceo al dormir", "Sleep sway"), tx("Cuanto se mece mientras duerme.", "How much it sways while sleeping."),
            cfg.sleepBobAmount, 0.0, 10.0, fmtF1,
            [this](double v) {
                PetManager::get().config().sleepBobAmount = static_cast<float>(v);
                applyLive();
            }),
    });

    auto* clickCard = kit::makeCard(scrollW, tx("Al hacerle click", "On click"), {255, 220, 130}, {
        kit::makeToggleRow(innerW,
            tx("Reaccionar al click", "React to click"),
            tx("Salta y dice algo cuando le haces click.", "Jumps and says something when you click it."),
            cfg.enableClickInteraction,
            [this](bool v) {
                PetManager::get().config().enableClickInteraction = v;
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Duracion", "Duration"), tx("Segundos que dura la reaccion.", "Seconds the reaction lasts."),
            cfg.clickReactionDuration, 0.5, 5.0, fmtSecs,
            [this](double v) {
                PetManager::get().config().clickReactionDuration = static_cast<float>(v);
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Altura del salto", "Jump height"), tx("Cuanto salta de alegria.", "How high it jumps with joy."),
            cfg.clickJumpHeight, 5.0, 50.0, fmtInt,
            [this](double v) {
                PetManager::get().config().clickJumpHeight = static_cast<float>(v);
                applyLive();
            }),
    });

    auto* reactCard = kit::makeCard(scrollW, tx("Reacciones del juego", "Game reactions"), {255, 140, 140}, {
        kit::makeToggleRow(innerW,
            tx("Al completar un nivel", "On level complete"),
            tx("Celebra con saltos y giros.", "Celebrates with jumps and spins."),
            cfg.reactToLevelComplete,
            [this](bool v) {
                PetManager::get().config().reactToLevelComplete = v;
                applyLive();
            }),
        kit::makeToggleRow(innerW,
            tx("Al morir", "On death"),
            tx("Te anima cuando pierdes.", "Cheers you on when you crash."),
            cfg.reactToDeath,
            [this](bool v) {
                PetManager::get().config().reactToDeath = v;
                applyLive();
            }),
        kit::makeToggleRow(innerW,
            tx("Al salir del modo practica", "On practice exit"),
            tx("Reacciona al terminar la practica.", "Reacts when exiting practice mode."),
            cfg.reactToPracticeExit,
            [this](bool v) {
                PetManager::get().config().reactToPracticeExit = v;
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Duracion", "Duration"), tx("Segundos que dura la celebracion.", "Seconds the celebration lasts."),
            cfg.reactionDuration, 0.5, 5.0, fmtSecs,
            [this](double v) {
                PetManager::get().config().reactionDuration = static_cast<float>(v);
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Altura del salto", "Jump height"), tx("Cuanto salta al celebrar.", "How high it jumps when celebrating."),
            cfg.reactionJumpHeight, 5.0, 60.0, fmtInt,
            [this](double v) {
                PetManager::get().config().reactionJumpHeight = static_cast<float>(v);
                applyLive();
            }),
        kit::makeSliderRow(innerW,
            tx("Velocidad del giro", "Spin speed"), tx("Grados por segundo al girar.", "Degrees per second while spinning."),
            cfg.reactionSpinSpeed, 90.0, 720.0, fmtDeg,
            [this](double v) {
                PetManager::get().config().reactionSpinSpeed = static_cast<float>(v);
                applyLive();
            }),
    });

    m_advancedScroll = kit::makeScrollStack({scrollW, scrollH},
        {speechCard, audioGestureCard, funCard, clickCard, reactCard,
         offsetCard, animCard, trailCard, shadowCard, particleCard, sleepCard, statesCard});
    m_advancedScroll->setPosition({12.f, 12.f});
    m_advancedTab->addChild(m_advancedScroll, 5);
}


void PetConfigPopup::openLayerPicker() {
    auto popup = PetLayerPickerPopup::create(this);
    if (popup) popup->show();
}

void PetConfigPopup::openDialoguesEditor(PetDialogueCategory cat) {
    if (auto* popup = PetDialoguesPopup::create(cat)) {
        popup->show();
    }
}

void PetConfigPopup::openAudioGesturesEditor(int initialSlot) {
    if (auto* popup = PetAudioGesturesPopup::create(initialSlot)) {
        popup->show();
    }
}

void PetConfigPopup::pickIconStateImage(int stateIdx) {
    if (stateIdx < 0 || stateIdx >= kIconStateCount) return;
    auto state = kIconStateEnums[stateIdx];

    WeakRef<PetConfigPopup> self = this;
    pt::pickImage([self, state](geode::Result<std::optional<std::filesystem::path>> result) {
        auto popup = self.lock();
        if (!popup) return;
        auto pathOpt = std::move(result).unwrapOr(std::nullopt);
        if (!pathOpt || pathOpt->empty()) return;

        auto filename = PetManager::get().addToGallery(*pathOpt);
        if (!filename.empty()) {
            PetManager::get().setIconStateImage(state, filename);
            PaimonNotify::show(tx("Imagen del estado asignada!", "State image assigned!"), NotificationIcon::Success);
            auto* p = static_cast<PetConfigPopup*>(popup.data());
            p->refreshIconStateLabels();
            p->refreshGallery();
        } else {
            PaimonNotify::show(tx("No se pudo añadir la imagen", "Could not add image"), NotificationIcon::Error);
        }
    });
}

void PetConfigPopup::refreshIconStateLabels() {
    for (int i = 0; i < kIconStateCount; ++i) {
        auto* lbl = m_iconStateValueLabels[static_cast<size_t>(i)];
        if (!lbl) continue;
        std::string current = PetManager::get().getIconStateImage(kIconStateEnums[i]);
        lbl->setString(fmt::format(
            fmt::runtime(tx("Imagen: {}", "Image: {}")),
            current.empty() ? tx("(la de la galeria)", "(from gallery)") : current.c_str()).c_str());
    }
}

void PetConfigPopup::refreshVisibleLayerControls() {
    auto& cfg = PetManager::get().config();

    if (m_allLayersToggle) {
        m_allLayersToggle->toggle(cfg.allLayers);
    }
    if (m_showInGameplayToggle) {
        m_showInGameplayToggle->toggle(cfg.showInGameplay);
    }
}


void PetConfigPopup::applyLive() {
    auto& pet = PetManager::get();
    pet.applyConfigLive();

    syncEnableToggles();
    if (m_galleryStatusLabel) {
        auto const& cfg = pet.config();
        if (cfg.selectedImage.empty()) {
            m_galleryStatusLabel->setString(tx("Sin imagen", "No image"));
            m_galleryStatusLabel->setColor(paimon::ui::palette::muted);
        } else if (cfg.enabled) {
            m_galleryStatusLabel->setString(tx("Activa", "Enabled"));
            m_galleryStatusLabel->setColor(paimon::ui::palette::success);
        } else {
            m_galleryStatusLabel->setString(tx("Desactivada", "Disabled"));
            m_galleryStatusLabel->setColor(paimon::ui::palette::muted);
        }
        m_galleryStatusLabel->limitLabelWidth(94.f, 0.26f, 0.1f);
    }

    auto scene = CCDirector::get()->getRunningScene();
    if (pet.config().enabled && scene) {
        // reattach to refresh visibility in the current scene.
        pet.attachToScene(scene);
    } else {
        pet.detachFromScene();
    }
}
