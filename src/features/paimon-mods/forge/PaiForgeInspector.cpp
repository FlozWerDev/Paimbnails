// PaiForge: palette, inspector panel, console and top-bar actions.

#include "PaiForgeLayer.hpp"
#include "PaiForgeShared.hpp"
#include "PaiAssetPickerPopup.hpp"
#include "PaiCodePopup.hpp"
#include "PaiSceneVisualizer.hpp"

#include "../kernel/PaiCompiler.hpp"
#include "../kernel/PaimonKernel.hpp"
#include "../store/ui/ModPublishPopup.hpp"

#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/AtomicFileWrite.hpp"
#include "../../../utils/BoundedFileRead.hpp"
#include "../../../utils/FileDialog.hpp"
#include "../../../utils/FilesystemPath.hpp"
#include "../../../utils/PaimonNotification.hpp"

#include <Geode/utils/file.hpp>
#include <Geode/utils/web.hpp>
#include <algorithm>
#include <cctype>

using namespace geode::prelude;

namespace paimon::mods {

using namespace forge;
using namespace forge_ui;

namespace {

constexpr float kItemH = 16.f;
constexpr float kInspectorW = 158.f;

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

struct SpecialItem {
    int id;
    char const* es;
    char const* en;
    char const* descEs;
    char const* descEn;
};

SpecialItem const kSpecials[] = {
    {1, "Ajuste: deslizador", "Setting: slider", "Control con minimo, maximo y paso. Conectalo a un numero (escala, velocidad, opacidad...).",
        "Control with min, max and step. Wire it into a number (scale, speed, opacity...)."},
    {2, "Ajuste: numero", "Setting: number", "Numero libre dentro de un rango.", "Free number inside a range."},
    {3, "Ajuste: interruptor", "Setting: toggle", "Si / No. Ideal para activar o desactivar partes del mod.", "Yes / No. Great to turn parts of the mod on or off."},
    {4, "Ajuste: texto", "Setting: text", "Texto que el usuario puede escribir (mensajes, nombres...).", "Text the user can type (messages, names...)."},
    {5, "Ajuste: color", "Setting: color", "Color en formato #RRGGBB.", "Color in #RRGGBB format."},
    {6, "Ajuste: opciones", "Setting: choice", "Lista de opciones fijas para elegir.", "List of fixed options to choose from."},
    {7, "Nota", "Note", "Una nota en el lienzo para explicar tu mod. No se ejecuta.", "A note on the canvas to explain your mod. It never runs."},
};

} // namespace

// ─────────────────────────────── palette ───────────────────────────────

void PaiForgeLayer::rebuildChips() {
    m_chipMenu->removeAllChildren();
    auto const& cats = paletteCategories();
    std::vector<std::pair<int, std::string>> chips;
    for (size_t i = 0; i < cats.size(); ++i) chips.emplace_back(static_cast<int>(i), std::string(categoryName(cats[i], m_es)));
    chips.emplace_back(100, m_es ? "Ajustes" : "Settings");
    chips.emplace_back(101, m_es ? "Recientes" : "Recent");

    float const cols = 3.f;
    float const gap = 2.f;
    float const w = (m_paletteRect.size.width - 10.f - gap * (cols - 1.f)) / cols;
    float const h = 12.f;
    float top = m_paletteRect.getMaxY() - 25.f;
    for (size_t i = 0; i < chips.size(); ++i) {
        int id = chips[i].first;
        bool active = id == m_category && m_query.empty();
        ccColor3B c = id < 100 ? catColor(cats[static_cast<size_t>(id)]) : (id == 100 ? ccColor3B{255, 196, 72} : ccColor3B{170, 175, 190});
        auto* node = CCNode::create();
        node->setContentSize({w, h});
        auto* bg = makeGdFrame("GJ_button_04.png", {w, h}, active ? c : mix(c, {110, 120, 145}, 0.52f), active ? 255 : 225, 0.28f);
        node->addChild(bg, 0);
        if (active) {
            auto* sel = makeGdFrame("GJ_square07.png", {w, h}, {255, 255, 255}, 235, 0.28f);
            node->addChild(sel, 1);
        }
        auto* lbl = paimon::ui::makeLabel(chips[i].second.c_str(), w - 4.f, 0.22f, paimon::ui::palette::text);
        lbl->setPosition({w * 0.5f, h * 0.5f});
        node->addChild(lbl, 2);
        auto* item = CCMenuItemExt::createSpriteExtra(node, [this, id](CCMenuItemSpriteExtra*) {
            m_category = id;
            m_query.clear();
            if (m_search) m_search->setString("");
            m_paletteScroll = 0.f;
            Ref<PaiForgeLayer> self = this;
            queueInMainThread([self] {
                if (!self->getParent()) return;
                self->rebuildChips();
                self->rebuildPalette();
            });
        });
        float col = static_cast<float>(i % 3);
        float row = static_cast<float>(i / 3);
        item->setPosition({m_paletteRect.getMinX() + 5.f + w * 0.5f + col * (w + gap), top - row * (h + gap) - h * 0.5f});
        m_chipMenu->addChild(item);
    }
    float rows = std::ceil(static_cast<float>(chips.size()) / cols);
    float divY = top - rows * (h + gap) - 2.f;
    if (m_paletteDivider) {
        m_paletteDivider->setPosition({m_paletteRect.getMidX(), divY});
        m_paletteDivider->setScaleX((m_paletteRect.size.width - 12.f) / std::max(1.f, m_paletteDivider->getContentSize().width));
    }
    m_paletteListTop = divY - 4.f;
    if (m_paletteListBg) {
        float listH = std::max(16.f, m_paletteListTop - m_paletteRect.getMinY() - 4.f);
        m_paletteListBg->setPosition({m_paletteRect.getMinX() + 4.f, m_paletteRect.getMinY() + 4.f});
        m_paletteListBg->setContentSize({m_paletteRect.size.width - 8.f, listH});
    }
}

void PaiForgeLayer::rebuildPalette() {
    m_paletteItems.clear();
    auto const& cats = paletteCategories();
    auto q = lower(m_query);

    bool wantValue = m_pendingLink && m_pendingLink->type == PortType::Param;
    bool wantAction = m_pendingLink && (m_pendingLink->type == PortType::Next || m_pendingLink->type == PortType::Body || m_pendingLink->type == PortType::Else);
    bool wantConsumer = m_pendingLink && m_pendingLink->type == PortType::Out;
    bool wantPrev = m_pendingLink && m_pendingLink->type == PortType::In;

    auto accept = [&](BlockDef const& def) {
        if (wantValue) return isExpressionShape(def.shape);
        if (wantAction) return def.shape == BlockShape::Command || def.shape == BlockShape::CBlock;
        if (wantConsumer) return def.shape != BlockShape::Hat && !def.params.empty();
        if (wantPrev) return def.shape != BlockShape::Reporter && def.shape != BlockShape::Boolean;
        return true;
    };
    auto pushDef = [&](BlockDef const& def) {
        if (!accept(def)) return;
        PaletteItem item;
        item.def = &def;
        item.label = m_es ? def.labelEs : def.labelEn;
        item.desc = m_es ? def.descEs : def.descEn;
        item.color = catColor(def.category);
        m_paletteItems.push_back(std::move(item));
    };
    auto pushSpecial = [&](SpecialItem const& s) {
        if (wantAction || wantConsumer || wantPrev) return;
        if (wantValue && s.id == 7) return;
        PaletteItem item;
        item.special = s.id;
        item.label = m_es ? s.es : s.en;
        item.desc = m_es ? s.descEs : s.descEn;
        item.color = s.id == 7 ? ccColor3B{255, 226, 122} : ccColor3B{255, 196, 72};
        m_paletteItems.push_back(std::move(item));
    };

    if (!q.empty() || m_pendingLink) {
        for (auto const& def : getBlockCatalog()) {
            if (!q.empty()) {
                auto hay = lower(def.labelEs + " " + def.labelEn + " " + def.kind + " " + def.descEs);
                if (hay.find(q) == std::string::npos) continue;
            }
            pushDef(def);
        }
        for (auto const& s : kSpecials) {
            if (!q.empty() && lower(std::string(s.es) + " " + s.en).find(q) == std::string::npos) continue;
            pushSpecial(s);
        }
    } else if (m_category == 100) {
        for (auto const& s : kSpecials) pushSpecial(s);
    } else if (m_category == 101) {
        for (auto const& k : m_recent) if (auto const* d = findBlockDef(k)) pushDef(*d);
    } else if (m_category >= 0 && m_category < static_cast<int>(cats.size())) {
        for (auto const* def : getBlocksByCategory(cats[static_cast<size_t>(m_category)])) pushDef(*def);
    }

    m_paletteContent->removeAllChildren();
    float w = m_paletteRect.size.width - 8.f;
    for (size_t i = 0; i < m_paletteItems.size(); ++i) {
        auto const& item = m_paletteItems[i];
        float y = -static_cast<float>(i) * kItemH - kItemH * 0.5f;
        auto* bg = makeGdFrame("GJ_button_04.png", {w - 4.f, kItemH - 2.f}, mix(item.color, {85, 95, 125}, 0.58f), 240, 0.28f);
        bg->setPosition({2.f, y - (kItemH - 2.f) * 0.5f});
        m_paletteContent->addChild(bg, 0);
        auto* border = makeGdFrame("GJ_square07.png", {w - 4.f, kItemH - 2.f}, item.color, 125, 0.28f);
        border->setPosition({2.f, y - (kItemH - 2.f) * 0.5f});
        m_paletteContent->addChild(border, 1);
        char const* iconFrame = item.def ? shapeIconFrame(item.def->shape) : specialIconFrame(item.special);
        auto iconKind = item.def ? std::string_view(item.def->kind) : specialIconKind(item.special);
        if (auto* ic = makeKindIcon(iconKind, iconFrame, 9.f, item.color, 255)) {
            ic->setPosition({10.f, y});
            m_paletteContent->addChild(ic, 2);
        }
        auto* lbl = paimon::ui::makeLabel(item.label.c_str(), w - 26.f, 0.23f, paimon::ui::palette::text);
        lbl->setAnchorPoint({0.f, 0.5f});
        lbl->setPosition({19.f, y});
        m_paletteContent->addChild(lbl, 2);
    }
    if (m_paletteItems.empty()) {
        auto* lbl = paimon::ui::makeText(m_es ? "Nada por aqui. Prueba otra categoria o busqueda." : "Nothing here. Try another category or search.",
            w - 12.f, 0.32f, paimon::ui::palette::dim);
        lbl->setAnchorPoint({0.f, 1.f});
        lbl->setPosition({6.f, -4.f});
        m_paletteContent->addChild(lbl);
    }

    m_paletteStencil->clear();
    drawFilledRect(m_paletteStencil, CCRect(m_paletteRect.getMinX() + 6.f, m_paletteRect.getMinY() + 6.f,
        m_paletteRect.size.width - 12.f, std::max(8.f, m_paletteListTop - m_paletteRect.getMinY() - 10.f)), {1.f, 1.f, 1.f, 1.f});
    float maxScroll = std::max(0.f, static_cast<float>(m_paletteItems.size()) * kItemH - (m_paletteListTop - m_paletteRect.getMinY()) + 8.f);
    m_paletteScroll = std::clamp(m_paletteScroll, 0.f, maxScroll);
    m_paletteContent->setPosition({m_paletteRect.getMinX() + 4.f, m_paletteListTop + m_paletteScroll});
}

int PaiForgeLayer::hitPalette(CCPoint p) const {
    float local = (m_paletteListTop + m_paletteScroll) - p.y;
    if (local < 0.f) return -1;
    int idx = static_cast<int>(local / kItemH);
    return (idx >= 0 && idx < static_cast<int>(m_paletteItems.size())) ? idx : -1;
}

// ─────────────────────────────── inspector ───────────────────────────────

void PaiForgeLayer::rebuildInspector() {
    if (!m_inspectorNode) return;
    bool same = m_inspectorFor == m_selected;
    if (same && m_inspectorScroll && m_inspectorScroll->m_contentLayer) {
        auto* ic = m_inspectorScroll->m_contentLayer;
        float minY = std::min(0.f, m_inspectorScroll->getContentSize().height - ic->getContentSize().height);
        m_inspectorScrollFromTop = std::max(0.f, ic->getPositionY() - minY);
    } else {
        m_inspectorScrollFromTop = 0.f;
    }
    m_inspectorFor = m_selected;
    m_inspectorNode->removeAllChildren();
    m_inspectorScroll = nullptr;
    if (!m_inspectorOpen) return;

    auto nodeSz = m_inspectorNode->getContentSize();
    float const W = nodeSz.width > 0.f ? nodeSz.width : (kInspectorW - 8.f);
    float const viewH = nodeSz.height > 0.f ? nodeSz.height : (m_inspectorRect.size.height - 8.f);

    auto* inner = CCNode::create();
    auto* menu = paimon::ui::makeZeroMenu();
    inner->addChild(menu, 5);
    float y = -4.f;

    auto titleLabel = [&](std::string const& t, float scale) {
        auto* l = paimon::ui::makeTitle(t.c_str(), W - 12.f, scale);
        l->setAnchorPoint({0.f, 0.5f});
        l->setPosition({6.f, y - 7.f});
        inner->addChild(l, 2);
        y -= 15.f;
        return l;
    };
    auto label = [&](std::string const& t, float scale, ccColor3B c, float indent = 6.f) {
        auto* l = paimon::ui::makeLabel(t.c_str(), W - indent - 6.f, scale, c);
        l->setAnchorPoint({0.f, 0.5f});
        l->setPosition({indent, y - 6.f});
        inner->addChild(l, 2);
        y -= 13.f;
        return l;
    };
    auto text = [&](std::string const& t, float scale, ccColor3B c) {
        auto* l = paimon::ui::makeText(t.c_str(), W - 18.f, scale, c);
        l->setAnchorPoint({0.f, 1.f});
        l->setPosition({7.f, y});
        inner->addChild(l, 2);
        y -= l->getScaledContentSize().height + 4.f;
    };
    auto divider = [&] {
        if (auto* d = paimon::ui::makeDivider(W - 14.f, paimon::ui::palette::gold, 110)) {
            d->setPosition({W * 0.5f, y - 3.f});
            inner->addChild(d, 1);
        }
        y -= 7.f;
    };
    auto input = [&](std::string const& value, std::string const& placeholder, std::function<void(std::string const&)> cb,
                     char const* filter = nullptr, size_t maxLen = 120, float width = 0.f) {
        float w = width > 0.f ? width : W - 12.f;
        auto* in = TextInput::create(w / 0.7f, placeholder.c_str(), "chatFont.fnt");
        in->setScale(0.7f);
        in->setMaxCharCount(maxLen);
        if (filter) in->setFilter(filter);
        in->setString(value);
        in->setCallback(std::move(cb));
        in->setPosition({6.f + w * 0.5f, y - 10.f});
        inner->addChild(in, 4);
        y -= 22.f;
        return in;
    };
    auto buttonsRow = [&](std::vector<std::tuple<std::string, std::function<void()>, paimon::ui::Btn>> items, float scale = 0.28f) {
        float x = 6.f;
        float rowY = y - 9.f;
        for (auto& [t, fn, skin] : items) {
            auto* b = paimon::ui::makeButton(t.c_str(), fn, skin, 0.f, scale);
            float bw = b->getScaledContentSize().width;
            if (x + bw > W - 4.f && x > 6.f) {
                x = 6.f;
                y -= 18.f;
                rowY = y - 9.f;
            }
            b->setPosition({x + bw * 0.5f, rowY});
            menu->addChild(b);
            x += bw + 3.f;
        }
        y -= 19.f;
    };
    auto swatches = [&](std::vector<std::string> const& colors, std::string const& current, std::function<void(std::string const&)> onPick) {
        float x = 8.f;
        float size = 12.f;
        for (auto const& hex : colors) {
            if (x + size > W - 4.f) {
                x = 8.f;
                y -= size + 3.f;
            }
            auto* node = CCNode::create();
            node->setContentSize({size, size});
            bool on = lower(hex) == lower(current);
            auto* bg = makeGdFrame("GJ_button_04.png", {size, size}, hexColor(hex), 255, 0.28f);
            node->addChild(bg, 0);
            if (on) {
                if (auto* sel = makeGdIcon("GJ_select_001.png", size + 4.f, {255, 255, 255}, 255)) {
                    sel->setPosition({size * 0.5f, size * 0.5f});
                    node->addChild(sel, 1);
                } else {
                    auto* ring = makeGdFrame("GJ_square07.png", {size + 2.f, size + 2.f}, {255, 255, 255}, 255, 0.25f);
                    ring->setPosition({-1.f, -1.f});
                    node->addChild(ring, 1);
                }
            }
            auto* item = CCMenuItemExt::createSpriteExtra(node, [onPick, hex](CCMenuItemSpriteExtra*) { onPick(hex); });
            item->setPosition({x + size * 0.5f, y - size * 0.5f - 2.f});
            menu->addChild(item);
            x += size + 3.f;
        }
        y -= size + 7.f;
    };
    auto later = [this] {
        Ref<PaiForgeLayer> self = this;
        queueInMainThread([self] { if (self->getParent()) self->m_needsInspector = true; });
    };

    static std::vector<std::string> const kQuickColors = {
        "#FFFFFF", "#000000", "#FF6FB5", "#4FD8FF", "#8CF26B", "#FFA64D", "#B78CFF", "#FFE15C", "#FF6B6B", "#4FF0C0",
    };

    auto* node = m_graph.find(m_selected);
    if (!node) {
        // ── Mod info ──
        titleLabel(m_es ? "Tu mod" : "Your mod", 0.44f);
        label(m_es ? "Nombre" : "Name", 0.24f, paimon::ui::palette::muted);
        input(m_doc.manifest.name, m_es ? "Mi mod" : "My mod", [this](std::string const& v) {
            if (v.empty()) return;
            m_doc.manifest.name = v.substr(0, 64);
            m_dirty = true;
            if (m_titleLabel) m_titleLabel->setString(("PaiForge: " + m_doc.manifest.name).c_str());
        }, nullptr, 64);
        label(m_es ? "Resumen corto" : "Short tagline", 0.24f, paimon::ui::palette::muted);
        input(m_doc.manifest.tagline, "...", [this](std::string const& v) { m_doc.manifest.tagline = v.substr(0, 120); m_dirty = true; }, nullptr, 120);
        label(m_es ? "Descripcion" : "Description", 0.24f, paimon::ui::palette::muted);
        input(m_doc.manifest.description, "...", [this](std::string const& v) { m_doc.manifest.description = v.substr(0, 1600); m_dirty = true; }, nullptr, 400);
        label(m_es ? "Version" : "Version", 0.24f, paimon::ui::palette::muted);
        input(m_doc.manifest.version, "1.0.0", [this](std::string const& v) { m_doc.manifest.version = v.substr(0, 20); m_dirty = true; }, "0123456789.-abcdefghijklmnopqrstuvwxyz", 20);
        label(m_es ? "Etiquetas (separadas por coma)" : "Tags (comma separated)", 0.24f, paimon::ui::palette::muted);
        std::string tags;
        for (auto const& t : m_doc.manifest.tags) tags += (tags.empty() ? "" : ", ") + t;
        input(tags, m_es ? "hud, efectos" : "hud, effects", [this](std::string const& v) {
            m_doc.manifest.tags.clear();
            size_t pos = 0;
            while (pos <= v.size() && m_doc.manifest.tags.size() < 8) {
                size_t next = v.find(',', pos);
                std::string t = v.substr(pos, next == std::string::npos ? std::string::npos : next - pos);
                auto b = t.find_first_not_of(' ');
                auto e = t.find_last_not_of(' ');
                if (b != std::string::npos) m_doc.manifest.tags.push_back(t.substr(b, std::min<size_t>(24, e - b + 1)));
                if (next == std::string::npos) break;
                pos = next + 1;
            }
            m_dirty = true;
        }, nullptr, 200);
        static std::vector<std::string> const kCats = {"visual", "hud", "audio", "qol", "menu", "sandbox", "fun", "pack"};
        buttonsRow({{fmt::format("{}: {}", m_es ? "Categoria" : "Category", m_doc.manifest.category), [this] {
            auto it = std::find(kCats.begin(), kCats.end(), m_doc.manifest.category);
            size_t idx = it == kCats.end() ? 0 : (static_cast<size_t>(it - kCats.begin()) + 1) % kCats.size();
            m_doc.manifest.category = kCats[idx];
            m_dirty = true;
            m_needsInspector = true;
        }, paimon::ui::Btn::Cyan}});
        divider();
        label(fmt::format("{}: {} / {}", m_es ? "Bloques" : "Blocks", m_graph.blockCount(), AstLimits::kMaxBlocks), 0.26f, paimon::ui::palette::text);
        for (auto const& w : graphWarnings(m_graph, m_es)) label("! " + w, 0.24f, paimon::ui::palette::warning);
        divider();
        label(m_es ? "Como se usa" : "How it works", 0.3f, paimon::ui::palette::info);
        text(m_es
            ? "1. Pon un Evento (Eventos).\n2. Une acciones: arrastra desde el punto de ABAJO de un bloque hasta el punto de ARRIBA del siguiente.\n"
              "3. Valores (sensores, matematica...): arrastra su punto DERECHO al punto IZQUIERDO de un parametro.\n"
              "4. Ajustes: bloques de control que el usuario puede cambiar (o tu bloqueas).\n"
              "5. Manten pulsado cualquier bloque para ver que hace.\nCada grupo conectado tiene su color; los sueltos son grises y no se ejecutan."
            : "1. Add an Event.\n2. Join actions: drag from a block's BOTTOM dot to the TOP dot of the next one.\n"
              "3. Values (sensors, math...): drag their RIGHT dot onto a parameter's LEFT dot.\n"
              "4. Settings: control blocks users can change (or you lock).\n"
              "5. Hold any block to see what it does.\nEach connected group has its own color; loose blocks are gray and never run.",
            0.3f, paimon::ui::palette::muted);
        buttonsRow({{m_es ? "Guia completa (web)" : "Full guide (web)", [] {
            geode::utils::web::openLinkInBrowser("https://flozwer.org/paimbnails/pmod");
        }, paimon::ui::Btn::Blue}});
    } else if (node->role == NodeRole::Note) {
        int uid = node->uid;
        titleLabel(m_es ? "Nota" : "Note", 0.44f);
        input(node->text, m_es ? "Texto de la nota" : "Note text", [this, uid](std::string const& v) {
            auto* n = m_graph.find(uid);
            if (!n) return;
            if (m_armedEdit != "note" + std::to_string(uid)) { pushUndo(); m_armedEdit = "note" + std::to_string(uid); n = m_graph.find(uid); }
            n->text = v.substr(0, AstLimits::kMaxNoteChars);
            rebuildNodeView(uid);
            redrawWires();
        }, nullptr, AstLimits::kMaxNoteChars);
        label(m_es ? "Color" : "Color", 0.24f, paimon::ui::palette::muted);
        swatches({"#FFE27A", "#FFB3D9", "#B3F0FF", "#C8FFB3", "#E0C8FF", "#FFD0A8"}, node->color, [this, uid, later](std::string const& hex) {
            auto* n = m_graph.find(uid);
            if (!n) return;
            pushUndo();
            n = m_graph.find(uid);
            n->color = hex;
            m_colorCacheValid = false;
            rebuildNodeView(uid);
            later();
        });
    } else if (node->role == NodeRole::Setting) {
        int uid = node->uid;
        auto& s = node->setting;
        titleLabel(m_es ? "Bloque de control (ajuste)" : "Control block (setting)", 0.40f);
        text(m_es ? "Conecta su punto derecho a los parametros que debe controlar. Lo que permitas aparecera en los ajustes del mod."
                  : "Wire its right dot into the parameters it controls. What you allow appears in the mod settings.",
            0.28f, paimon::ui::palette::muted);
        auto edit = [this, uid](std::function<void(ModSettingDef&)> fn) {
            auto* n = m_graph.find(uid);
            if (!n) return;
            if (m_armedEdit != "set" + std::to_string(uid)) { pushUndo(); m_armedEdit = "set" + std::to_string(uid); n = m_graph.find(uid); }
            fn(n->setting);
            n->blockId = n->setting.key;
            m_dirty = true;
            m_needsCompile = true;
            rebuildNodeView(uid);
            redrawWires();
        };
        label(m_es ? "Nombre visible" : "Display name", 0.24f, paimon::ui::palette::muted);
        input(s.label, m_es ? "Velocidad" : "Speed", [edit](std::string const& v) { edit([&](ModSettingDef& d) { d.label = v.substr(0, 64); }); }, nullptr, 64);
        label(m_es ? "Clave interna" : "Internal key", 0.24f, paimon::ui::palette::muted);
        input(s.key, m_es ? "velocidad" : "speed", [edit](std::string const& v) {
            std::string k;
            for (unsigned char c : v) if (std::isalnum(c) || c == '_') k.push_back(static_cast<char>(c));
            if (!k.empty()) edit([&](ModSettingDef& d) { d.key = k.substr(0, 40); });
        }, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_", 40);
        static std::vector<std::string> const kTypes = {"slider", "number", "bool", "text", "color", "choice"};
        buttonsRow({{fmt::format("{}: {}", m_es ? "Tipo" : "Type", s.type), [this, uid, later] {
            auto* n = m_graph.find(uid);
            if (!n) return;
            pushUndo();
            n = m_graph.find(uid);
            auto it = std::find(kTypes.begin(), kTypes.end(), n->setting.type);
            size_t idx = it == kTypes.end() ? 0 : (static_cast<size_t>(it - kTypes.begin()) + 1) % kTypes.size();
            n->setting.type = kTypes[idx];
            if (n->setting.type == "bool") n->setting.defaultValue = "false";
            if (n->setting.type == "color") n->setting.defaultValue = "#FF66CC";
            if (n->setting.type == "choice" && n->setting.options.empty()) n->setting.options = {"a", "b", "c"};
            rebuildNodeView(uid);
            redrawWires();
            m_needsCompile = true;
            later();
        }, paimon::ui::Btn::Cyan}});
        label(m_es ? "Valor por defecto" : "Default value", 0.24f, paimon::ui::palette::muted);
        if (s.type == "bool") {
            auto* tog = paimon::ui::makeToggle(s.defaultValue == "true", [edit](bool v) { edit([&](ModSettingDef& d) { d.defaultValue = v ? "true" : "false"; }); }, 0.55f);
            tog->setPosition({16.f, y - 9.f});
            menu->addChild(tog);
            y -= 20.f;
        } else {
            input(s.defaultValue, "50", [edit](std::string const& v) { edit([&](ModSettingDef& d) { d.defaultValue = v.substr(0, 256); }); }, nullptr, 256);
            if (s.type == "color") {
                swatches(kQuickColors, s.defaultValue, [edit, later](std::string const& hex) {
                    edit([&](ModSettingDef& d) { d.defaultValue = hex; });
                    later();
                });
            }
        }
        if (s.type == "slider" || s.type == "number") {
            float third = (W - 18.f) / 3.f;
            float rowY = y;
            auto mini = [&](char const* lbl, double value, int which, float x) {
                auto* l = paimon::ui::makeLabel(lbl, third, 0.22f, paimon::ui::palette::muted);
                l->setAnchorPoint({0.f, 0.5f});
                l->setPosition({x, rowY - 5.f});
                inner->addChild(l, 2);
                auto* in = TextInput::create(third / 0.7f, "0", "chatFont.fnt");
                in->setScale(0.7f);
                in->setFilter("0123456789.-");
                in->setString(fmt::format("{}", value));
                in->setCallback([edit, which](std::string const& v) {
                    char* e = nullptr;
                    double d = std::strtod(v.c_str(), &e);
                    if (e == v.c_str() || !std::isfinite(d)) return;
                    edit([&](ModSettingDef& def) {
                        if (which == 0) def.minVal = d;
                        else if (which == 1) def.maxVal = d;
                        else def.step = std::max(0.0, d);
                    });
                });
                in->setPosition({x + third * 0.5f, rowY - 20.f});
                inner->addChild(in, 4);
            };
            mini("Min", s.minVal, 0, 6.f);
            mini("Max", s.maxVal, 1, 9.f + third);
            mini(m_es ? "Paso" : "Step", s.step, 2, 12.f + third * 2.f);
            y -= 33.f;
        }
        if (s.type == "choice") {
            label(m_es ? "Opciones (coma)" : "Options (comma)", 0.24f, paimon::ui::palette::muted);
            std::string opts;
            for (auto const& o : s.options) opts += (opts.empty() ? "" : ",") + o;
            input(opts, "a,b,c", [edit](std::string const& v) {
                edit([&](ModSettingDef& d) {
                    d.options.clear();
                    size_t pos = 0;
                    while (d.options.size() < 16) {
                        size_t next = v.find(',', pos);
                        auto part = v.substr(pos, next == std::string::npos ? std::string::npos : next - pos);
                        if (!part.empty()) d.options.push_back(part.substr(0, 40));
                        if (next == std::string::npos) break;
                        pos = next + 1;
                    }
                });
            }, nullptr, 300);
        }
        label(m_es ? "Ayuda para el usuario" : "Help for the user", 0.24f, paimon::ui::palette::muted);
        input(s.description, "...", [edit](std::string const& v) { edit([&](ModSettingDef& d) { d.description = v.substr(0, 240); }); }, nullptr, 240);

        divider();
        auto* tog = paimon::ui::makeToggle(s.userEditable, [this, uid, later](bool v) {
            auto* n = m_graph.find(uid);
            if (!n) return;
            pushUndo();
            n = m_graph.find(uid);
            n->setting.userEditable = v;
            rebuildNodeView(uid);
            m_needsCompile = true;
            later();
        }, 0.55f);
        tog->setPosition({16.f, y - 9.f});
        menu->addChild(tog);
        if (auto* lockIc = makeGdIcon(s.userEditable ? "GJ_lock_open_001.png" : "GJ_lock_001.png", 10.f)) {
            lockIc->setPosition({31.f, y - 9.f});
            inner->addChild(lockIc, 2);
        }
        auto* tl = paimon::ui::makeLabel(m_es ? "El usuario puede cambiarlo" : "User can change it", W - 48.f, 0.25f, paimon::ui::palette::text);
        tl->setAnchorPoint({0.f, 0.5f});
        tl->setPosition({40.f, y - 9.f});
        inner->addChild(tl, 2);
        y -= 20.f;
        text(s.userEditable
            ? (m_es ? "Aparecera en los ajustes del mod con su rango. Fuera del rango se corrige solo." : "Shown in the mod settings with its range. Values outside it are clamped.")
            : (m_es ? "BLOQUEADO: el usuario no lo ve ni lo puede cambiar; siempre usa el valor por defecto." : "LOCKED: hidden from users and always uses the default value."),
            0.27f, s.userEditable ? paimon::ui::palette::success : paimon::ui::palette::warning);
        divider();
        auto consumers = m_graph.consumersOf(uid);
        label(fmt::format("{} ({})", m_es ? "Controla" : "Controls", consumers.size()), 0.26f, paimon::ui::palette::info);
        if (consumers.empty()) {
            text(m_es ? "Nada todavia: arrastra su punto derecho a un parametro, o usa el boton 'Ajuste' de un parametro."
                      : "Nothing yet: drag its right dot onto a parameter, or use a parameter's 'Setting' button.",
                0.27f, paimon::ui::palette::dim);
        }
        for (int c : consumers) {
            if (auto const* cn = m_graph.find(c)) {
                std::string params;
                for (auto const& [p, src] : cn->links) if (src == uid) params += (params.empty() ? "" : ", ") + p;
                label("- " + nodeTitle(*cn, m_es) + " (" + params + ")", 0.24f, paimon::ui::palette::muted, 8.f);
            }
        }
    } else {
        // ── Block (hat / action / value) ──
        int uid = node->uid;
        auto const* def = findBlockDef(node->kind);
        titleLabel(nodeTitle(*node, m_es), 0.42f);
        if (def) {
            label(fmt::format("{} - {}", categoryName(def->category, m_es), shapeName(def->shape, m_es)), 0.22f, catColor(def->category));
            text(m_es ? def->descEs : def->descEn, 0.3f, paimon::ui::palette::muted);
            if (def->capabilities) label(fmt::format("{} {}", m_es ? "Permisos:" : "Permissions:", capsText(def->capabilities)), 0.22f, paimon::ui::palette::dim);
            if (capabilitiesRequireSafeMode(def->capabilities)) {
                text(m_es ? "Este bloque activa Safe Mode automaticamente (no se guardan records)." : "This block forces Safe Mode (no progress is saved).",
                    0.27f, paimon::ui::palette::warning);
            }
        }
        if (node->role != NodeRole::Hat && !m_graph.groupOf(uid)) {
            text(m_es ? "Suelto: no se ejecuta hasta que lo unas a un evento." : "Loose: it does not run until joined to an event.",
                0.28f, paimon::ui::palette::warning);
        }
        divider();
        if (def && def->params.empty()) label(m_es ? "Sin parametros." : "No parameters.", 0.26f, paimon::ui::palette::dim);
        if (def) for (auto const& spec : def->params) {
            std::string pname = spec.name;
            label(stripRange(m_es ? spec.labelEs : spec.labelEn) + (spec.labelEs.find("..") != std::string::npos
                ? "  " + spec.labelEs.substr(spec.labelEs.find('(')) : std::string()), 0.25f, paimon::ui::palette::text);
            if (auto it = node->links.find(pname); it != node->links.end()) {
                auto const* src = m_graph.find(it->second);
                label(std::string(m_es ? "Conectado a: " : "Wired to: ") + (src ? nodeTitle(*src, m_es) : "?"), 0.24f, {140, 230, 255}, 10.f);
                int srcUid = it->second;
                buttonsRow({
                    {m_es ? "Soltar" : "Unwire", [this, uid, pname, later] {
                        pushUndo();
                        m_graph.disconnectValue(uid, pname);
                        markChanged();
                        later();
                    }, paimon::ui::Btn::Gray},
                    {m_es ? "Ir" : "Go", [this, srcUid] { select(srcUid); centerOn(srcUid); }, paimon::ui::Btn::Blue},
                });
                continue;
            }
            std::string cur = spec.defaultValue;
            if (auto it = node->literals.find(pname); it != node->literals.end()) cur = it->second.literal;
            bool boolChoice = spec.kind == ValueKind::Bool
                || (spec.kind == ValueKind::Choice && spec.choices.size() == 2
                    && ((spec.choices[0] == "true" && spec.choices[1] == "false") || (spec.choices[0] == "false" && spec.choices[1] == "true")));
            ValueKind kind = spec.kind;
            if (boolChoice) {
                auto* tog = paimon::ui::makeToggle(cur == "true", [this, uid, pname, kind, later](bool v) {
                    setLiteral(uid, pname, v ? "true" : "false", kind);
                    m_armedEdit.clear();
                    later();
                }, 0.5f);
                tog->setPosition({16.f, y - 8.f});
                menu->addChild(tog);
                auto* vl = paimon::ui::makeLabel(cur == "true" ? (m_es ? "si" : "yes") : "no", 60.f, 0.26f, paimon::ui::palette::muted);
                vl->setAnchorPoint({0.f, 0.5f});
                vl->setPosition({30.f, y - 8.f});
                inner->addChild(vl, 2);
                y -= 18.f;
            } else if (spec.kind == ValueKind::Choice && !spec.choices.empty()) {
                auto choices = spec.choices;
                auto cycle = [this, uid, pname, choices, cur, later](int dir) {
                    int count = static_cast<int>(choices.size());
                    int idx = 0;
                    for (int i = 0; i < count; ++i) if (choices[static_cast<size_t>(i)] == cur) idx = i;
                    idx = ((idx + dir) % count + count) % count;
                    setLiteral(uid, pname, choices[static_cast<size_t>(idx)], ValueKind::Choice);
                    m_armedEdit.clear();
                    later();
                };
                buttonsRow({
                    {"<", [cycle] { cycle(-1); }, paimon::ui::Btn::Gray},
                    {cur, [cycle] { cycle(1); }, paimon::ui::Btn::Cyan},
                    {">", [cycle] { cycle(1); }, paimon::ui::Btn::Gray},
                }, 0.3f);
            } else if (spec.kind == ValueKind::Color) {
                input(cur, "#FFFFFF", [this, uid, pname](std::string const& v) { setLiteral(uid, pname, v, ValueKind::Color); },
                    "#0123456789abcdefABCDEF", 7);
                swatches(kQuickColors, cur, [this, uid, pname, later](std::string const& hex) {
                    setLiteral(uid, pname, hex, ValueKind::Color);
                    m_armedEdit.clear();
                    later();
                });
            } else {
                char const* filter = spec.kind == ValueKind::Number ? "0123456789.-" : nullptr;
                input(cur, spec.defaultValue, [this, uid, pname, kind](std::string const& v) { setLiteral(uid, pname, v, kind); },
                    filter, 400);
                if (pname == "sprite") {
                    buttonsRow({{m_es ? "Elegir asset" : "Pick asset", [this, uid, pname, later] {
                        Ref<PaiForgeLayer> self = this;
                        if (auto* pop = PaiAssetPickerPopup::create(&m_doc, [self, uid, pname, later](std::string const& spec2) {
                            if (!self->getParent()) return;
                            self->setLiteral(uid, pname, spec2, ValueKind::Text);
                            self->m_armedEdit.clear();
                            later();
                        })) pop->show();
                    }, paimon::ui::Btn::Green}});
                }
            }
            if (node->role != NodeRole::Hat) {
                buttonsRow({
                    {m_es ? "+ Valor" : "+ Value", [this, uid, pname] {
                        auto const* n = m_graph.find(uid);
                        if (!n) return;
                        auto pos = portPos(*n, PortType::Param, pname);
                        m_pendingLink = PortRef{uid, PortType::Param, pname};
                        m_pendingPos = CCPoint(pos.x - 80.f, pos.y);
                        m_query.clear();
                        if (m_search) m_search->setString("");
                        m_needsPalette = true;
                        showStatus(m_es ? "Elige un valor en la paleta (sensor, matematica, color...)." : "Pick a value in the palette (sensor, math, color...).",
                            paimon::ui::palette::info, 6.f);
                    }, paimon::ui::Btn::Blue},
                    {m_es ? "Ajuste" : "Setting", [this, uid, pname] {
                        Ref<PaiForgeLayer> self = this;
                        queueInMainThread([self, uid, pname] { if (self->getParent()) self->makeSettingFromParam(uid, pname); });
                    }, paimon::ui::Btn::Pink},
                }, 0.24f);
            }
            y -= 2.f;
        }
        if (node->role == NodeRole::Hat) {
            divider();
            label(m_es ? "Color del grupo" : "Group color", 0.26f, paimon::ui::palette::text);
            std::string bid = node->blockId;
            std::string current = m_graph.groupColors.count(bid) ? m_graph.groupColors[bid] : toHex(groupColor(uid));
            swatches(groupPalette(), current, [this, bid, later](std::string const& hex) {
                pushUndo();
                m_graph.groupColors[bid] = hex;
                refreshColors();
                later();
            });
            buttonsRow({{m_es ? "Color automatico" : "Automatic color", [this, bid, later] {
                pushUndo();
                m_graph.groupColors.erase(bid);
                refreshColors();
                later();
            }, paimon::ui::Btn::Gray}});
        }
    }

    float contentH = std::max(viewH, -y + 8.f);
    inner->setAnchorPoint({0.f, 0.f});
    inner->setContentSize({W, contentH});
    inner->setPosition({0.f, 0.f});
    menu->setContentSize({W, contentH});
    menu->setPosition({0.f, 0.f});

    for (auto* ch : CCArrayExt<CCNode*>(inner->getChildren())) {
        if (ch != menu) ch->setPositionY(ch->getPositionY() + contentH);
    }
    for (auto* ch : CCArrayExt<CCNode*>(menu->getChildren())) {
        ch->setPositionY(ch->getPositionY() + contentH);
    }

    m_inspectorScroll = ScrollLayer::create({W, viewH});
    m_inspectorScroll->setAnchorPoint({0.f, 0.f});
    m_inspectorScroll->setPosition({0.f, 0.f});
    m_inspectorScroll->setStealingTouches(true);
    m_inspectorNode->addChild(m_inspectorScroll);

    auto* content = m_inspectorScroll->m_contentLayer;
    content->setContentSize({W, contentH});
    content->addChild(inner);
    if (same) {
        float minY = std::min(0.f, viewH - contentH);
        content->setPositionY(std::clamp(minY + m_inspectorScrollFromTop, minY, 0.f));
    } else {
        m_inspectorScroll->moveToTop();
    }
}

// ─────────────────────────────── console ───────────────────────────────

void PaiForgeLayer::rebuildConsole() {
    if (m_console) {
        m_console->removeFromParent();
        m_console = nullptr;
    }
    if (!m_consoleOpen) return;
    auto view = canvasViewRect();
    float w = std::min(260.f, view.size.width - 12.f);
    float h = 104.f;
    m_console = CCNode::create();
    auto* bg = makeGdFrame("GJ_square05.png", {w, h}, {230, 238, 255}, 248, 0.40f);
    m_console->addChild(bg, 0);
    auto* well = paimon::ui::makeInset({w - 8.f, h - 22.f}, 175, {6, 10, 20});
    well->setPosition({4.f, 4.f});
    m_console->addChild(well, 1);
    auto* title = paimon::ui::makeTitle(m_es ? "Consola" : "Console", w - 16.f, 0.36f);
    title->setAnchorPoint({0.f, 0.5f});
    title->setPosition({7.f, h - 10.f});
    m_console->addChild(title, 2);
    if (auto* div = paimon::ui::makeDivider(w - 14.f, paimon::ui::palette::gold, 120)) {
        div->setPosition({w * 0.5f, h - 18.f});
        m_console->addChild(div, 2);
    }

    float y = h - 25.f;
    auto line = [&](std::string const& t, ccColor3B c) {
        auto* l = CCLabelBMFont::create(t.c_str(), "chatFont.fnt");
        l->limitLabelWidth(w - 16.f, 0.42f, 0.2f);
        l->setAnchorPoint({0.f, 0.5f});
        l->setColor(c);
        l->setPosition({8.f, y});
        m_console->addChild(l, 2);
        y -= 10.f;
    };
    auto& kernel = PaimonKernel::get();
    auto const* mod = kernel.findMod(sanitizeModId(m_doc.manifest.id));
    line(fmt::format(fmt::runtime(m_es ? "Kernel: {} mods activos, {:.0f}us por frame" : "Kernel: {} active mods, {:.0f}us per frame"),
        kernel.enabledCount(), kernel.lastFrameMicros()), paimon::ui::palette::info);
    if (!mod || !mod->vm) {
        line(m_es ? "Este mod no esta cargado. Pulsa Probar." : "This mod is not loaded. Press Test.", paimon::ui::palette::dim);
    } else {
        auto const& st = mod->vm->stats();
        line(fmt::format(fmt::runtime(m_es ? "{} | {}us (pico {}us) | ops {} | corutinas {}{}" : "{} | {}us (peak {}us) | ops {} | coroutines {}{}"),
            mod->enabled ? (m_es ? "Activo" : "Active") : (m_es ? "Pausado" : "Paused"),
            st.lastTickMicros, st.peakTickMicros, st.lastTickOps, st.activeFibers,
            st.droppedFibers ? fmt::format(fmt::runtime(m_es ? " | descartadas {}" : " | dropped {}"), st.droppedFibers) : std::string()), paimon::ui::palette::text);
        if (st.faulted) line(fmt::format(fmt::runtime(m_es ? "DETENIDO: {}" : "STOPPED: {}"), st.faultReason), paimon::ui::palette::danger);
        if (mod->avgTickMicros > 800.f) line(m_es ? "Aviso: este mod es pesado, otros mods pueden ir mas lentos." : "Warning: this mod is heavy.", paimon::ui::palette::warning);
        auto const& logs = st.recentLogs;
        size_t start = logs.size() > 5 ? logs.size() - 5 : 0;
        for (size_t i = start; i < logs.size(); ++i) line("> " + logs[i], paimon::ui::palette::muted);
        if (logs.empty()) line(m_es ? "(usa 'Escribir en consola del mod' para ver mensajes aqui)" : "(use 'Log to mod console' to print here)", paimon::ui::palette::dim);
    }
    m_console->setPosition({view.getMaxX() - w - 4.f, view.getMinY() + 18.f});
    addChild(m_console, 12);
}

void PaiForgeLayer::onToggleConsole() {
    m_consoleOpen = !m_consoleOpen;
    rebuildConsole();
    Ref<PaiForgeLayer> self = this;
    queueInMainThread([self] { if (self->getParent()) self->rebuildCanvasTools(); });
}

void PaiForgeLayer::onToggleInspector() {
    m_inspectorOpen = !m_inspectorOpen;
    Ref<PaiForgeLayer> self = this;
    queueInMainThread([self] {
        if (!self->getParent()) return;
        self->layoutPanels();
        self->rebuildChips();
        if (self->m_consoleOpen) self->rebuildConsole();
    });
}

// ─────────────────────────────── compile ───────────────────────────────

void PaiForgeLayer::compileNow() {
    auto doc = currentDocument();
    auto c = compilePmod(doc);
    m_compileError = c.ok ? "" : c.error;
    m_errorBlockId = c.ok ? "" : c.errorBlockId;
    m_fairPlay = c.ok && c.program.isFairPlay;
    m_capsText = c.ok ? capsText(c.program.capabilities) : "";
    if (!m_hintLabel) return;
    std::string txt;
    ccColor3B color;
    std::vector<std::string> warnings;
    if (!c.ok) {
        txt = (m_es ? "Error: " : "Error: ") + c.error;
        color = paimon::ui::palette::danger;
    } else {
        warnings = graphWarnings(m_graph, m_es);
        txt = fmt::format("{} | {} {}{}", m_fairPlay ? "Fair Play" : "Safe Mode (sandbox)", m_graph.blockCount(), m_es ? "bloques" : "blocks",
            warnings.empty() ? "" : " | " + warnings.front());
        color = m_fairPlay ? (warnings.empty() ? paimon::ui::palette::success : paimon::ui::palette::warning) : paimon::ui::palette::warning;
    }
    auto view = canvasViewRect();
    m_hintLabel->setString(txt.c_str());
    m_hintLabel->limitLabelWidth(std::max(50.f, view.size.width * 0.44f), 0.25f, 0.12f);
    m_hintLabel->setColor(color);
    if (m_hintIcon) {
        char const* iconFrame = (!c.ok || !m_fairPlay || !warnings.empty())
            ? "exMark_001.png"
            : "GJ_completesIcon_001.png";
        if (auto* frame = CCSpriteFrameCache::sharedSpriteFrameCache()->spriteFrameByName(iconFrame)) {
            if (!frame->isUsingFallback()) {
                m_hintIcon->setDisplayFrame(frame);
                auto sz = m_hintIcon->getContentSize();
                float maxDim = std::max(sz.width, sz.height);
                if (maxDim > 0.f) m_hintIcon->setScale(10.f / maxDim);
            }
        }
    }
    if (m_canvasHintBg) {
        float bgW = std::max(44.f, m_hintLabel->getScaledContentSize().width + 24.f);
        m_canvasHintBg->setContentSize({bgW, 16.f});
        m_canvasHintBg->setPosition({view.getMinX() + 4.f, view.getMaxY() - 19.f});
    }
}

// ─────────────────────────────── actions ───────────────────────────────

void PaiForgeLayer::keyBackClicked() {
    if (!m_dirty) {
        CCDirector::get()->popSceneWithTransition(0.22f, kPopTransitionFade);
        return;
    }
    Ref<PaiForgeLayer> self = this;
    createQuickPopup(m_es ? "Cambios sin guardar" : "Unsaved changes",
        m_es ? "Tu mod tiene cambios que no guardaste. <cy>Quieres guardarlos antes de salir?</c>"
             : "Your mod has unsaved changes. <cy>Save before leaving?</c>",
        m_es ? "Salir" : "Leave", m_es ? "Guardar y salir" : "Save & leave", [self](FLAlertLayer*, bool save) {
            if (!self->getParent()) return;
            if (save && !self->onSaveLocal()) return;
            self->m_dirty = false;
            CCDirector::get()->popSceneWithTransition(0.22f, kPopTransitionFade);
        });
}

void PaiForgeLayer::onHotTest() {
    auto doc = currentDocument();
    auto c = compilePmod(doc);
    if (!c.ok) {
        showStatus((m_es ? "No compila: " : "Does not compile: ") + c.error, paimon::ui::palette::danger, 6.f);
        for (auto const& n : m_graph.nodes) if (n.blockId == c.errorBlockId) { select(n.uid); centerOn(n.uid); break; }
        return;
    }
    auto r = PaimonKernel::get().hotReload(doc);
    if (!r.ok) {
        PaimonNotify::show((m_es ? "Error al cargar: " : "Load error: ") + r.error, NotificationIcon::Error);
        return;
    }
    PaimonKernel::get().setEnabled(r.modId, true);
    m_errorBlockId.clear();
    showStatus(m_es ? "Mod cargado en caliente. Los bloques que se ejecutan brillan en amarillo." : "Mod hot-loaded. Running blocks glow yellow.",
        paimon::ui::palette::success, 4.f);
}

bool PaiForgeLayer::onSaveLocal() {
    auto doc = currentDocument();
    auto r = PaimonKernel::get().installFromDocument(doc, true);
    if (!r.ok) {
        PaimonNotify::show((m_es ? "Error al guardar: " : "Save error: ") + r.error, NotificationIcon::Error);
        return false;
    }
    m_dirty = false;
    PaimonNotify::show(m_es ? "Guardado y activo!" : "Saved and active!", NotificationIcon::Success);
    if (m_onSaved) m_onSaved();
    return true;
}

void PaiForgeLayer::onExportFile() {
    std::string fname = sanitizeModId(m_doc.manifest.id) + ".pmod";
    std::string payload = serializePmodJson(currentDocument(), true);
    bool es = m_es;
    pt::savePmod(fname, [payload, es](Result<std::optional<std::filesystem::path>> res) {
        if (res.isErr() || !res.unwrap().has_value()) return;
        bool okWrite = paimon::file::writeAtomically(*res.unwrap(), payload);
        PaimonNotify::show(okWrite ? (es ? "Exportado a .pmod!" : "Exported .pmod!") : (es ? "No se pudo exportar." : "Export failed."),
            okWrite ? NotificationIcon::Success : NotificationIcon::Error);
    });
}

void PaiForgeLayer::onOpenCode() {
    if (auto* pop = PaiCodePopup::create(this)) pop->show();
}

void PaiForgeLayer::onOpenVisualizer() {
    Ref<PaiForgeLayer> self = this;
    PaiSceneVisualizer::open(currentDocument(), [self](PmodDocument const& updated) {
        if (!self->getParent()) return;
        self->applyDocument(updated, self->m_es ? "Escena" : "Scene");
    });
}

void PaiForgeLayer::onPublish() {
    auto doc = currentDocument();
    auto c = compilePmod(doc);
    if (!c.ok) {
        showStatus((m_es ? "Arregla el error antes de publicar: " : "Fix the error before publishing: ") + c.error, paimon::ui::palette::danger, 6.f);
        return;
    }
    if (auto* pop = ModPublishPopup::create(doc, m_onSaved)) pop->show();
}

void PaiForgeLayer::startLiveCode() {
    auto dir = PaimonKernel::get().modsDirectory() / "live";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    m_liveCodePath = dir / (sanitizeModId(m_doc.manifest.id) + ".pai");
    if (!paimon::file::writeAtomically(m_liveCodePath, formatPaiLang(currentDocument(), m_es))) {
        showStatus(m_es ? "No se pudo crear el archivo de codigo." : "Could not create the code file.", paimon::ui::palette::danger);
        return;
    }
    m_liveCodeStamp = std::filesystem::last_write_time(m_liveCodePath, ec);
    m_liveCodeWatch = true;
    m_liveCodeTimer = 0.f;
    geode::utils::file::openFolder(paimon::paths::toSdkPath(dir));
    showStatus(fmt::format("{} {}", m_es ? "Edita y guarda este archivo; los bloques se actualizan solos:" : "Edit and save this file; blocks update live:",
        paimon::paths::toUtf8(m_liveCodePath.filename())), paimon::ui::palette::info, 8.f);
}

void PaiForgeLayer::pollLiveCode(float dt) {
    if (!m_liveCodeWatch) return;
    m_liveCodeTimer += dt;
    if (m_liveCodeTimer < 0.6f) return;
    m_liveCodeTimer = 0.f;
    std::error_code ec;
    auto stamp = std::filesystem::last_write_time(m_liveCodePath, ec);
    if (ec || stamp == m_liveCodeStamp) return;
    m_liveCodeStamp = stamp;
    auto bytes = paimon::file::readBytes(m_liveCodePath, AstLimits::kMaxSourceBytes);
    if (bytes.empty()) return;
    std::string src(reinterpret_cast<char const*>(bytes.data()), bytes.size());
    auto base = currentDocument();
    auto parsed = parsePaiLang(src, &base, m_es);
    if (!parsed.ok) {
        showStatus(fmt::format("{} {}: {}", m_es ? "Codigo con error en linea" : "Code error at line", parsed.errorLine, parsed.error),
            paimon::ui::palette::danger, 8.f);
        return;
    }
    applyDocument(parsed.doc, m_es ? "codigo en vivo" : "live code");
}

} // namespace paimon::mods
