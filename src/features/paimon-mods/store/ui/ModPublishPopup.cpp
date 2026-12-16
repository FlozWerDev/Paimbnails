#include "ModPublishPopup.hpp"
#include "../PaimonModsClient.hpp"
#include "../../kernel/PaiCompiler.hpp"
#include "../../kernel/PaimonKernel.hpp"

#include "../../../../core/ModAuthFlow.hpp"
#include "../../../../ui/PaimonUI.hpp"
#include "../../../../utils/DynamicPopupRegistry.hpp"
#include "../../../../utils/FileDialog.hpp"
#include "../../../../utils/ImageConverter.hpp"
#include "../../../../utils/ImageLoadHelper.hpp"
#include "../../../../utils/Localization.hpp"
#include "../../../../utils/PaimonNotification.hpp"
#include "../../../../utils/ThreadTracker.hpp"
#include "../../../../utils/SafeNodeHandle.hpp"
#include "../../../../core/RuntimeLifecycle.hpp"

#include <Geode/ui/TextInput.hpp>
#include <algorithm>
#include <memory>

using namespace geode::prelude;

namespace paimon::mods {

namespace {

constexpr size_t kMaxUploadBytes = 860 * 1024;

std::vector<std::string> const& suggestedTags(bool es) {
    static std::vector<std::string> const esTags = {
        "hud", "efectos", "menu", "audio", "blur", "miniaturas", "mascota", "gameplay", "humor", "util", "assets", "tema",
    };
    static std::vector<std::string> const enTags = {
        "hud", "fx", "menu", "audio", "blur", "thumbnails", "pet", "gameplay", "humor", "utility", "assets", "theme",
    };
    return es ? esTags : enTags;
}

std::vector<std::string> splitTags(std::string const& raw) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos <= raw.size() && out.size() < 8) {
        size_t next = raw.find(',', pos);
        std::string t = raw.substr(pos, next == std::string::npos ? std::string::npos : next - pos);
        auto b = t.find_first_not_of(' ');
        auto e = t.find_last_not_of(' ');
        if (b != std::string::npos) {
            t = t.substr(b, e - b + 1);
            for (auto& c : t) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (t.size() > 24) t.resize(24);
            if (std::find(out.begin(), out.end(), t) == out.end()) out.push_back(t);
        }
        if (next == std::string::npos) break;
        pos = next + 1;
    }
    return out;
}

std::string joinTags(std::vector<std::string> const& tags) {
    std::string out;
    for (auto const& t : tags) out += (out.empty() ? "" : ", ") + t;
    return out;
}

struct QueuedImage {
    int slot = 0;
    std::vector<uint8_t> bytes;
    std::string mime;
};

// Uploads the queued images one by one; independent of the popup lifetime.
void uploadQueue(std::string modId, std::shared_ptr<std::vector<QueuedImage>> queue,
                 size_t index, int failures, std::function<void(int)> done) {
    if (index >= queue->size()) {
        if (done) done(failures);
        return;
    }
    auto const& item = (*queue)[index];
    PaimonModsClient::get().uploadModImage(modId, item.slot, item.bytes, item.mime,
        [modId, queue, index, failures, done](StoreOpResult const& r) {
            uploadQueue(modId, queue, index + 1, failures + (r.ok ? 0 : 1), done);
        });
}

} // namespace

