#include "GifHistoryPopup.hpp"
#include "../../../core/RuntimeLifecycle.hpp"

#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/FilesystemPath.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/stb_image.h"

#include <Geode/ui/Scrollbar.hpp>
#include <fmt/format.h>

#include <algorithm>
#include <ctime>
#include <vector>

using namespace geode::prelude;

namespace paimon::gifimport {

using paimon::loc::tx;

namespace kit = paimon::editor::kit;

namespace {

constexpr float kPopupWidth = 450.f;
constexpr float kPopupHeight = 294.f;
constexpr float kMarginX = 14.f;
constexpr float kListY = 42.f;
constexpr float kListWidth = kPopupWidth - kMarginX * 2.f;
constexpr float kListHeight = 180.f;
constexpr float kScrollWidth = kListWidth - 18.f;
constexpr float kScrollHeight = kListHeight - 6.f;
constexpr float kRowWidth = kScrollWidth - 4.f;
constexpr float kRowHeight = 52.f;
constexpr float kRowPitch = 56.f;
constexpr float kThumbSize = 42.f;

// Clip menu touch hit-tests to the ScrollLayer's visible viewport.
class HistoryClippedMenu : public cocos2d::CCMenu {
public:
    static HistoryClippedMenu* create(cocos2d::CCNode* viewport) {
        auto* ret = new HistoryClippedMenu();
        if (ret && ret->init()) {
            ret->m_viewport = viewport;
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }

    bool ccTouchBegan(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override {
        if (m_viewport) {
            auto const pt = touch->getLocation();
            auto const size = m_viewport->getContentSize();
            auto const bl = m_viewport->convertToWorldSpace({0.f, 0.f});
            auto const tr = m_viewport->convertToWorldSpace({size.width, size.height});
            float const minX = std::min(bl.x, tr.x);
            float const maxX = std::max(bl.x, tr.x);
            float const minY = std::min(bl.y, tr.y);
            float const maxY = std::max(bl.y, tr.y);
            if (pt.x < minX || pt.x > maxX || pt.y < minY || pt.y > maxY) {
                return false;
            }
        }
        return CCMenu::ccTouchBegan(touch, event);
    }

private:
    cocos2d::CCNode* m_viewport = nullptr;
};

char const* modeDisplayName(ImportMode mode) {
    switch (mode) {
        case ImportMode::Blocks: return tx("Bloques", "Blocks");
        case ImportMode::Art: return "Art";
        case ImportMode::Paint: return tx("Pintura", "Paint");
        case ImportMode::Render: return "Render";
        case ImportMode::Free: return tx("Libre", "Free");
        case ImportMode::Circles: return tx("Circulos", "Circles");
        case ImportMode::Blur: return "Blur";
        case ImportMode::Vert: return "Vert";
        case ImportMode::VertX: return "VertX";
        case ImportMode::Svg: return "SVG";
    }
    return tx("Bloques", "Blocks");
}

ccColor3B mediaTypeColor(std::string const& type) {
    if (type == "GIF") return kit::tint::violet;
    if (type == "WEBP") return kit::tint::green;
    if (type == "SVG") return kit::tint::gold;
    if (type == "VIDEO") return kit::tint::orange;
    return kit::tint::cyan;
}

char const* fallbackIconForType(std::string const& type) {
    if (type == "GIF" || type == "VIDEO") return "paim_anim_film.png";
    if (type == "SVG") return "paim_gif_modePaint.png";
    return "paim_gif_import.png";
}

std::string formatRelativeAge(std::int64_t epochSeconds) {
    if (epochSeconds <= 0) return {};
    auto const now = static_cast<std::int64_t>(std::time(nullptr));
    auto const diff = std::max<std::int64_t>(0, now - epochSeconds);
    if (diff < 60) return tx("ahora", "now");
    if (diff < 3600) return fmt::format(fmt::runtime(tx("hace {} min", "{}m ago")), diff / 60);
    if (diff < 86400) return fmt::format(fmt::runtime(tx("hace {} h", "{}h ago")), diff / 3600);
    auto const days = diff / 86400;
    if (days < 30) return fmt::format(fmt::runtime(tx("hace {} d", "{}d ago")), days);
    auto const months = days / 30;
    return months == 1 ? tx("hace 1 mes", "1mo ago") : fmt::format(fmt::runtime(tx("hace {} meses", "{}mo ago")), months);
}

CCSprite* loadThumbnailSprite(std::filesystem::path const& thumbPath, bool pixelAlias) {
    if (thumbPath.empty()) return nullptr;
    auto bytesRes = utils::file::readBinary(paimon::paths::toSdkPath(thumbPath));
    if (bytesRes.isErr()) return nullptr;
    auto const& bytes = bytesRes.unwrap();
    if (bytes.empty() || bytes.size() > static_cast<size_t>(std::numeric_limits<int>::max())) return nullptr;

    int infoW = 0, infoH = 0, infoCh = 0;
    if (!stbi_info_from_memory(bytes.data(), static_cast<int>(bytes.size()), &infoW, &infoH, &infoCh)) {
        return nullptr;
    }
#if defined(GEODE_IS_MOBILE)
    constexpr int kMaxThumbDim = 2048;
#else
    constexpr int kMaxThumbDim = 4096;
#endif
    if (infoW <= 0 || infoH <= 0 || infoW > kMaxThumbDim || infoH > kMaxThumbDim) {
        return nullptr;
    }

    int w = 0;
    int h = 0;
    int ch = 0;
    auto* pixels = stbi_load_from_memory(
        bytes.data(), static_cast<int>(bytes.size()), &w, &h, &ch, 4);
    if (!pixels || w <= 0 || h <= 0 || w > kMaxThumbDim || h > kMaxThumbDim) {
        if (pixels) stbi_image_free(pixels);
        return nullptr;
    }

    auto* tex = new CCTexture2D();
    CCSprite* sprite = nullptr;
    if (tex->initWithData(
            pixels, kCCTexture2DPixelFormat_RGBA8888, w, h,
            {static_cast<float>(w), static_cast<float>(h)})) {
        if (pixelAlias) tex->setAliasTexParameters();
        else tex->setAntiAliasTexParameters();
        sprite = CCSprite::createWithTexture(tex);
    }
    tex->release();
    stbi_image_free(pixels);
    return sprite;
}

} // namespace

GifHistoryPopup* GifHistoryPopup::create(SelectCallback onSelect) {
    auto* ret = new GifHistoryPopup();
    if (ret && ret->init(std::move(onSelect))) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool GifHistoryPopup::init(SelectCallback onSelect) {
    if (!PaimonPopup::init(kPopupWidth, kPopupHeight)) return false;
    m_onSelect = std::move(onSelect);

    setID("gif-history-popup"_spr);
    setTitle(tx("Historial de imagenes", "Image History"));
    addCorners(SideArtStyle::PopupGold);
    addInfoButton(tx("Historial de imagenes", "Image History"),
        tx("Guarda automaticamente los archivos cargados e importados con su miniatura y "
           "configuracion.\n\n"
           "- Pulsa <cg>Cargar</c> para abrir de nuevo una imagen en el importador.\n"
           "- Activa <cy>Restaurar ajustes guardados</c> para recuperar tambien el modo y "
           "parametros que usaste con ella.\n"
           "- Pulsa la <cy>estrella</c> para fijar favoritos y evitar que se borren al limpiar.",
           "Automatically saves loaded and imported files with their thumbnail and "
           "settings.\n\n"
           "- Press <cg>Load</c> to reopen an image in the importer.\n"
           "- Enable <cy>Restore saved settings</c> to also recover the mode and "
           "parameters you used with it.\n"
           "- Press the <cy>star</c> to pin favorites and keep them from being deleted when clearing."));

    historyStore().load();

    buildTopBar();
    buildList();
    buildFooter();
    rebuildRows();
    return true;
}

void GifHistoryPopup::buildTopBar() {
    WeakRef<GifHistoryPopup> self = this;
    auto* menu = CCMenu::create();
    menu->setPosition({0.f, 0.f});
    m_mainLayer->addChild(menu, 4);

    constexpr float kTopY = 240.f;
    struct TabSpec {
        Filter filter;
        char const* es;
        char const* en;
    };
    constexpr std::array<TabSpec, 4> kTabs{{
        {Filter::All, "Todos", "All"},
        {Filter::Pinned, "Favoritos", "Favorites"},
        {Filter::Animated, "GIF / Video", "GIF / Video"},
        {Filter::Svg, "SVG", "SVG"},
    }};

    float x = kMarginX;
    constexpr float kTabGap = 5.f;
    constexpr float kTabHeight = 20.f;
    constexpr std::array<float, 4> kTabWidths{72.f, 78.f, 84.f, 56.f};
    for (std::size_t i = 0; i < kTabs.size(); ++i) {
        auto const filter = kTabs[i].filter;
        float const w = kTabWidths[i];
        m_filterPills[i] = kit::pill(
            nullptr, nullptr, tx(kTabs[i].es, kTabs[i].en),
            filter == m_filter ? "GJ_button_01.png" : "GJ_button_04.png",
            {w, kTabHeight},
            [self, filter] {
                if (auto popupRef = self.lock(); auto* popup = popupRef.data()) popup->setFilter(filter);
            },
            "bigFont.fnt");
        m_filterPills[i].button->setPosition({x + w * 0.5f, kTopY});
        menu->addChild(m_filterPills[i].button);
        x += w + kTabGap;
    }

    auto clearBtn = kit::pill(
        "paim_ui_trash.png", "GJ_trashBtn_001.png", tx("Limpiar", "Clear"), "GJ_button_06.png",
        {84.f, kTabHeight},
        [self] {
            if (auto popupRef = self.lock(); auto* popup = popupRef.data()) popup->onClearHistory();
        },
        "goldFont.fnt");
    clearBtn.button->setPosition({kPopupWidth - kMarginX - 42.f, kTopY});
    menu->addChild(clearBtn.button);
}

void GifHistoryPopup::buildList() {
    m_mainLayer->addChild(kit::inset({kMarginX, kListY, kListWidth, kListHeight}, 125));

    m_scroll = ScrollLayer::create({kScrollWidth, kScrollHeight});
    if (m_scroll) {
        m_scroll->setAnchorPoint({0.f, 0.f});
        m_scroll->setPosition({kMarginX + 3.f, kListY + 3.f});
        m_scroll->setID("gif-history-scroll"_spr);
        m_mainLayer->addChild(m_scroll, 3);

        if (auto* bar = Scrollbar::create(m_scroll)) {
            bar->setContentSize({6.f, kScrollHeight - 4.f});
            bar->setPosition({kPopupWidth - kMarginX - 7.f, kListY + kListHeight * 0.5f});
            bar->setID("gif-history-scrollbar"_spr);
            m_mainLayer->addChild(bar, 5);
        }
    }
}

void GifHistoryPopup::buildFooter() {
    WeakRef<GifHistoryPopup> self = this;
    auto* menu = CCMenu::create();
    menu->setPosition({0.f, 0.f});
    m_mainLayer->addChild(menu, 4);

    constexpr float kFooterY = 21.f;
    auto* toggle = paimon::ui::makeToggle(historyStore().restoreOptions(), [self](bool on) {
        if (auto popupRef = self.lock(); auto* popup = popupRef.data()) popup->onToggleRestoreOptions(on);
    }, 0.58f);
    if (toggle) {
        toggle->setPosition({kMarginX + 10.f, kFooterY});
        menu->addChild(toggle);
    }

    auto* toggleLabel = kit::label(
        tx("Restaurar ajustes guardados", "Restore saved settings"), "bigFont.fnt", 0.3f, kit::tint::label);
    toggleLabel->setAnchorPoint({0.f, 0.5f});
    toggleLabel->setPosition({kMarginX + 24.f, kFooterY + 0.5f});
    m_mainLayer->addChild(toggleLabel, 4);

    m_summaryLabel = kit::label("", "bigFont.fnt", 0.28f, kit::tint::muted);
    m_summaryLabel->setAnchorPoint({1.f, 0.5f});
    m_summaryLabel->setPosition({kPopupWidth - kMarginX, kFooterY + 0.5f});
    m_mainLayer->addChild(m_summaryLabel, 4);
}

void GifHistoryPopup::setFilter(Filter filter) {
    if (m_filter == filter) return;
    m_filter = filter;
    rebuildRows();
}

void GifHistoryPopup::rebuildRows() {
    auto& store = historyStore();
    auto const allEntries = store.entries();

    std::size_t pinnedCount = 0;
    std::size_t animCount = 0;
    std::size_t svgCount = 0;
    std::vector<HistoryEntry> shown;
    shown.reserve(allEntries.size());

    for (auto const& e : allEntries) {
        if (e.pinned) ++pinnedCount;
        bool const isAnim = e.mediaType == "GIF" || e.mediaType == "VIDEO" || e.frameCount > 1;
        bool const isSvg = e.mediaType == "SVG";
        if (isAnim) ++animCount;
        if (isSvg) ++svgCount;

        bool keep = true;
        switch (m_filter) {
            case Filter::All: keep = true; break;
            case Filter::Pinned: keep = e.pinned; break;
            case Filter::Animated: keep = isAnim; break;
            case Filter::Svg: keep = isSvg; break;
        }
        if (keep) shown.push_back(e);
    }

    std::array<std::string, 4> tabLabels{
        fmt::format(fmt::runtime(tx("Todos ({})", "All ({})")), allEntries.size()),
        fmt::format("Favs ({})", pinnedCount),
        fmt::format("Anim ({})", animCount),
        fmt::format("SVG ({})", svgCount),
    };
    for (std::size_t i = 0; i < m_filterPills.size(); ++i) {
        bool const active = static_cast<int>(m_filter) == static_cast<int>(i);
        kit::setPillSkin(m_filterPills[i], active ? "GJ_button_01.png" : "GJ_button_04.png");
        kit::setPillText(m_filterPills[i], tabLabels[i]);
    }

    if (m_summaryLabel) {
        m_summaryLabel->setString(
            fmt::format(fmt::runtime(tx("{} / {} guardadas · {} fav", "{} / {} saved · {} fav")),
                allEntries.size(), kMaxHistoryUnpinned + pinnedCount, pinnedCount).c_str());
    }

    if (!m_scroll) return;
    auto* content = m_scroll->m_contentLayer;
    content->removeAllChildren();

    if (shown.empty()) {
        content->setContentSize({kScrollWidth, kScrollHeight});
        char const* msg = m_filter == Filter::All
            ? tx("Todavia no hay imagenes en el historial.\n"
                 "Carga un GIF, video, SVG o imagen para guardarlo aqui.",
                 "No images in history yet.\n"
                 "Load a GIF, video, SVG, or image to save it here.")
            : tx("No hay elementos guardados en esta categoria.",
                 "No saved items in this category.");
        auto* emptyLabel = kit::label(msg, "bigFont.fnt", 0.34f, kit::tint::muted);
        emptyLabel->setAlignment(kCCTextAlignmentCenter);
        emptyLabel->setPosition({kScrollWidth * 0.5f, kScrollHeight * 0.5f});
        kit::setWrapped(emptyLabel, msg, {kScrollWidth - 36.f, 80.f}, 0.34f, 0.24f);
        content->addChild(emptyLabel, 1);
        m_scroll->moveToTop();
        return;
    }

    float const totalHeight = std::max(kScrollHeight,
        static_cast<float>(shown.size()) * kRowPitch + 4.f);
    content->setContentSize({kScrollWidth, totalHeight});

    auto* rowMenu = HistoryClippedMenu::create(m_scroll);
    rowMenu->setPosition({0.f, 0.f});
    rowMenu->setContentSize({kScrollWidth, totalHeight});
    content->addChild(rowMenu, 5);

    WeakRef<GifHistoryPopup> self = this;

    for (std::size_t i = 0; i < shown.size(); ++i) {
        auto const& entry = shown[i];
        float const rowBottom = totalHeight - 2.f - kRowPitch * static_cast<float>(i + 1) + 2.f;
        float const rowCenterY = rowBottom + kRowHeight * 0.5f;

        auto* cardBg = kit::inset({2.f, rowBottom, kRowWidth, kRowHeight}, i % 2 == 0 ? 90 : 112);
        content->addChild(cardBg, 0);

        // Thumbnail preview on checkerboard
        float const thumbX = 8.f;
        float const thumbY = rowBottom + (kRowHeight - kThumbSize) * 0.5f;
        auto* checker = kit::checker(
            {kThumbSize, kThumbSize}, 5.25f, {30, 30, 40}, {44, 44, 56});
        checker->setPosition({thumbX, thumbY});
        content->addChild(checker, 1);

        auto const thumbPath = store.resolveThumbPath(entry);
        bool const aliasThumb = entry.options.mode == ImportMode::Blocks &&
            entry.width > 0 && entry.height > 0 &&
            std::max(entry.width, entry.height) <= 64;
        CCSprite* thumbSprite = loadThumbnailSprite(thumbPath, aliasThumb);
        if (!thumbSprite) {
            thumbSprite = kit::glyph(
                fallbackIconForType(entry.mediaType), "GJ_downloadBtn_001.png",
                24.f, mediaTypeColor(entry.mediaType));
        }
        if (thumbSprite) {
            limitNodeSize(thumbSprite, {kThumbSize - 4.f, kThumbSize - 4.f}, 4.f, 0.01f);
            thumbSprite->setPosition({thumbX + kThumbSize * 0.5f, thumbY + kThumbSize * 0.5f});
            content->addChild(thumbSprite, 2);
        }

        if (entry.pinned) {
            if (auto* badge = kit::glyph(nullptr, "GJ_starsIcon_001.png",
                    11.f, kit::tint::gold)) {
                badge->setPosition({thumbX + 5.f, thumbY + kThumbSize - 5.f});
                content->addChild(badge, 3);
            }
        }

        // Metadata column
        float const infoX = thumbX + kThumbSize + 8.f;
        float const infoMaxX = kRowWidth - 118.f;
        float const infoWidth = std::max(40.f, infoMaxX - infoX);

        std::string const badgeText = fmt::format("[{}]",
            entry.mediaType.empty() ? std::string("IMG") : entry.mediaType);
        auto* typeBadge = kit::label(
            badgeText.c_str(), "bigFont.fnt", 0.27f, mediaTypeColor(entry.mediaType));
        typeBadge->setAnchorPoint({0.f, 0.5f});
        typeBadge->setPosition({infoX, rowBottom + 39.5f});
        content->addChild(typeBadge, 2);

        float const badgeW = typeBadge->getScaledContentSize().width + 5.f;
        auto* nameLabel = kit::label(
            entry.fileName.c_str(), "goldFont.fnt", 0.4f, kit::tint::white);
        nameLabel->setAnchorPoint({0.f, 0.5f});
        nameLabel->limitLabelWidth(std::max(24.f, infoWidth - badgeW), 0.4f, 0.2f);
        nameLabel->setPosition({infoX + badgeW, rowBottom + 40.5f});
        content->addChild(nameLabel, 2);

        bool const available = store.isSourceAvailable(entry);
        std::string metaText;
        if (!available) {
            metaText = tx("Archivo no disponible en disco", "File unavailable on disk");
        } else {
            std::string dims = (entry.width > 0 && entry.height > 0)
                ? fmt::format("{}x{}", entry.width, entry.height)
                : std::string("?x?");
            std::string frames = entry.frameCount > 1
                ? fmt::format(" · {}f", entry.frameCount) : std::string();
            std::string age = formatRelativeAge(entry.lastUsedAt);
            std::string imports = entry.importCount > 0
                ? fmt::format(" · imp. {}x", entry.importCount) : std::string();
            metaText = fmt::format("{}{}{}{}",
                dims, frames, age.empty() ? "" : fmt::format(" · {}", age), imports);
        }
        auto* metaLabel = kit::label(
            metaText.c_str(), "bigFont.fnt", 0.24f,
            available ? kit::tint::muted : kit::tint::red);
        metaLabel->setAnchorPoint({0.f, 0.5f});
        metaLabel->limitLabelWidth(infoWidth, 0.24f, 0.14f);
        metaLabel->setPosition({infoX, rowBottom + 25.5f});
        content->addChild(metaLabel, 2);

        std::string const resStr = entry.options.autoResolution
            ? std::string("Auto")
            : fmt::format("{}px", entry.options.maxDimension);
        std::string const optsText = fmt::format(
            "{} · {} · {} col · {:.0f}k obj",
            modeDisplayName(entry.options.mode),
            resStr,
            entry.options.maxColors,
            entry.options.objectBudget / 1000.f);
        auto* optsLabel = kit::label(
            optsText.c_str(), "bigFont.fnt", 0.22f, kit::tint::sky);
        optsLabel->setAnchorPoint({0.f, 0.5f});
        optsLabel->limitLabelWidth(infoWidth, 0.22f, 0.14f);
        optsLabel->setPosition({infoX, rowBottom + 12.f});
        content->addChild(optsLabel, 2);

        // Action buttons
        std::string const entryId = entry.id;
        auto loadBtn = kit::pill(
            "paim_ui_import.png", "GJ_playBtn2_001.png", tx("Cargar", "Load"),
            available ? "GJ_button_01.png" : "GJ_button_04.png",
            {62.f, 22.f},
            [self, entryId] {
                if (auto popupRef = self.lock(); auto* popup = popupRef.data()) popup->onSelectEntry(entryId);
            });
        loadBtn.button->setPosition({kRowWidth - 82.f, rowCenterY});
        rowMenu->addChild(loadBtn.button);

        auto* pinSprite = kit::glyph(
            nullptr, "GJ_starsIcon_001.png", 16.f,
            entry.pinned ? kit::tint::gold : kit::tint::off);
        if (!entry.pinned) pinSprite->setOpacity(125);
        auto* pinBtn = CCMenuItemExt::createSpriteExtra(pinSprite, [self, entryId](auto*) {
            if (auto popupRef = self.lock(); auto* popup = popupRef.data()) popup->onTogglePin(entryId);
        });
        pinBtn->setSizeMult(1.4f);
        pinBtn->setPosition({kRowWidth - 36.f, rowCenterY});
        rowMenu->addChild(pinBtn);

        auto* delSprite = kit::glyph(
            "paim_ui_trash.png", "GJ_trashBtn_001.png", 15.f, {255, 130, 130});
        auto* delBtn = CCMenuItemExt::createSpriteExtra(delSprite, [self, entryId](auto*) {
            if (auto popupRef = self.lock(); auto* popup = popupRef.data()) popup->onDeleteEntry(entryId);
        });
        delBtn->setSizeMult(1.4f);
        delBtn->setPosition({kRowWidth - 14.f, rowCenterY});
        rowMenu->addChild(delBtn);
    }

    m_scroll->moveToTop();
}

void GifHistoryPopup::onSelectEntry(std::string const& id) {
    auto& store = historyStore();
    auto entryOpt = store.findById(id);
    if (!entryOpt) {
        rebuildRows();
        return;
    }
    if (!store.isSourceAvailable(*entryOpt)) {
        PaimonNotify::show(
            tx("El archivo ya no esta disponible en disco.", "The file is no longer available on disk."),
            NotificationIcon::Warning);
        rebuildRows();
        return;
    }
    bool const restore = store.restoreOptions();
    auto cb = m_onSelect;
    HistoryEntry chosen = std::move(*entryOpt);
    onClose(nullptr);
    if (cb) cb(chosen, restore);
}

void GifHistoryPopup::onTogglePin(std::string const& id) {
    auto& store = historyStore();
    auto entryOpt = store.findById(id);
    if (!entryOpt) return;
    store.setPinned(id, !entryOpt->pinned);
    rebuildRows();
}

void GifHistoryPopup::onDeleteEntry(std::string const& id) {
    historyStore().remove(id);
    rebuildRows();
}

void GifHistoryPopup::onClearHistory() {
    auto const all = historyStore().entries();
    if (all.empty()) {
        PaimonNotify::show(tx("El historial ya esta vacio.", "History is already empty."), NotificationIcon::Info);
        return;
    }
    bool hasUnpinned = false;
    for (auto const& e : all) {
        if (!e.pinned) {
            hasUnpinned = true;
            break;
        }
    }
    bool const keepPinned = hasUnpinned;
    std::string const msg = keepPinned
        ? tx("Se eliminaran todas las imagenes no fijadas del historial.\nLos favoritos se conservaran.",
             "All unpinned images will be removed from history.\nFavorites will be kept.")
        : tx("Solo quedan imagenes fijadas en favoritos.\nDeseas limpiar tambien los favoritos?",
             "Only pinned favorites remain.\nDo you want to clear favorites too?");

    WeakRef<GifHistoryPopup> self = this;
    geode::createQuickPopup(
        tx("Limpiar historial", "Clear history"),
        msg,
        tx("Cancelar", "Cancel"),
        tx("Limpiar", "Clear"),
        [self, keepPinned](auto*, bool confirm) {
            if (!confirm || paimon::isRuntimeShuttingDown()) return;
            auto popup = self.lock();
            if (!popup || !popup->getParent()) return;
            auto const removed = historyStore().clear(keepPinned);
            popup->rebuildRows();
            PaimonNotify::show(
                fmt::format(fmt::runtime(tx("Historial limpiado ({} entradas).", "History cleared ({} entries).")), removed),
                NotificationIcon::Info);
        });
}

void GifHistoryPopup::onToggleRestoreOptions(bool enabled) {
    historyStore().setRestoreOptions(enabled);
}

} // namespace paimon::gifimport
