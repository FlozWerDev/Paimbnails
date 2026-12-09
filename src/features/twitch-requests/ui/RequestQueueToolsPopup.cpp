#include "RequestQueueToolsPopup.hpp"

#include "../TwitchRequestManager.hpp"
#include "../../transitions/services/TransitionManager.hpp"
#include "../../../ui/PaiConfigKit.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/UnicodeLabel.hpp"

#include <Geode/binding/GJSearchObject.hpp>
#include <Geode/binding/LevelBrowserLayer.hpp>

#include <algorithm>
#include <memory>

using namespace geode::prelude;
namespace kit = paimon::configkit;
namespace ui = paimon::ui;

namespace paimon::twitch {

RequestQueueToolsPopup* RequestQueueToolsPopup::create(bool toolsTab) {
    auto popup = std::make_unique<RequestQueueToolsPopup>();
    if (!popup->init(toolsTab)) return nullptr;
    popup->autorelease();
    return popup.release();
}

RequestQueueToolsPopup::~RequestQueueToolsPopup() {
    paimon::ui::detachGeodeTextInputsRecursive(this);
}

bool RequestQueueToolsPopup::init(bool toolsTab) {
    if (!PaimonPopup::init(400.f, 290.f)) return false;
    setTitle("Cola y carga manual");
    addCorners();
    paimon::markDynamicPopup(this);
    addInfoButton("Cola y carga manual",
        "<cg>Agregar:</c> mete un nivel manual con ID, descripcion y video opcionales "
        "en la cola que elijas. Funciona incluso con los chats en pausa.\n\n"
        "<cj>Herramientas:</c> abre todos los niveles pendientes directamente en el buscador "
        "nativo de GD, mezcla la cola, copia IDs o limpia los ya revisados.");

    auto& manager = TwitchRequestManager::get();
    m_queue = manager.selectedQueue();
    m_queueOptions = manager.queueNames();
    m_targetQueue = m_queue.empty() ? "General" : m_queue;

    auto const content = m_mainLayer->getContentSize();
    float const center = content.width / 2.f;
    float const inner = content.width - 32.f;

    m_tab = toolsTab ? 1 : 0;
    auto* tabs = kit::makeTabBar(inner, {"Agregar nivel", "Herramientas"}, m_tab, [this](int idx) {
        selectTab(idx);
    });
    if (tabs) {
        tabs->setPosition({16.f, content.height - 62.f});
        m_mainLayer->addChild(tabs, 5);
    }

    auto* queueTitle = ui::makeLabel(
        m_queue.empty() ? "Vista: Todas las colas" : ("Cola activa: " + m_queue).c_str(),
        inner, 0.36f, ui::palette::gold);
    queueTitle->setPosition({center, content.height - 76.f});
    m_mainLayer->addChild(queueTitle);

    m_status = CCLabelBMFont::create(
        toolsTab ? "Acciones sobre la vista actual" : "Acepta pedidos manuales aunque el chat este pausado",
        "chatFont.fnt");
    m_status->setColor(ui::palette::muted);
    m_status->limitLabelWidth(inner, 0.44f, 0.22f);
    m_status->setPosition({center, 18.f});
    m_mainLayer->addChild(m_status, 3);

    buildAddTab(content);
    buildToolsTab(content);
    selectTab(m_tab);
    return true;
}

void RequestQueueToolsPopup::buildAddTab(CCSize content) {
    float const center = content.width / 2.f;
    float const inner = content.width - 36.f;

    m_addTab = CCNode::create();
    m_addTab->setContentSize(content);
    m_mainLayer->addChild(m_addTab, 2);

    auto addLbl = [&](char const* text, float y) {
        auto* lbl = ui::makeLabel(text, inner, 0.34f, ui::palette::muted);
        lbl->setAnchorPoint({0.f, 0.5f});
        lbl->setPosition({18.f, y});
        m_addTab->addChild(lbl);
    };

    addLbl("ID del nivel + nota o link opcional", content.height - 98.f);
    m_requestInput = TextInput::create(inner, "123456 nivel divertido https://...", "chatFont.fnt");
    if (m_requestInput) {
        ui::enableUnicodeTextInput(m_requestInput, CommonFilter::Text);
        m_requestInput->setMaxCharCount(1400);
        m_requestInput->setPosition({center, content.height - 120.f});
        m_addTab->addChild(m_requestInput);
    }

    addLbl("Quien lo pide (opcional)", content.height - 144.f);
    m_requesterInput = TextInput::create(inner, "Streamer", "chatFont.fnt");
    if (m_requesterInput) {
        ui::enableUnicodeTextInput(m_requesterInput, CommonFilter::Text);
        m_requesterInput->setMaxCharCount(64);
        m_requesterInput->setPosition({center, content.height - 166.f});
        m_addTab->addChild(m_requesterInput);
    }

    int selIdx = 0;
    for (size_t i = 0; i < m_queueOptions.size(); ++i) {
        if (m_queueOptions[i] == m_targetQueue) {
            selIdx = static_cast<int>(i);
            break;
        }
    }
    if (auto* targetRow = kit::makeSelectRow(
            inner,
            "Cola destino",
            "",
            m_queueOptions,
            selIdx,
            [this](int idx) {
                if (idx >= 0 && idx < static_cast<int>(m_queueOptions.size())) {
                    m_targetQueue = m_queueOptions[static_cast<size_t>(idx)];
                }
            })) {
        targetRow->setPosition({18.f, 66.f});
        m_addTab->addChild(targetRow);
    }

    m_addMenu = ui::makeZeroMenu("request-add-menu");
    m_addMenu->setTouchPriority(CCDirector::get()->getTouchDispatcher()->getTargetPrio() - 2);
    m_addTab->addChild(m_addMenu, 5);

    if (auto* addBtn = ui::makeButton("Agregar a la cola", [this] { addManualRequest(); },
            ui::Btn::Green, 210.f, 0.72f)) {
        addBtn->setPosition({center, 44.f});
        m_addMenu->addChild(addBtn);
    }
}

void RequestQueueToolsPopup::buildToolsTab(CCSize content) {
    float const center = content.width / 2.f;
    float const inner = content.width - 36.f;

    m_toolsTab = CCNode::create();
    m_toolsTab->setContentSize(content);
    m_mainLayer->addChild(m_toolsTab, 2);

    if (auto* box = ui::makeInset({inner, 162.f}, 90)) {
        box->setPosition({18.f, 34.f});
        m_toolsTab->addChild(box);
    }

    m_toolsMenu = ui::makeZeroMenu("request-tools-menu");
    m_toolsMenu->setTouchPriority(CCDirector::get()->getTouchDispatcher()->getTargetPrio() - 2);
    m_toolsTab->addChild(m_toolsMenu, 5);

    auto place = [&](char const* text, float x, float y, float w, ui::Btn skin, std::function<void()> fn) {
        if (auto* btn = ui::makeButton(text, std::move(fn), skin, w, 0.68f)) {
            btn->setPosition({x, y});
            m_toolsMenu->addChild(btn);
        }
    };

    place("Abrir pendientes en GD", center, 168.f, inner - 24.f, ui::Btn::Green,
        [this] { openPendingInGD(); });
    place("Mezclar pendientes", center - 86.f, 126.f, 164.f, ui::Btn::Cyan,
        [this] { shufflePending(); });
    place("Copiar IDs pendientes", center + 86.f, 126.f, 164.f, ui::Btn::Cyan,
        [this] { copyPendingIDs(); });
    place("Limpiar revisados", center - 86.f, 76.f, 164.f, ui::Btn::Gray,
        [this] { confirmRemoveReviewed(); });
    place("Vaciar cola", center + 86.f, 76.f, 164.f, ui::Btn::Red,
        [this] { confirmClearQueue(); });
}

void RequestQueueToolsPopup::selectTab(int tab) {
    m_tab = (tab == 1) ? 1 : 0;
    if (m_addTab) m_addTab->setVisible(m_tab == 0);
    if (m_toolsTab) m_toolsTab->setVisible(m_tab == 1);
    if (m_addMenu) m_addMenu->setEnabled(m_tab == 0);
    if (m_toolsMenu) m_toolsMenu->setEnabled(m_tab == 1);
    if (m_requestInput) m_requestInput->setEnabled(m_tab == 0);
    if (m_requesterInput) m_requesterInput->setEnabled(m_tab == 0);
}

bool RequestQueueToolsPopup::queueStillSelected() const {
    if (TwitchRequestManager::get().selectedQueue() == m_queue) return true;
    PaimonNotify::show("La cola cambio; vuelve a abrir Herramientas", NotificationIcon::Info);
    return false;
}

void RequestQueueToolsPopup::showStatus(std::string const& text, bool success) {
    if (!m_status) return;
    m_status->setString(text.c_str());
    m_status->setColor(success ? ui::palette::success : ui::palette::danger);
    m_status->limitLabelWidth(m_mainLayer->getContentSize().width - 32.f, 0.44f, 0.22f);
}

void RequestQueueToolsPopup::addManualRequest() {
    if (!queueStillSelected() || !m_requestInput || !m_requesterInput) return;
    auto const error = TwitchRequestManager::get().addManualRequest(
        m_requestInput->getString(), m_requesterInput->getString(), m_targetQueue);
    if (error.empty()) {
        m_requestInput->setString("");
        showStatus("Nivel agregado a " + m_targetQueue, true);
        return;
    }
    if (error == "duplicate") showStatus("Ese nivel ya esta en " + m_targetQueue, false);
    else if (error == "full") showStatus("Cola llena; limpia los revisados para liberar espacio", false);
    else if (error == "filtered") showStatus("El nivel no pasa los filtros actuales", false);
    else if (error == "blocked") showStatus("Ese nivel o usuario esta en la lista de bloqueados", false);
    else showStatus("Escribe una ID valida al inicio (ejemplo: 123456)", false);
}

void RequestQueueToolsPopup::openPendingInGD() {
    auto const ids = TwitchRequestManager::get().pendingLevelIDs();
    if (ids.empty()) {
        showStatus("No hay niveles pendientes para abrir", false);
        return;
    }
    std::string idList;
    size_t const limit = std::min<size_t>(ids.size(), 100);
    for (size_t i = 0; i < limit; ++i) {
        if (i > 0) idList += ",";
        idList += std::to_string(ids[i]);
    }
    if (auto* search = GJSearchObject::create(SearchType::MapPackOnClick, idList)) {
        if (auto* scene = LevelBrowserLayer::scene(search)) {
            this->onClose(nullptr);
            TransitionManager::get().pushScene(scene);
            return;
        }
    }
    showStatus("No se pudo abrir la lista en GD", false);
}

void RequestQueueToolsPopup::shufflePending() {
    if (!queueStillSelected()) return;
    size_t const count = TwitchRequestManager::get().shufflePending();
    if (count < 2) {
        showStatus("Necesitas al menos 2 pedidos pendientes sin fijar", false);
        return;
    }
    showStatus(fmt::format("{} pedidos pendientes mezclados", count), true);
}

void RequestQueueToolsPopup::copyPendingIDs() {
    if (!queueStillSelected()) return;
    auto const ids = TwitchRequestManager::get().pendingLevelIDs();
    if (ids.empty()) {
        showStatus("No hay IDs pendientes en esta cola", false);
        return;
    }
    std::string text;
    for (int id : ids) {
        if (!text.empty()) text += '\n';
        text += std::to_string(id);
    }
    if (!geode::utils::clipboard::write(text)) {
        showStatus("No se pudieron copiar los IDs", false);
        return;
    }
    showStatus(fmt::format("{} IDs pendientes copiados", ids.size()), true);
}

void RequestQueueToolsPopup::confirmRemoveReviewed() {
    if (!queueStillSelected()) return;
    auto const count = TwitchRequestManager::get().reviewedCount();
    if (count == 0) {
        showStatus("No hay requests revisados para limpiar", false);
        return;
    }
    Ref<RequestQueueToolsPopup> self = this;
    auto* popup = geode::createQuickPopup(
        "Limpiar revisados",
        fmt::format("Eliminar <cy>{}</c> requests revisados de <cy>{}</c>?\n"
                    "Los pendientes se conservan.", count, m_queue.empty() ? "todas las colas" : m_queue),
        "Cancelar", "Limpiar",
        [self](auto*, bool confirmed) {
            if (!confirmed || !self->getParent() || !self->queueStillSelected()) return;
            auto const removed = TwitchRequestManager::get().removeReviewed();
            self->showStatus(fmt::format("{} requests revisados eliminados", removed), true);
        },
        false
    );
    kit::showAbove(popup, this);
}

void RequestQueueToolsPopup::confirmClearQueue() {
    if (!queueStillSelected()) return;
    if (TwitchRequestManager::get().selectedRequestCount() == 0) {
        showStatus("La cola ya esta vacia", false);
        return;
    }
    Ref<RequestQueueToolsPopup> self = this;
    auto* popup = geode::createQuickPopup(
        "Vaciar requests",
        m_queue.empty() ? "Eliminar <cr>todos</c> los niveles de todas las colas?"
            : fmt::format("Eliminar los niveles de la cola <cy>{}</c>?", m_queue),
        "Cancelar", "Vaciar",
        [self](auto*, bool confirmed) {
            if (!confirmed || !self->getParent() || !self->queueStillSelected()) return;
            TwitchRequestManager::get().clear();
            self->showStatus("Cola vaciada", true);
        },
        false
    );
    kit::showAbove(popup, this);
}

} // namespace paimon::twitch
