#include "PaiCodePopup.hpp"
#include "PaiForgeLayer.hpp"

#include "../kernel/PaiAst.hpp"
#include "../kernel/PaiCompiler.hpp"

#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/AtomicFileWrite.hpp"
#include "../../../utils/BoundedFileRead.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/FileDialog.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"

#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/utils/general.hpp>
#include <Geode/utils/web.hpp>

using namespace geode::prelude;

namespace paimon::mods {

PaiCodePopup* PaiCodePopup::create(PaiForgeLayer* layer) {
    auto ret = new PaiCodePopup();
    if (ret && ret->init(layer)) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool PaiCodePopup::init(PaiForgeLayer* layer) {
    if (!PaimonPopup::init(440.f, 280.f)) return false;
    paimon::markDynamicPopup(this);
    addCorners();
    m_es = Localization::get().getLanguage() == Localization::Language::SPANISH;
    m_layer = layer;
    auto doc = layer->currentDocument();
    m_code = formatPaiLang(doc, m_es);
    setTitle(m_es ? "Codigo PaiLang (bloques <-> codigo)" : "PaiLang code (blocks <-> code)", "goldFont.fnt", 0.5f);

    auto* bg = paimon::ui::makeInset({410.f, 180.f}, 130);
    bg->setPosition({15.f, 62.f});
    m_mainLayer->addChild(bg, 1);

    auto* scroll = ScrollLayer::create({404.f, 174.f});
    scroll->setPosition({18.f, 65.f});
    m_mainLayer->addChild(scroll, 2);
    auto* lbl = CCLabelBMFont::create(m_code.c_str(), "chatFont.fnt", 398.f / 0.55f, kCCTextAlignmentLeft);
    lbl->setScale(0.55f);
    lbl->setAnchorPoint({0.f, 1.f});
    lbl->setColor({195, 240, 255});
    float h = std::max(174.f, lbl->getScaledContentSize().height + 10.f);
    scroll->m_contentLayer->setContentSize({404.f, h});
    lbl->setPosition({4.f, h - 4.f});
    scroll->m_contentLayer->addChild(lbl);
    scroll->moveToTop();

    m_errorLabel = paimon::ui::makeLabel(m_es ? "Edita el codigo donde quieras y traelo de vuelta como bloques."
                                              : "Edit the code anywhere and bring it back as blocks.",
        410.f, 0.28f, paimon::ui::palette::muted);
    m_errorLabel->setPosition({220.f, 53.f});
    m_mainLayer->addChild(m_errorLabel, 3);

    auto* menu = paimon::ui::makeZeroMenu();
    m_mainLayer->addChild(menu, 5);
    bool es = m_es;
    std::string code = m_code;
    WeakRef<PaiCodePopup> self = this;

    std::vector<CCMenuItem*> row1;
    row1.push_back(paimon::ui::makeButton(es ? "Copiar" : "Copy", [code, es] {
        geode::utils::clipboard::write(code);
        PaimonNotify::show(es ? "Codigo copiado." : "Code copied.", NotificationIcon::Success);
    }, paimon::ui::Btn::Cyan, 0.f, 0.42f));
    row1.push_back(paimon::ui::makeButton(es ? "Pegar como bloques" : "Paste as blocks", [self] {
        if (auto p = self.lock()) p->applyCode(geode::utils::clipboard::read());
    }, paimon::ui::Btn::Green, 0.f, 0.42f));
    row1.push_back(paimon::ui::makeButton(es ? "Abrir .pai" : "Open .pai", [self] {
        pt::pickPai([self](Result<std::optional<std::filesystem::path>> res) {
            auto p = self.lock();
            if (!p || res.isErr() || !res.unwrap().has_value()) return;
            auto bytes = paimon::file::readBytes(*res.unwrap(), AstLimits::kMaxSourceBytes);
            if (bytes.empty()) return;
            p->applyCode(std::string(reinterpret_cast<char const*>(bytes.data()), bytes.size()));
        });
    }, paimon::ui::Btn::Gray, 0.f, 0.42f));
    row1.push_back(paimon::ui::makeButton(es ? "Guardar .pai" : "Save .pai", [code, es, name = sanitizeModId(doc.manifest.id)] {
        pt::savePai(name + ".pai", [code, es](Result<std::optional<std::filesystem::path>> res) {
            if (res.isErr() || !res.unwrap().has_value()) return;
            bool ok = paimon::file::writeAtomically(*res.unwrap(), code);
            PaimonNotify::show(ok ? (es ? "Guardado." : "Saved.") : (es ? "No se pudo guardar." : "Save failed."),
                ok ? NotificationIcon::Success : NotificationIcon::Error);
        });
    }, paimon::ui::Btn::Gray, 0.f, 0.42f));
    for (auto* b : row1) menu->addChild(b);
    paimon::ui::layoutButtonRow(row1, 20.f, 420.f, 33.f, 6.f);

    std::vector<CCMenuItem*> row2;
    row2.push_back(paimon::ui::makeButton(es ? "Editar en vivo (tu editor)" : "Live edit (your editor)", [self] {
        auto p = self.lock();
        if (!p) return;
        if (auto layer = p->m_layer.lock()) layer->startLiveCode();
        p->onClose(nullptr);
    }, paimon::ui::Btn::Pink, 0.f, 0.4f));
    row2.push_back(paimon::ui::makeButton(es ? "Referencia de bloques (web)" : "Block reference (web)", [] {
        geode::utils::web::openLinkInBrowser("https://flozwer.org/paimbnails/pmod#referencia");
    }, paimon::ui::Btn::Blue, 0.f, 0.4f));
    for (auto* b : row2) menu->addChild(b);
    paimon::ui::layoutButtonRow(row2, 20.f, 420.f, 13.f, 6.f);
    return true;
}

void PaiCodePopup::applyCode(std::string const& source) {
    auto layer = m_layer.lock();
    if (!layer) return;
    if (source.find("when") == std::string::npos && source.find("cuando") == std::string::npos && source.find("mod") == std::string::npos) {
        m_errorLabel->setString(m_es ? "El portapapeles no contiene codigo PaiLang." : "The clipboard has no PaiLang code.");
        m_errorLabel->setColor(paimon::ui::palette::warning);
        return;
    }
    auto base = layer->currentDocument();
    auto parsed = parsePaiLang(source, &base, m_es);
    if (!parsed.ok) {
        std::string msg = parsed.errorLine > 0
            ? fmt::format("{} {}:{} - {}", m_es ? "Error en linea" : "Error at line", parsed.errorLine, parsed.errorColumn, parsed.error)
            : parsed.error;
        m_errorLabel->setString(msg.c_str());
        m_errorLabel->limitLabelWidth(410.f, 0.28f, 0.12f);
        m_errorLabel->setColor(paimon::ui::palette::danger);
        return;
    }
    auto compiled = compilePmod(parsed.doc);
    if (!compiled.ok) {
        m_errorLabel->setString(((m_es ? "No compila: " : "Does not compile: ") + compiled.error).c_str());
        m_errorLabel->limitLabelWidth(410.f, 0.28f, 0.12f);
        m_errorLabel->setColor(paimon::ui::palette::danger);
        return;
    }
    layer->applyDocument(parsed.doc, m_es ? "codigo" : "code");
    PaimonNotify::show(m_es ? "Codigo convertido en bloques." : "Code converted to blocks.", NotificationIcon::Success);
    onClose(nullptr);
}

} // namespace paimon::mods