ModPublishPopup* ModPublishPopup::create(PmodDocument doc, std::function<void()> onPublished) {
    auto ret = new ModPublishPopup();
    if (ret && ret->init(std::move(doc), std::move(onPublished))) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool ModPublishPopup::init(PmodDocument doc, std::function<void()> onPublished) {
    if (!PaimonPopup::init(460.f, 296.f)) return false;
    m_doc = std::move(doc);
    m_onPublished = std::move(onPublished);
    m_es = Localization::get().getLanguage() == Localization::Language::SPANISH;
    m_category = m_doc.manifest.category.empty() ? "visual" : m_doc.manifest.category;
    m_allowRemix = m_doc.manifest.allowRemix;
    paimon::markDynamicPopup(this);
    addCorners();
    setTitle(m_es ? "Publicar en Paimon Mods" : "Publish to Paimon Mods", "goldFont.fnt", 0.56f);

    auto compiled = compilePmod(m_doc);
    std::string badge = compiled.ok
        ? (compiled.program.isFairPlay
            ? (m_es ? "Validado: Fair Play (seguro). Ira a la cola de revision." : "Validated: Fair Play (safe). It goes to the review queue.")
            : (m_es ? "Validado: Sandbox (Safe Mode). Ira a la cola de revision." : "Validated: Sandbox (Safe Mode). It goes to the review queue."))
        : ((m_es ? "Error en bloques: " : "Block error: ") + compiled.error);
    auto* infoLbl = paimon::ui::makeLabel(badge.c_str(), 430.f, 0.28f,
        compiled.ok ? (compiled.program.isFairPlay ? paimon::ui::palette::success : paimon::ui::palette::warning)
                    : paimon::ui::palette::danger);
    infoLbl->setPosition({230.f, 258.f});
    m_mainLayer->addChild(infoLbl);

    auto addField = [&](char const* label, std::string const& initial, float y, size_t maxLen) {
        auto* l = paimon::ui::makeLabel(label, 70.f, 0.28f, paimon::ui::palette::muted);
        l->setAnchorPoint({0.f, 0.5f});
        l->setPosition({16.f, y});
        m_mainLayer->addChild(l);
        auto* inp = TextInput::create(200.f, label, "chatFont.fnt");
        if (!inp) return static_cast<TextInput*>(nullptr);
        inp->setString(initial);
        inp->setMaxCharCount(maxLen);
        inp->setScale(0.8f);
        inp->setPosition({170.f, y});
        m_mainLayer->addChild(inp, 3);
        return inp;
    };
    m_titleInput = addField(m_es ? "Nombre:" : "Name:", m_doc.manifest.name, 232.f, 64);
    m_taglineInput = addField(m_es ? "Resumen:" : "Tagline:", m_doc.manifest.tagline, 207.f, 120);
    m_descInput = addField(m_es ? "Descripcion:" : "Description:", m_doc.manifest.description, 182.f, 1600);
    m_changelogInput = addField(m_es ? "Notas:" : "Notes:", m_es ? "Lanzamiento inicial" : "Initial release", 157.f, 400);
    m_tagsInput = addField(m_es ? "Etiquetas:" : "Tags:", joinTags(m_doc.manifest.tags), 132.f, 200);
    if (m_tagsInput) {
        m_tagsInput->setCallback([this](std::string const&) {
            Ref<ModPublishPopup> self = this;
            queueInMainThread([self] { if (self->getParent()) self->rebuildTagChips(); });
        });
    }

    m_chipMenu = paimon::ui::makeZeroMenu();
    m_mainLayer->addChild(m_chipMenu, 5);
    rebuildTagChips();

    auto* menu = paimon::ui::makeZeroMenu();
    m_mainLayer->addChild(menu, 5);

    auto* remixTog = paimon::ui::makeToggle(m_allowRemix, [this](bool v) { m_allowRemix = v; }, 0.55f);
    remixTog->setPosition({24.f, 66.f});
    menu->addChild(remixTog);
    auto* remixLbl = paimon::ui::makeLabel(m_es ? "Permitir remix (otros pueden abrir tus bloques)" : "Allow remix (others can open your blocks)",
        200.f, 0.26f, paimon::ui::palette::text);
    remixLbl->setAnchorPoint({0.f, 0.5f});
    remixLbl->setPosition({36.f, 66.f});
    m_mainLayer->addChild(remixLbl);

    rebuildCategory();

    // Image slots (right column)
    auto* slotsTitle = paimon::ui::makeLabel(m_es ? "Portada y capturas" : "Cover and screenshots", 170.f, 0.3f, paimon::ui::palette::gold);
    slotsTitle->setPosition({370.f, 238.f});
    m_mainLayer->addChild(slotsTitle);
    m_slotMenu = paimon::ui::makeZeroMenu();
    m_mainLayer->addChild(m_slotMenu, 5);
    rebuildSlots();

    m_statusLabel = paimon::ui::makeLabel(m_es ? "Las imagenes se reducen a 1280 px y se envian en WebP." : "Images are resized to 1280 px and sent as WebP.",
        420.f, 0.24f, paimon::ui::palette::dim);
    m_statusLabel->setPosition({230.f, 47.f});
    m_mainLayer->addChild(m_statusLabel);

    auto* pubBtn = paimon::ui::makeButton(m_es ? "Enviar a revision" : "Send for review", [this] { onSubmit(); },
        paimon::ui::Btn::Green, 170.f, 0.56f);
    pubBtn->setPosition({230.f, 24.f});
    menu->addChild(pubBtn);
    return true;
}

std::vector<std::string> ModPublishPopup::currentTags() const {
    return m_tagsInput ? splitTags(m_tagsInput->getString()) : m_doc.manifest.tags;
}

void ModPublishPopup::rebuildTagChips() {
    m_chipMenu->removeAllChildren();
    auto tags = currentTags();
    float x = 18.f;
    float y = 110.f;
    for (auto const& t : suggestedTags(m_es)) {
        bool on = std::find(tags.begin(), tags.end(), t) != tags.end();
        auto* btn = paimon::ui::makeButton(t.c_str(), [this, t] {
            auto cur = currentTags();
            auto it = std::find(cur.begin(), cur.end(), t);
            if (it != cur.end()) cur.erase(it);
            else if (cur.size() < 8) cur.push_back(t);
            if (m_tagsInput) m_tagsInput->setString(joinTags(cur));
            Ref<ModPublishPopup> self = this;
            queueInMainThread([self] { if (self->getParent()) self->rebuildTagChips(); });
        }, on ? paimon::ui::Btn::Green : paimon::ui::Btn::Gray, 0.f, 0.26f);
        float w = btn->getScaledContentSize().width;
        if (x + w > 272.f) {
            x = 18.f;
            y -= 15.f;
        }
        btn->setPosition({x + w * 0.5f, y});
        x += w + 3.f;
        m_chipMenu->addChild(btn);
    }
}

void ModPublishPopup::rebuildCategory() {
    if (auto* old = m_mainLayer->getChildByID("pmod-category-menu")) old->removeFromParent();
    auto* menu = paimon::ui::makeZeroMenu("pmod-category-menu");
    m_mainLayer->addChild(menu, 5);
    static std::vector<std::string> const kCats = {"visual", "hud", "audio", "qol", "menu", "sandbox", "fun", "pack"};
    auto* btn = paimon::ui::makeButton(fmt::format("{}: {}", m_es ? "Categoria" : "Category", m_category).c_str(), [this] {
        auto it = std::find(kCats.begin(), kCats.end(), m_category);
        size_t idx = it == kCats.end() ? 0 : (static_cast<size_t>(it - kCats.begin()) + 1) % kCats.size();
        m_category = kCats[idx];
        Ref<ModPublishPopup> self = this;
        queueInMainThread([self] { if (self->getParent()) self->rebuildCategory(); });
    }, paimon::ui::Btn::Cyan, 0.f, 0.34f);
    btn->setPosition({200.f, 66.f});
    menu->addChild(btn);
}

void ModPublishPopup::rebuildSlots() {
    m_slotMenu->removeAllChildren();
    if (auto* old = m_mainLayer->getChildByID("pmod-slot-art")) old->removeFromParent();
    auto* art = CCNode::create();
    art->setID("pmod-slot-art");
    m_mainLayer->addChild(art, 4);

    struct Box { float x, y, w, h; };
    Box boxes[4] = {{295.f, 140.f, 150.f, 84.f}, {295.f, 82.f, 48.f, 48.f}, {346.f, 82.f, 48.f, 48.f}, {397.f, 82.f, 48.f, 48.f}};
    for (int i = 0; i < 4; ++i) {
        auto const& b = boxes[i];
        auto& slot = m_images[static_cast<size_t>(i)];
        auto* node = CCNode::create();
        node->setContentSize({b.w, b.h});
        auto* bg = paimon::ui::makeInset({b.w, b.h}, 150, {14, 16, 28});
        node->addChild(bg);
        if (slot.preview) {
            auto* spr = CCSprite::createWithTexture(slot.preview);
            auto sz = spr->getContentSize();
            float scale = std::min((b.w - 4.f) / std::max(1.f, sz.width), (b.h - 4.f) / std::max(1.f, sz.height));
            spr->setScale(scale);
            spr->setPosition({b.w * 0.5f, b.h * 0.5f});
            node->addChild(spr);
        } else {
            auto* lbl = paimon::ui::makeLabel(i == 0 ? (m_es ? "+ Portada" : "+ Cover") : (m_es ? "+ Captura" : "+ Shot"),
                b.w - 6.f, i == 0 ? 0.32f : 0.22f, paimon::ui::palette::muted);
            lbl->setPosition({b.w * 0.5f, b.h * 0.5f});
            node->addChild(lbl);
        }
        auto* item = CCMenuItemExt::createSpriteExtra(node, [this, i](CCMenuItemSpriteExtra*) { pickImage(i); });
        item->setPosition({b.x + b.w * 0.5f, b.y + b.h * 0.5f});
        m_slotMenu->addChild(item);
        if (slot.preview) {
            auto* rm = paimon::ui::makeButton("x", [this, i] {
                m_images[static_cast<size_t>(i)] = ImageSlot{};
                Ref<ModPublishPopup> self = this;
                queueInMainThread([self] { if (self->getParent()) self->rebuildSlots(); });
            }, paimon::ui::Btn::Red, 0.f, 0.26f);
            rm->setPosition({b.x + b.w - 5.f, b.y + b.h - 5.f});
            m_slotMenu->addChild(rm);
        }
    }
}

void ModPublishPopup::pickImage(int slot) {
    if (m_submitting) return;
    paimon::SafeNodeHandle<ModPublishPopup> self(this);
    pt::pickImage([self, slot](Result<std::optional<std::filesystem::path>> res) {
        auto popup = self.lock();
        if (!popup || !popup->getParent() || res.isErr() || !res.unwrap().has_value()) return;
        auto path = *res.unwrap();
        bool const es = popup->m_es;
        if (!paimon::ThreadTracker::get().spawn(
            [self, path, slot, es]() mutable {
                auto fail = [self, es](std::string const& message) {
                    if (paimon::isRuntimeShuttingDown()) return;
                    Loader::get()->queueInMainThread([self, es, message] {
                        if (paimon::isRuntimeShuttingDown()) return;
                        auto popup = self.lock();
                        if (!popup || !popup->getParent()) return;
                        PaimonNotify::show(es ? message : message, NotificationIcon::Error);
                    });
                };
                auto bytes = paimon::file::readBytes(paimon::assets::pathFromUtf8(path), 12ull * 1024ull * 1024ull);
                if (bytes.empty()) { fail(es ? "No se pudo abrir la imagen." : "Could not open the image."); return; }
                int iw = 0, ih = 0;
                auto px = ImageLoadHelper::decodeRGBAFromMemory(bytes.data(), bytes.size(), iw, ih);
                if (!px || iw <= 0 || ih <= 0) {
                    fail(es ? "No se pudo abrir la imagen." : "Could not open the image.");
                    return;
                }
                auto rgba = std::shared_ptr<uint8_t>(px.release(), &stbi_image_free);
                std::vector<uint8_t> encoded;
                std::string mime;
                int w = 0;
                int h = 0;
                bool anyEncoded = false;

                auto tryCompress = [&](auto&& encodeFn, char const* targetMime,
                                       std::initializer_list<int> dims,
                                       std::initializer_list<float> quals) -> bool {
                    for (int maxDim : dims) {
                        auto ds = ImageLoadHelper::downsampleForCache(rgba.get(), iw, ih, maxDim);
                        if (ds.pixels.empty()) break;
                        for (float q : quals) {
                            std::vector<uint8_t> candidate;
                            if (!encodeFn(ds.pixels.data(), static_cast<uint32_t>(ds.width), static_cast<uint32_t>(ds.height), candidate, q)) {
                                return false;
                            }
                            if (!candidate.empty()) {
                                anyEncoded = true;
                                encoded = std::move(candidate);
                                mime = targetMime;
                                w = ds.width;
                                h = ds.height;
                                if (encoded.size() <= kMaxUploadBytes) return true;
                            }
                        }
                    }
                    return false;
                };

                bool ready = tryCompress(
                    [](uint8_t const* px, uint32_t dw, uint32_t dh, std::vector<uint8_t>& out, float q) {
                        return ImageConverter::rgbaToWebpBuffer(px, dw, dh, out, q);
                    },
                    "image/webp", {1280, 1024, 800, 640}, {82.f, 70.f, 58.f, 45.f});
                if (!ready) {
                    ready = tryCompress(
                        [](uint8_t const* px, uint32_t dw, uint32_t dh, std::vector<uint8_t>& out, float q) {
                            return ImageConverter::rgbaToJpegBuffer(px, dw, dh, out, static_cast<int>(q));
                        },
                        "image/jpeg", {1280, 1024, 800, 640}, {85.f, 72.f, 60.f, 48.f});
                }
                if (!ready) {
                    tryCompress(
                        [](uint8_t const* px, uint32_t dw, uint32_t dh, std::vector<uint8_t>& out, float) {
                            return ImageConverter::rgbaToPngBuffer(px, dw, dh, out);
                        },
                        "image/png", {1280, 1024, 800, 640}, {0.f});
                }

                if (!anyEncoded || encoded.empty()) {
                    fail(es ? "No se pudo comprimir la imagen." : "Could not compress the image.");
                    return;
                }
                if (encoded.size() > kMaxUploadBytes) {
                    fail(es ? "La imagen es demasiado grande incluso comprimida." : "The image is too large even when compressed.");
                    return;
                }
                if (paimon::isRuntimeShuttingDown()) return;
                Loader::get()->queueInMainThread(
                    [self, slot, es, rgba, iw, ih, encoded = std::move(encoded), mime = std::move(mime), w, h]() mutable {
                        if (paimon::isRuntimeShuttingDown()) return;
                        auto popup = self.lock();
                        if (!popup || !popup->getParent()) return;
                        auto loaded = ImageLoadHelper::createFromRGBA(rgba.get(), iw, ih, false);
                        Ref<CCTexture2D> tex;
                        if (loaded.success && loaded.texture) {
                            tex = loaded.texture;
                            loaded.texture->release();
                        }
                        auto& s = popup->m_images[static_cast<size_t>(slot)];
                        s.bytes = std::move(encoded);
                        s.mime = std::move(mime);
                        s.width = w;
                        s.height = h;
                        s.preview = tex;
                        popup->rebuildSlots();
                        if (popup->m_statusLabel) {
                            popup->m_statusLabel->setString(fmt::format("{} {}: {}x{}, {} KB", es ? "Imagen" : "Image",
                                slot == 0 ? (es ? "0 (portada)" : "0 (cover)") : std::to_string(slot),
                                w, h, (s.bytes.size() + 1023) / 1024).c_str());
                        }
                    });
            })) {
            PaimonNotify::show(popup->m_es ? "No se pudo iniciar la compresion." : "Could not start compression.", NotificationIcon::Error);
        }
    });
}

void ModPublishPopup::onSubmit() {
    if (m_submitting) return;
    if (!paimon::modauth::isAuthenticated()) {
        PaimonNotify::show(m_es ? "Verifica tu cuenta de GD en Mi Cuenta antes de publicar." : "Verify your GD account first.", NotificationIcon::Warning);
        paimon::modauth::showPanel();
        return;
    }

    m_doc.manifest.name = m_titleInput ? m_titleInput->getString() : m_doc.manifest.name;
    m_doc.manifest.tagline = m_taglineInput ? m_taglineInput->getString() : "";
    m_doc.manifest.description = m_descInput ? m_descInput->getString() : "";
    m_doc.manifest.allowRemix = m_allowRemix;
    m_doc.manifest.category = m_category;
    m_doc.manifest.tags = currentTags();
    if (m_doc.manifest.name.size() < 3) {
        PaimonNotify::show(m_es ? "El nombre necesita al menos 3 letras." : "The name needs at least 3 characters.", NotificationIcon::Warning);
        return;
    }

    auto compiled = compilePmod(m_doc);
    if (!compiled.ok) {
        PaimonNotify::show((m_es ? "Error en bloques: " : "Block error: ") + compiled.error, NotificationIcon::Error);
        return;
    }

    m_submitting = true;
    if (m_statusLabel) m_statusLabel->setString(m_es ? "Enviando..." : "Sending...");
    std::string bundleJson = serializePmodJson(m_doc, false);
    std::string changelog = m_changelogInput ? m_changelogInput->getString() : "Release";
    auto queue = std::make_shared<std::vector<QueuedImage>>();
    for (int i = 0; i < 4; ++i) {
        auto const& slotImg = m_images[static_cast<size_t>(i)];
        if (!slotImg.bytes.empty()) {
            queue->push_back({i, slotImg.bytes, slotImg.mime.empty() ? "image/webp" : slotImg.mime});
        }
    }
    bool es = m_es;
    auto onPublished = m_onPublished;
    std::string localModId = sanitizeModId(m_doc.manifest.id);
    std::string existingStoreId;
    if (auto const* existingEntry = PaimonKernel::get().findMod(localModId)) {
        existingStoreId = existingEntry->storeId;
    }

    WeakRef<ModPublishPopup> self = this;
    PaimonModsClient::get().publishMod(
        bundleJson, m_doc.manifest.name, m_doc.manifest.tagline, m_doc.manifest.description,
        m_category, changelog, m_allowRemix, m_doc.manifest.tags, existingStoreId,
        [self, queue, es, onPublished, localModId](StoreOpResult const& res) {
            if (!res.ok) {
                if (auto popup = self.lock()) {
                    popup->m_submitting = false;
                    if (popup->m_statusLabel) popup->m_statusLabel->setString(res.error.c_str());
                }
                PaimonNotify::show(res.error, NotificationIcon::Error);
                return;
            }
            if (!res.id.empty() && !localModId.empty()) {
                PaimonKernel::get().setStoreId(localModId, res.id);
            }
            bool wasUpdated = res.updated;
            std::string newStatus = res.status;
            auto finish = [self, es, onPublished, wasUpdated, newStatus](int failures) {
                if (failures > 0) {
                    PaimonNotify::show(fmt::format("{} ({} {})", es ? "Mod enviado, pero algunas imagenes fallaron" : "Mod sent, but some images failed",
                        failures, es ? "con error" : "failed"), NotificationIcon::Warning);
                } else if (wasUpdated && (newStatus == "approved" || newStatus == "featured")) {
                    PaimonNotify::show(es ? "Mod actualizado! Se conservaron votos, descargas y comentarios."
                                          : "Mod updated! Ratings, downloads and comments were preserved.", NotificationIcon::Success);
                } else if (wasUpdated) {
                    PaimonNotify::show(es ? "Actualizacion enviada a revision! Se conservan votos, descargas y comentarios."
                                          : "Update sent for review! Ratings, downloads and comments are preserved.", NotificationIcon::Success);
                } else {
                    PaimonNotify::show(es ? "Mod enviado a revision. Cuando lo aprueben saldra en la tienda!"
                                          : "Mod sent for review. It will show in the store once approved!", NotificationIcon::Success);
                }
                if (onPublished) onPublished();
                if (auto popup = self.lock()) popup->onClose(nullptr);
            };
            if (queue->empty() || res.id.empty()) {
                finish(0);
                return;
            }
            if (auto popup = self.lock(); popup && popup->m_statusLabel) {
                popup->m_statusLabel->setString(es ? "Subiendo imagenes..." : "Uploading images...");
            }
            uploadQueue(res.id, queue, 0, 0, finish);
        });
}

} // namespace paimon::mods
