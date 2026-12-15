#include "ModDetailPopup.hpp"
#include "ModSettingsPopup.hpp"
#include "../../forge/PaiForgeLayer.hpp"
#include "../../kernel/PaiAst.hpp"
#include "../../kernel/PaimonKernel.hpp"

#include "../../../../core/ModAuthFlow.hpp"
#include "../../../../ui/PaimonUI.hpp"
#include "../../../../utils/DynamicPopupRegistry.hpp"
#include "../../../../utils/HttpClient.hpp"
#include "../../../../utils/ImageLoadHelper.hpp"
#include "../../../../utils/Localization.hpp"
#include "../../../../utils/PaimonNotification.hpp"
#include "../../../../utils/WebPDecoder.hpp"

#include <Geode/binding/GJAccountManager.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/ui/TextInput.hpp>

using namespace geode::prelude;

namespace paimon::mods {

namespace {
using paimon::loc::tx;
} // namespace

ModDetailPopup* ModDetailPopup::create(std::string const& modId, std::function<void()> onChanged) {
    auto ret = new ModDetailPopup();
    if (ret && ret->init(modId, std::move(onChanged))) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool ModDetailPopup::init(std::string const& modId, std::function<void()> onChanged) {
    if (!PaimonPopup::init(450.f, 294.f)) return false;
    m_modId = modId;
    m_onChanged = std::move(onChanged);
    paimon::markDynamicPopup(this);
    addCorners();
    setTitle("Paimon Mod", "goldFont.fnt", 0.56f);

    auto* bg = paimon::ui::makeInset({422.f, 212.f}, 95);
    bg->setPosition({14.f, 44.f});
    m_mainLayer->addChild(bg, 1);

    m_scroll = ScrollLayer::create({416.f, 206.f});
    m_scroll->setAnchorPoint({0.f, 0.f});
    m_scroll->setPosition({17.f, 47.f});
    m_scroll->setStealingTouches(true);
    m_mainLayer->addChild(m_scroll, 2);

    m_statusLbl = paimon::ui::makeLabel(tx("Cargando detalle...", "Loading details..."), 360.f, 0.36f, paimon::ui::palette::muted);
    m_statusLbl->setPosition({225.f, 150.f});
    m_mainLayer->addChild(m_statusLbl, 4);

    // Bottom comment input bar
    m_commentInput = TextInput::create(310.f, tx("Escribe un comentario o resena...", "Write a comment or review..."), "chatFont.fnt");
    m_commentInput->setScale(0.84f);
    m_commentInput->setPosition({155.f, 22.f});
    m_mainLayer->addChild(m_commentInput, 4);

    auto* menu = paimon::ui::makeZeroMenu();
    m_mainLayer->addChild(menu, 5);
    auto* sendBtn = paimon::ui::makeButton(tx("Comentar", "Comment"), [this] { onSubmitComment(); },
        paimon::ui::Btn::Cyan, 88.f, 0.48f);
    sendBtn->setPosition({340.f, 22.f});
    menu->addChild(sendBtn);

    auto* rateBtn = paimon::ui::makeButton(tx("Votar", "Rate"), [this] { onSubmitRating(); },
        paimon::ui::Btn::Green, 52.f, 0.48f);
    rateBtn->setPosition({412.f, 22.f});
    menu->addChild(rateBtn);

    fetch();
    return true;
}

void ModDetailPopup::fetch(bool forceRefresh) {
    WeakRef<ModDetailPopup> self = this;
    PaimonModsClient::get().getDetail(m_modId, [self](StoreDetailResult const& res) {
        auto p = self.lock();
        if (!p) return;
        p->m_detail = res;
        if (!res.ok) {
            if (p->m_statusLbl) {
                p->m_statusLbl->setVisible(true);
                p->m_statusLbl->setString(res.error.c_str());
            }
            return;
        }
        if (p->m_statusLbl) p->m_statusLbl->setVisible(false);
        if (res.mod.myStars >= 1 && res.mod.myStars <= 5) {
            p->m_selectedStars = res.mod.myStars;
        }
        p->setTitle(res.mod.title, "goldFont.fnt", 0.56f);
        bool firstLoad = !p->m_hasLoadedOnce;
        p->m_hasLoadedOnce = true;
        p->rebuildContent(firstLoad);
        p->requestImages();
    }, forceRefresh);
}

void ModDetailPopup::requestImages() {
    for (auto const& img : m_detail.mod.images) {
        if (!m_requestedImages.insert(img.url).second) continue;
        int slot = img.slot;
        WeakRef<ModDetailPopup> self = this;
        HttpClient::get().downloadFromUrlRaw(img.url, [self, slot](bool ok, std::vector<uint8_t> const& data, int, int) {
            if (!ok || data.empty() || data.size() > 4 * 1024 * 1024) return;
            auto bytes = std::make_shared<std::vector<uint8_t>>(data);
            geode::queueInMainThread([self, slot, bytes] {
                auto p = self.lock();
                if (!p || !p->getParent()) return;
                CCTexture2D* tex = nullptr;
                if (WebPDecoder::isWebP(bytes->data(), bytes->size())) {
                    auto decoded = WebPDecoder::decode(bytes->data(), bytes->size(), 1, 2048);
                    if (!decoded.frames.empty() && decoded.width > 0 && decoded.height > 0) {
                        auto img = ImageLoadHelper::createFromRGBA(decoded.frames[0].pixels.data(), decoded.width, decoded.height, false);
                        tex = img.texture;
                    }
                } else {
                    auto img = ImageLoadHelper::loadWithSTBFromMemory(bytes->data(), bytes->size(), false);
                    tex = img.texture;
                }
                if (!tex) return;
                p->m_imageTex[slot] = tex;
                tex->release(); // the Ref keeps it
                p->rebuildContent(false);
            });
        });
    }
}

namespace {
class PmodImagePopup final : public PaimonPopup {
public:
    static PmodImagePopup* create(CCTexture2D* tex) {
        auto ret = new PmodImagePopup();
        if (ret && ret->init(tex)) {
            ret->autorelease();
            return ret;
        }
        CC_SAFE_DELETE(ret);
        return nullptr;
    }
private:
    bool init(CCTexture2D* tex) {
        if (!PaimonPopup::init(470.f, 290.f)) return false;
        paimon::markDynamicPopup(this);
        auto* spr = CCSprite::createWithTexture(tex);
        auto sz = spr->getContentSize();
        spr->setScale(std::min(440.f / std::max(1.f, sz.width), 250.f / std::max(1.f, sz.height)));
        spr->setPosition({235.f, 150.f});
        m_mainLayer->addChild(spr);
        return true;
    }
};
} // namespace

void ModDetailPopup::showImage(int slot) {
    auto it = m_imageTex.find(slot);
    if (it == m_imageTex.end() || !it->second) return;
    if (auto* pop = PmodImagePopup::create(it->second)) pop->show();
}

void ModDetailPopup::updateStarVisuals() {
    for (int i = 0; i < static_cast<int>(m_starBtns.size()); ++i) {
        paimon::ui::setButtonSkin(m_starBtns[i], (i + 1 <= m_selectedStars) ? paimon::ui::Btn::Green : paimon::ui::Btn::Gray);
    }
}

void ModDetailPopup::rebuildContent(bool resetScroll) {
    auto* content = m_scroll->m_contentLayer;
    float prevMinY = std::min(0.f, m_scroll->getContentSize().height - content->getContentSize().height);
    float savedFromTop = std::max(0.f, content->getPositionY() - prevMinY);
    content->removeAllChildren();
    m_starBtns.clear();

    auto const& m = m_detail.mod;
    float const W = 416.f;
    float const modRowH = m_detail.viewer.canModerate ? 30.f : 0.f;
    float const reviewsH = static_cast<float>(m_detail.reviews.size()) * 28.f + (m_detail.reviews.empty() ? 0.f : 20.f);
    float const commentsH = std::max(34.f, static_cast<float>(m_detail.comments.size()) * 42.f + 22.f);
    float const galleryH = (m.images.empty() ? 0.f : 92.f) + (m.tags.empty() ? 0.f : 15.f);
    float totalH = std::max(206.f, 168.f + modRowH + reviewsH + commentsH + galleryH);
    content->setContentSize({W, totalH});

    auto* menu = paimon::ui::makeZeroMenu();
    menu->setContentSize({W, totalH});
    content->addChild(menu, 5);
    float y = totalH - 12.f;

    // Header meta
    std::string meta = fmt::format(
        fmt::runtime(tx("por {} | v{} | {} | {} descargas | {:.1f}★ ({})",
                        "by {} | v{} | {} | {} downloads | {:.1f}★ ({})")),
        m.username, m.version, m.category, m.downloads, m.ratingAvg, m.ratingCount);
    auto* metaLbl = paimon::ui::makeLabel(meta.c_str(), W - 16.f, 0.30f, paimon::ui::palette::muted);
    metaLbl->setAnchorPoint({0.f, 0.5f});
    metaLbl->setPosition({8.f, y});
    content->addChild(metaLbl);
    y -= 15.f;

    std::string permsStr;
    for (size_t i = 0; i < m.permissions.size(); ++i) {
        if (i > 0) permsStr += ", ";
        permsStr += m.permissions[i];
    }
    if (permsStr.empty()) permsStr = tx("ninguno", "none");
    std::string safety = fmt::format(
        fmt::runtime(tx("{} | Estado: {} | Permisos: {}", "{} | Status: {} | Permissions: {}")),
        m.isFairPlay ? "[Fair Play]" : "[Safe Mode Sandbox]", m.status, permsStr);
    auto* safeLbl = paimon::ui::makeLabel(safety.c_str(), W - 16.f, 0.28f,
        m.isFairPlay ? paimon::ui::palette::success : paimon::ui::palette::warning);
    safeLbl->setAnchorPoint({0.f, 0.5f});
    safeLbl->setPosition({8.f, y});
    content->addChild(safeLbl);
    y -= 18.f;

    // Action row
    bool isInstalled = PaimonKernel::get().findByStoreId(m.id) != nullptr;
    auto* tryBtn = paimon::ui::makeButton(tx("Probar", "Test"), [this] { onTryHot(); }, paimon::ui::Btn::Cyan, 68.f, 0.45f);
    auto* instBtn = paimon::ui::makeButton(isInstalled ? tx("Recargar", "Reload") : tx("Instalar", "Install"), [this] { onInstallHot(); },
        paimon::ui::Btn::Green, 78.f, 0.45f);
    auto* remixBtn = paimon::ui::makeButton(m.allowRemix ? tx("Bloques/Remix", "Blocks/Remix") : tx("Ver Bloques", "View Blocks"),
        [this] { onInspectOrRemix(); }, paimon::ui::Btn::Blue, 108.f, 0.45f);
    auto* codeBtn = paimon::ui::makeButton("PaiLang", [this] { onViewPaiLang(); }, paimon::ui::Btn::Gray, 68.f, 0.45f);
    tryBtn->setPosition({42.f, y - 6.f});
    instBtn->setPosition({120.f, y - 6.f});
    remixBtn->setPosition({220.f, y - 6.f});
    codeBtn->setPosition({316.f, y - 6.f});
    menu->addChild(tryBtn);
    menu->addChild(instBtn);
    menu->addChild(remixBtn);
    menu->addChild(codeBtn);
    y -= 28.f;

    // Moderator controls
    if (m_detail.viewer.canModerate) {
        auto* appBtn = paimon::ui::makeButton(tx("Aprobar", "Approve"), [this] { onModerate("approved"); }, paimon::ui::Btn::Green, 72.f, 0.42f);
        auto* featBtn = paimon::ui::makeButton(tx("Destacar", "Feature"), [this] { onModerate("featured"); }, paimon::ui::Btn::Cyan, 76.f, 0.42f);
        auto* rejBtn = paimon::ui::makeButton(tx("Rechazar", "Reject"), [this] { onModerate("rejected"); }, paimon::ui::Btn::Red, 76.f, 0.42f);
        auto* quarBtn = paimon::ui::makeButton(tx("Cuarentena", "Quarantine"), [this] { onModerate("quarantined"); }, paimon::ui::Btn::Pink, 86.f, 0.42f);
        appBtn->setPosition({46.f, y - 4.f});
        featBtn->setPosition({126.f, y - 4.f});
        rejBtn->setPosition({208.f, y - 4.f});
        quarBtn->setPosition({296.f, y - 4.f});
        menu->addChild(appBtn);
        menu->addChild(featBtn);
        menu->addChild(rejBtn);
        menu->addChild(quarBtn);
        y -= 28.f;
    }

    // Cover + screenshots
    if (!m.images.empty()) {
        float gx = 8.f;
        for (int slot = 0; slot < 4; ++slot) {
            bool has = false;
            for (auto const& im : m.images) has = has || im.slot == slot;
            if (!has) continue;
            float bw = slot == 0 ? 150.f : 80.f;
            float bh = slot == 0 ? 84.f : 45.f;
            auto* node = CCNode::create();
            node->setContentSize({bw, bh});
            auto* bg = paimon::ui::makeInset({bw, bh}, 150, {14, 16, 28});
            node->addChild(bg);
            if (auto it = m_imageTex.find(slot); it != m_imageTex.end() && it->second) {
                auto* spr = CCSprite::createWithTexture(it->second);
                auto sz = spr->getContentSize();
                spr->setScale(std::min((bw - 4.f) / std::max(1.f, sz.width), (bh - 4.f) / std::max(1.f, sz.height)));
                spr->setPosition({bw * 0.5f, bh * 0.5f});
                node->addChild(spr);
            } else {
                auto* l = paimon::ui::makeLabel("...", bw - 6.f, 0.3f, paimon::ui::palette::dim);
                l->setPosition({bw * 0.5f, bh * 0.5f});
                node->addChild(l);
            }
            auto* item = CCMenuItemExt::createSpriteExtra(node, [this, slot](CCMenuItemSpriteExtra*) { showImage(slot); });
            item->setPosition({gx + bw * 0.5f, y - 2.f - 42.f + (slot == 0 ? 0.f : 19.5f)});
            menu->addChild(item);
            gx += bw + 6.f;
        }
        y -= 92.f;
    }
    if (!m.tags.empty()) {
        std::string tags = tx("Etiquetas: ", "Tags: ");
        for (size_t i = 0; i < m.tags.size(); ++i) tags += (i ? ", " : "") + m.tags[i];
        auto* tagLbl = paimon::ui::makeLabel(tags.c_str(), W - 16.f, 0.27f, paimon::ui::palette::info);
        tagLbl->setAnchorPoint({0.f, 0.5f});
        tagLbl->setPosition({8.f, y - 4.f});
        content->addChild(tagLbl);
        y -= 15.f;
    }

    // Description
    std::string desc = m.description.empty() ? m.tagline : m.description;
    if (!m.remixOfAuthor.empty()) {
        desc = std::string(tx("Remix de @", "Remix by @")) + m.remixOfAuthor + " — " + desc;
    }
    if (desc.empty()) desc = tx("Sin descripcion.", "No description.");
    auto* descLbl = paimon::ui::makeLabel(desc.c_str(), W - 18.f, 0.31f, paimon::ui::palette::text);
    descLbl->setAnchorPoint({0.f, 0.5f});
    descLbl->setPosition({8.f, y - 6.f});
    content->addChild(descLbl);
    y -= 24.f;

    // Interactive 1..5 stars picker
    auto* starPrompt = paimon::ui::makeLabel(tx("Tu calificacion:", "Your rating:"), 100.f, 0.30f, paimon::ui::palette::gold);
    starPrompt->setAnchorPoint({0.f, 0.5f});
    starPrompt->setPosition({8.f, y - 6.f});
    content->addChild(starPrompt);
    for (int s = 1; s <= 5; ++s) {
        auto* sb = paimon::ui::makeButton(fmt::format("{}*", s).c_str(), [this, s] {
            m_selectedStars = s;
            updateStarVisuals();
        }, paimon::ui::Btn::Gray, 30.f, 0.42f);
        sb->setPosition({118.f + static_cast<float>(s - 1) * 34.f, y - 6.f});
        menu->addChild(sb);
        m_starBtns.push_back(sb);
    }
    updateStarVisuals();
    y -= 28.f;

    // Reviews section
    if (!m_detail.reviews.empty()) {
        auto* rvHdr = paimon::ui::makeLabel(tx("Resenas:", "Reviews:"), W - 16.f, 0.32f, paimon::ui::palette::gold);
        rvHdr->setAnchorPoint({0.f, 0.5f});
        rvHdr->setPosition({8.f, y});
        content->addChild(rvHdr);
        y -= 16.f;
        for (auto const& rv : m_detail.reviews) {
            std::string line = fmt::format("{} [{}*] {}{}",
                rv.username, rv.stars, rv.verifiedRun ? tx("[Instalado] ", "[Installed] ") : "",
                rv.reviewText.empty() ? tx("(sin texto)", "(no text)") : rv.reviewText);
            auto* l = paimon::ui::makeLabel(line.c_str(), W - 20.f, 0.28f, paimon::ui::palette::muted);
            l->setAnchorPoint({0.f, 0.5f});
            l->setPosition({10.f, y});
            content->addChild(l);
            y -= 16.f;
        }
        y -= 6.f;
    }

    // Comments section
    auto* cmHdr = paimon::ui::makeLabel(
        fmt::format(fmt::runtime(tx("Comentarios ({}):", "Comments ({}):")), m_detail.comments.size()).c_str(),
        W - 16.f, 0.32f, paimon::ui::palette::info);
    cmHdr->setAnchorPoint({0.f, 0.5f});
    cmHdr->setPosition({8.f, y});
    content->addChild(cmHdr);
    y -= 18.f;

    if (m_detail.comments.empty()) {
        auto* emptyLbl = paimon::ui::makeLabel(tx("Se el primero en comentar este mod!", "Be the first to comment on this mod!"),
            W - 20.f, 0.30f, paimon::ui::palette::dim);
        emptyLbl->setAnchorPoint({0.f, 0.5f});
        emptyLbl->setPosition({10.f, y});
        content->addChild(emptyLbl);
    } else {
        for (auto const& c : m_detail.comments) {
            auto* cBg = paimon::ui::makeInset({W - 14.f, 36.f}, 70);
            cBg->setPosition({7.f, y - 30.f});
            content->addChild(cBg, 1);

            std::string head = c.username;
            if (c.isCreator) head += tx(" [Autor]", " [Author]");
            if (c.verifiedRun) head += tx(" [Instalado]", " [Installed]");
            if (c.isPinned) head += tx(" [Fijado]", " [Pinned]");
            auto* hLbl = paimon::ui::makeLabel(head.c_str(), W - 120.f, 0.28f,
                c.isCreator ? paimon::ui::palette::gold : paimon::ui::palette::info);
            hLbl->setAnchorPoint({0.f, 0.5f});
            hLbl->setPosition({13.f, y - 8.f});
            content->addChild(hLbl, 2);

            auto* bodyLbl = paimon::ui::makeLabel(c.content.c_str(), W - 110.f, 0.29f, paimon::ui::palette::text);
            bodyLbl->setAnchorPoint({0.f, 0.5f});
            bodyLbl->setPosition({13.f, y - 22.f});
            content->addChild(bodyLbl, 2);

            std::string cid = c.id;
            int nextLike = (c.myVote == 1) ? 0 : 1;
            auto* likeBtn = paimon::ui::makeButton(
                fmt::format("+{}", c.likes).c_str(),
                [this, cid, nextLike] {
                    WeakRef<ModDetailPopup> self = this;
                    PaimonModsClient::get().voteComment(cid, nextLike, [self](StoreOpResult const& r) {
                        if (auto p = self.lock()) {
                            if (r.ok) p->fetch(true);
                            else PaimonNotify::show(r.error, NotificationIcon::Warning);
                        }
                    });
                },
                c.myVote == 1 ? paimon::ui::Btn::Green : paimon::ui::Btn::Gray, 38.f, 0.36f);
            likeBtn->setPosition({W - 36.f, y - 16.f});
            menu->addChild(likeBtn);

            y -= 41.f;
        }
    }

    if (resetScroll) {
        m_scroll->moveToTop();
    } else {
        float newMinY = std::min(0.f, 206.f - totalH);
        content->setPositionY(std::clamp(newMinY + savedFromTop, newMinY, 0.f));
    }
}

void ModDetailPopup::onTryHot() {
    if (m_detail.mod.bundleJson.empty()) {
        PaimonNotify::show(tx("Bundle no disponible.", "Bundle unavailable."), NotificationIcon::Warning);
        return;
    }
    auto res = PaimonKernel::get().tryEphemeral(m_detail.mod.bundleJson, m_detail.mod.id);
    if (!res.ok) {
        PaimonNotify::show(res.error, NotificationIcon::Error);
        return;
    }
    PaimonModsClient::get().pingInstall(m_detail.mod.id);
    PaimonNotify::show(tx("Mod ejecutandose en modo Prueba en caliente!", "Mod running in hot Test mode!"), NotificationIcon::Success);
}

void ModDetailPopup::onInstallHot() {
    if (m_detail.mod.bundleJson.empty()) {
        PaimonNotify::show(tx("Bundle no disponible.", "Bundle unavailable."), NotificationIcon::Warning);
        return;
    }
    auto res = PaimonKernel::get().installFromJson(m_detail.mod.bundleJson, true, m_detail.mod.id);
    if (!res.ok) {
        PaimonNotify::show(res.error, NotificationIcon::Error);
        return;
    }
    PaimonModsClient::get().pingInstall(m_detail.mod.id);
    PaimonNotify::show(tx("Mod instalado y activado en caliente!", "Mod installed and hot-activated!"), NotificationIcon::Success);
    Ref<ModDetailPopup> self = this;
    geode::queueInMainThread([self] {
        if (self && self->getParent()) self->rebuildContent(false);
    });
    if (m_onChanged) m_onChanged();
}

void ModDetailPopup::onInspectOrRemix() {
    auto parsed = parsePmodJson(m_detail.mod.bundleJson);
    if (!parsed.ok) {
        PaimonNotify::show(std::string(tx("No se pudo abrir el AST: ", "Could not open AST: ")) + parsed.error, NotificationIcon::Error);
        return;
    }
    auto doc = parsed.doc;
    if (m_detail.mod.allowRemix) {
        doc.manifest.remixOfId = m_detail.mod.id;
        doc.manifest.remixOfAuthor = m_detail.mod.username;
        doc.manifest.name = doc.manifest.name + " (Remix)";
        if (auto* acc = GJAccountManager::sharedState()) {
            doc.manifest.author = acc->m_username;
            doc.manifest.accountId = acc->m_accountID;
        }
        doc.manifest.id = sanitizeModId(doc.manifest.author + "." + doc.manifest.name);
    }
    auto cb = m_onChanged;
    this->onClose(nullptr);
    PaiForgeLayer::open(std::move(doc), cb);
}

void ModDetailPopup::onViewPaiLang() {
    auto parsed = parsePmodJson(m_detail.mod.bundleJson);
    if (!parsed.ok) return;
    if (auto* pop = PaiLangPopup::create(m_detail.mod.title, formatPaiLang(parsed.doc, paimon::loc::isSpanish()))) {
        pop->show();
    }
}

void ModDetailPopup::onSubmitRating() {
    if (!paimon::modauth::isAuthenticated()) {
        PaimonNotify::show(tx("Verifica tu cuenta de GD para calificar.", "Verify your GD account to rate."), NotificationIcon::Warning);
        paimon::modauth::showPanel();
        return;
    }
    std::string text = m_commentInput ? m_commentInput->getString() : "";
    WeakRef<ModDetailPopup> self = this;
    PaimonModsClient::get().rateMod(m_modId, m_selectedStars, text, [self](StoreOpResult const& r) {
        auto p = self.lock();
        if (!p) return;
        if (!r.ok) {
            PaimonNotify::show(r.error, NotificationIcon::Warning);
            return;
        }
        if (p->m_commentInput) p->m_commentInput->setString("");
        PaimonNotify::show(tx("Calificacion guardada!", "Rating saved!"), NotificationIcon::Success);
        p->fetch(true);
        if (p->m_onChanged) p->m_onChanged();
    });
}

void ModDetailPopup::onSubmitComment() {
    if (!paimon::modauth::isAuthenticated()) {
        PaimonNotify::show(tx("Verifica tu cuenta de GD para comentar.", "Verify your GD account to comment."), NotificationIcon::Warning);
        paimon::modauth::showPanel();
        return;
    }
    std::string text = m_commentInput ? m_commentInput->getString() : "";
    if (text.empty()) {
        PaimonNotify::show(tx("Escribe un comentario primero.", "Write a comment first."), NotificationIcon::Warning);
        return;
    }
    WeakRef<ModDetailPopup> self = this;
    PaimonModsClient::get().postComment(m_modId, text, "", [self](StoreOpResult const& r) {
        auto p = self.lock();
        if (!p) return;
        if (!r.ok) {
            PaimonNotify::show(r.error, NotificationIcon::Warning);
            return;
        }
        if (p->m_commentInput) p->m_commentInput->setString("");
        PaimonNotify::show(tx("Comentario publicado!", "Comment posted!"), NotificationIcon::Success);
        p->fetch(true);
        if (p->m_onChanged) p->m_onChanged();
    });
}

void ModDetailPopup::onModerate(std::string const& status) {
    std::string reason = m_commentInput ? m_commentInput->getString() : "";
    WeakRef<ModDetailPopup> self = this;
    PaimonModsClient::get().reviewMod(m_modId, status, reason, [self, status](StoreOpResult const& r) {
        auto p = self.lock();
        if (!p) return;
        if (!r.ok) {
            PaimonNotify::show(r.error, NotificationIcon::Error);
            return;
        }
        PaimonNotify::show(std::string(tx("Estado actualizado a: ", "Status updated to: ")) + status, NotificationIcon::Success);
        p->fetch(true);
        if (p->m_onChanged) p->m_onChanged();
    });
}

} // namespace paimon::mods
