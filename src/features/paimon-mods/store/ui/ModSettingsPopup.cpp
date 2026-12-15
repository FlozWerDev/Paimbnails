#include "ModSettingsPopup.hpp"
#include "../../kernel/PaimonKernel.hpp"

#include "../../../../ui/PaimonUI.hpp"
#include "../../../../utils/DynamicPopupRegistry.hpp"
#include "../../../../utils/GeodeTextInputSafe.hpp"
#include "../../../../utils/Localization.hpp"
#include "../../../../utils/PaimonNotification.hpp"

#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/ui/TextInput.hpp>
#include <Geode/utils/general.hpp>

using namespace geode::prelude;

namespace paimon::mods {

namespace {
using paimon::loc::tx;
} // namespace

ModSettingsPopup* ModSettingsPopup::create(std::string const& modId) {
    auto ret = new ModSettingsPopup();
    if (ret && ret->init(modId)) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool ModSettingsPopup::init(std::string const& modId) {
    if (!PaimonPopup::init(390.f, 260.f)) return false;
    m_modId = modId;
    paimon::markDynamicPopup(this);
    addCorners();

    auto const* entry = PaimonKernel::get().findMod(modId);
    std::string title = entry ? (std::string(tx("Ajustes: ", "Settings: ")) + entry->document.manifest.name)
                              : tx("Ajustes del Mod", "Mod Settings");
    setTitle(title, "goldFont.fnt", 0.56f);

    m_scroll = ScrollLayer::create({358.f, 198.f});
    m_scroll->setAnchorPoint({0.f, 0.f});
    m_scroll->setPosition({16.f, 18.f});
    m_scroll->setStealingTouches(true);
    m_mainLayer->addChild(m_scroll, 2);

    auto* bg = paimon::ui::makeInset({362.f, 202.f}, 95);
    bg->setPosition({14.f, 16.f});
    m_mainLayer->addChild(bg, 1);

    rebuild(true);
    return true;
}

void ModSettingsPopup::rebuild(bool resetScroll) {
    auto* content = m_scroll->m_contentLayer;
    float prevMinY = std::min(0.f, m_scroll->getContentSize().height - content->getContentSize().height);
    float savedFromTop = std::max(0.f, content->getPositionY() - prevMinY);
    content->removeAllChildren();
    auto const* entry = PaimonKernel::get().findMod(m_modId);
    if (!entry) return;

    float const W = 358.f;
    size_t editable = 0;
    size_t locked = 0;
    for (auto const& s : entry->document.settings) (s.userEditable ? editable : locked)++;
    float totalH = 110.f + static_cast<float>(editable) * 48.f + (locked ? 18.f : 0.f);
    if (entry->vm && !entry->vm->stats().recentLogs.empty()) {
        totalH += static_cast<float>(std::min<size_t>(entry->vm->stats().recentLogs.size(), 6)) * 13.f + 22.f;
    }
    totalH = std::max(totalH, 198.f);
    content->setContentSize({W, totalH});

    float y = totalH - 14.f;
    auto* menu = paimon::ui::makeZeroMenu();
    menu->setContentSize({W, totalH});
    content->addChild(menu, 5);

    // Profiler + FairPlay strip
    std::string badge = entry->isFairPlay ? tx("Fair Play (Seguro)", "Fair Play (Safe)")
                                          : tx("Sandbox (Safe Mode automatico)", "Sandbox (Automatic Safe Mode)");
    auto* badgeLbl = paimon::ui::makeLabel(badge.c_str(), W - 16.f, 0.34f,
        entry->isFairPlay ? paimon::ui::palette::success : paimon::ui::palette::warning);
    badgeLbl->setAnchorPoint({0.f, 0.5f});
    badgeLbl->setPosition({8.f, y});
    content->addChild(badgeLbl);
    y -= 16.f;

    if (entry->vm) {
        auto const& st = entry->vm->stats();
        std::string prof = fmt::format(
            fmt::runtime(tx("Ticks: {} | Ultimo: {}us | Pico: {}us | Corutinas: {}",
                            "Ticks: {} | Last: {}us | Peak: {}us | Coroutines: {}")),
            st.totalTicks, st.lastTickMicros, st.peakTickMicros, st.activeFibers);
        auto* pLbl = paimon::ui::makeLabel(prof.c_str(), W - 16.f, 0.30f, paimon::ui::palette::muted);
        pLbl->setAnchorPoint({0.f, 0.5f});
        pLbl->setPosition({8.f, y});
        content->addChild(pLbl);
        y -= 16.f;

        if (st.faulted) {
            auto* fLbl = paimon::ui::makeLabel(
                fmt::format(fmt::runtime(tx("DETENIDO ({}): {}", "STOPPED ({}): {}")), st.faultBlockId, st.faultReason).c_str(),
                W - 16.f, 0.30f, paimon::ui::palette::danger);
            fLbl->setAnchorPoint({0.f, 0.5f});
            fLbl->setPosition({8.f, y});
            content->addChild(fLbl);
            y -= 18.f;
        }
    }

    if (editable == 0) {
        auto* noneLbl = paimon::ui::makeLabel(
            locked ? tx("El creador bloqueo todos los ajustes de este mod.", "The creator locked all settings for this mod.")
                   : tx("Este mod no declara ajustes configurables.", "This mod declares no configurable settings."),
            W - 16.f, 0.34f, paimon::ui::palette::dim);
        noneLbl->setAnchorPoint({0.f, 0.5f});
        noneLbl->setPosition({8.f, y - 6.f});
        content->addChild(noneLbl);
        y -= 26.f;
    } else {
        std::string modId = m_modId;
        WeakRef<ModSettingsPopup> self = this;
        auto refreshLater = [self] {
            queueInMainThread([self] {
                if (auto p = self.lock(); p && p->getParent()) p->rebuild(false);
            });
        };
        for (auto const& s : entry->document.settings) {
            if (!s.userEditable) continue;
            auto* rowBg = paimon::ui::makeInset({W - 12.f, 43.f}, 75);
            rowBg->setPosition({6.f, y - 39.f});
            content->addChild(rowBg, 1);

            auto* lbl = paimon::ui::makeLabel(s.label.c_str(), 180.f, 0.34f, paimon::ui::palette::text);
            lbl->setAnchorPoint({0.f, 0.5f});
            lbl->setPosition({14.f, y - 10.f});
            content->addChild(lbl, 2);
            std::string help = s.description;
            if (s.type == "number" || s.type == "slider") {
                help += fmt::format(fmt::runtime(tx("{}({} a {})", "{}({} to {})")), help.empty() ? "" : "  ", s.minVal, s.maxVal);
            }
            if (!help.empty()) {
                auto* d = paimon::ui::makeLabel(help.c_str(), 200.f, 0.24f, paimon::ui::palette::dim);
                d->setAnchorPoint({0.f, 0.5f});
                d->setPosition({14.f, y - 26.f});
                content->addChild(d, 2);
            }

            std::string curVal = PaimonKernel::get().getModSetting(m_modId, s.key);
            auto key = s.key;
            float cx = W - 72.f;
            float cy = y - 18.f;
            if (s.type == "bool") {
                bool on = (curVal == "true" || curVal == "1");
                auto* tog = paimon::ui::makeToggle(on, [modId, key](bool nv) {
                    PaimonKernel::get().setModSetting(modId, key, nv ? "true" : "false");
                }, 0.65f);
                tog->setPosition({W - 28.f, cy});
                menu->addChild(tog);
            } else if (s.type == "choice" && !s.options.empty()) {
                auto opts = s.options;
                auto* btn = paimon::ui::makeButton(curVal.empty() ? opts.front().c_str() : curVal.c_str(), [modId, key, opts, curVal, refreshLater] {
                    size_t idx = 0;
                    for (size_t i = 0; i < opts.size(); ++i) if (opts[i] == curVal) idx = (i + 1) % opts.size();
                    PaimonKernel::get().setModSetting(modId, key, opts[idx]);
                    refreshLater();
                }, paimon::ui::Btn::Cyan, 110.f, 0.4f);
                btn->setPosition({cx, cy});
                menu->addChild(btn);
            } else if (s.type == "number" || s.type == "slider") {
                double step = s.step > 0.0 ? s.step : std::max(0.01, (s.maxVal - s.minVal) / 20.0);
                auto* inp = TextInput::create(70.f, s.defaultValue.c_str(), "chatFont.fnt");
                inp->setFilter("0123456789.-");
                inp->setString(curVal);
                inp->setScale(0.75f);
                inp->setPosition({cx, cy});
                inp->setCallback([modId, key](std::string const& txt) {
                    PaimonKernel::get().setModSetting(modId, key, txt);
                });
                content->addChild(inp, 4);
                auto bump = [modId, key, step, refreshLater](double dir) {
                    double v = std::strtod(PaimonKernel::get().getModSetting(modId, key).c_str(), nullptr);
                    PaimonKernel::get().setModSetting(modId, key, fmt::format("{}", v + dir * step));
                    refreshLater();
                };
                auto* minus = paimon::ui::makeButton("-", [bump] { bump(-1.0); }, paimon::ui::Btn::Gray, 0.f, 0.45f);
                minus->setPosition({cx - 45.f, cy});
                menu->addChild(minus);
                auto* plus = paimon::ui::makeButton("+", [bump] { bump(1.0); }, paimon::ui::Btn::Gray, 0.f, 0.45f);
                plus->setPosition({cx + 45.f, cy});
                menu->addChild(plus);
            } else {
                auto* inp = TextInput::create(120.f, s.defaultValue.c_str(), "chatFont.fnt");
                inp->setString(curVal);
                inp->setScale(0.75f);
                inp->setPosition({cx, cy});
                if (s.type == "color") inp->setFilter("#0123456789abcdefABCDEF");
                inp->setCallback([modId, key](std::string const& txt) {
                    PaimonKernel::get().setModSetting(modId, key, txt);
                });
                content->addChild(inp, 4);
                if (s.type == "color") {
                    std::string h = curVal.size() == 7 ? curVal.substr(1) : "FFFFFF";
                    unsigned v = static_cast<unsigned>(std::strtoul(h.c_str(), nullptr, 16));
                    auto* sw = paimon::ui::makeInset({14.f, 14.f}, 255, {static_cast<GLubyte>((v >> 16) & 0xFF), static_cast<GLubyte>((v >> 8) & 0xFF), static_cast<GLubyte>(v & 0xFF)});
                    sw->setPosition({cx - 66.f, cy - 7.f});
                    content->addChild(sw, 3);
                }
            }
            y -= 48.f;
        }
        if (locked) {
            auto* lockLbl = paimon::ui::makeLabel(
                fmt::format(fmt::runtime(tx("{} ajuste(s) bloqueado(s) por el creador.", "{} setting(s) locked by the creator.")), locked).c_str(),
                W - 16.f, 0.26f, paimon::ui::palette::dim);
            lockLbl->setAnchorPoint({0.f, 0.5f});
            lockLbl->setPosition({8.f, y - 4.f});
            content->addChild(lockLbl);
            y -= 18.f;
        }
        auto* resetBtn = paimon::ui::makeButton(tx("Restablecer", "Reset"), [modId, refreshLater] {
            if (auto const* e = PaimonKernel::get().findMod(modId)) {
                auto defs = e->document.settings;
                for (auto const& d : defs) PaimonKernel::get().setModSetting(modId, d.key, d.defaultValue);
            }
            refreshLater();
        }, paimon::ui::Btn::Gray, 0.f, 0.35f);
        resetBtn->setPosition({W - 40.f, totalH - 14.f});
        menu->addChild(resetBtn);
    }

    // Recent console logs
    if (entry->vm && !entry->vm->stats().recentLogs.empty()) {
        auto* logTitle = paimon::ui::makeLabel(tx("Consola en vivo:", "Live console:"), W - 16.f, 0.34f, paimon::ui::palette::info);
        logTitle->setAnchorPoint({0.f, 0.5f});
        logTitle->setPosition({8.f, y - 4.f});
        content->addChild(logTitle);
        y -= 18.f;
        auto const& logs = entry->vm->stats().recentLogs;
        size_t start = logs.size() > 6 ? logs.size() - 6 : 0;
        for (size_t i = start; i < logs.size(); ++i) {
            auto* l = paimon::ui::makeLabel(("> " + logs[i]).c_str(), W - 18.f, 0.28f, paimon::ui::palette::muted);
            l->setAnchorPoint({0.f, 0.5f});
            l->setPosition({10.f, y});
            content->addChild(l);
            y -= 12.f;
        }
    }

    if (resetScroll) {
        m_scroll->moveToTop();
    } else {
        float newMinY = std::min(0.f, 198.f - totalH);
        content->setPositionY(std::clamp(newMinY + savedFromTop, newMinY, 0.f));
    }
}

PaiLangPopup* PaiLangPopup::create(std::string const& title, std::string const& codeText) {
    auto ret = new PaiLangPopup();
    if (ret && ret->init(title, codeText)) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool PaiLangPopup::init(std::string const& title, std::string const& codeText) {
    if (!PaimonPopup::init(420.f, 270.f)) return false;
    paimon::markDynamicPopup(this);
    addCorners();
    setTitle("PaiLang: " + title, "goldFont.fnt", 0.52f);

    auto* bg = paimon::ui::makeInset({390.f, 186.f}, 115);
    bg->setPosition({15.f, 44.f});
    m_mainLayer->addChild(bg, 1);

    auto* scroll = ScrollLayer::create({384.f, 180.f});
    scroll->setAnchorPoint({0.f, 0.f});
    scroll->setPosition({18.f, 47.f});
    scroll->setStealingTouches(true);
    m_mainLayer->addChild(scroll, 2);

    auto* lbl = CCLabelBMFont::create(codeText.c_str(), "chatFont.fnt", 374.f, kCCTextAlignmentLeft);
    lbl->setScale(0.62f);
    lbl->setAnchorPoint({0.f, 1.f});
    lbl->setColor({195, 240, 255});
    float h = std::max(180.f, lbl->getScaledContentSize().height + 16.f);
    scroll->m_contentLayer->setContentSize({384.f, h});
    lbl->setPosition({4.f, h - 6.f});
    scroll->m_contentLayer->addChild(lbl);
    scroll->moveToTop();

    auto* menu = paimon::ui::makeZeroMenu();
    m_mainLayer->addChild(menu, 5);
    auto* copyBtn = paimon::ui::makeButton(tx("Copiar codigo", "Copy code"), [codeText] {
        geode::utils::clipboard::write(codeText);
        PaimonNotify::show(tx("Codigo PaiLang copiado al portapapeles.", "PaiLang code copied to clipboard."), NotificationIcon::Success);
    }, paimon::ui::Btn::Cyan, 120.f, 0.55f);
    copyBtn->setPosition({210.f, 24.f});
    menu->addChild(copyBtn);
    return true;
}

} // namespace paimon::mods
