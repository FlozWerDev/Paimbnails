#include "RequestQueueToolsPopup.hpp"

#include "../TwitchRequestManager.hpp"
#include "../../transitions/services/TransitionManager.hpp"
#include "../../../ui/PaiConfigKit.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/Localization.hpp"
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

namespace {
using paimon::loc::tx;
}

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
    setTitle(tx("Cola y carga manual", "Queue & Manual Add"));
    addCorners();
    paimon::markDynamicPopup(this);
    addInfoButton(tx("Cola y carga manual", "Queue & Manual Add"),
        tx("<cg>Agregar:</c> mete un nivel manual con ID, descripcion y video opcionales "
        "en la cola que elijas. Funciona incluso con los chats en pausa.\n\n"
        "<cj>Herramientas:</c> abre todos los niveles pendientes directamente en el buscador "
        "nativo de GD, mezcla la cola, copia IDs o limpia los ya revisados.",
        "<cg>Add:</c> manually insert a level with optional ID, description, and video "
        "into any queue. Works even while chats are paused.\n\n"
        "<cj>Tools:</c> open all pending levels directly in GD's native search, "
        "shuffle the queue, copy IDs, or clear reviewed requests."));

    auto& manager = TwitchRequestManager::get();
    m_queue = manager.selectedQueue();
    m_queueOptions = manager.queueNames();
    m_targetQueue = m_queue.empty() ? "General" : m_queue;

    auto const content = m_mainLayer->getContentSize();
    float const center = content.width / 2.f;
    float const inner = content.width - 32.f;

    m_tab = toolsTab ? 1 : 0;
    auto* tabs = kit::makeTabBar(inner, {tx("Agregar nivel", "Add level"), tx("Herramientas", "Tools")}, m_tab, [this](int idx) {
        selectTab(idx);
    });
    if (tabs) {
        tabs->setPosition({16.f, content.height - 62.f});
        m_mainLayer->addChild(tabs, 5);
    }

    auto const queueTitleText = m_queue.empty()
        ? std::string(tx("Vista: Todas las colas", "View: All queues"))
        : (std::string(tx("Cola activa: ", "Active queue: ")) + m_queue);
    auto* queueTitle = ui::makeLabel(queueTitleText.c_str(), inner, 0.36f, ui::palette::gold);
    queueTitle->setPosition({center, content.height - 76.f});
    m_mainLayer->addChild(queueTitle);

    m_status = CCLabelBMFont::create(
        toolsTab ? tx("Acciones sobre la vista actual", "Actions for the current view")
                 : tx("Acepta pedidos manuales aunque el chat este pausado", "Accepts manual requests even when chat is paused"),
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

    addLbl(tx("ID del nivel + nota o link opcional", "Level ID + optional note or link"), content.height - 98.f);
    m_requestInput = TextInput::create(inner, tx("123456 nivel divertido https://...", "123456 fun level https://..."), "chatFont.fnt");
    if (m_requestInput) {
        ui::enableUnicodeTextInput(m_requestInput, CommonFilter::Text);
        m_requestInput->setMaxCharCount(1400);
        m_requestInput->setPosition({center, content.height - 120.f});
        m_addTab->addChild(m_requestInput);
    }

    addLbl(tx("Quien lo pide (opcional)", "Requester (optional)"), content.height - 144.f);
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
            tx("Cola destino", "Target queue"),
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

    if (auto* addBtn = ui::makeButton(tx("Agregar a la cola", "Add to queue"), [this] { addManualRequest(); },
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

    place(tx("Abrir pendientes en GD", "Open pending in GD"), center, 168.f, inner - 24.f, ui::Btn::Green,
        [this] { openPendingInGD(); });
    place(tx("Mezclar pendientes", "Shuffle pending"), center - 86.f, 126.f, 164.f, ui::Btn::Cyan,
        [this] { shufflePending(); });
    place(tx("Copiar IDs pendientes", "Copy pending IDs"), center + 86.f, 126.f, 164.f, ui::Btn::Cyan,
        [this] { copyPendingIDs(); });
    place(tx("Limpiar revisados", "Clear reviewed"), center - 86.f, 76.f, 164.f, ui::Btn::Gray,
        [this] { confirmRemoveReviewed(); });
    place(tx("Vaciar cola", "Clear queue"), center + 86.f, 76.f, 164.f, ui::Btn::Red,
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
    PaimonNotify::show(tx("La cola cambio; vuelve a abrir Herramientas", "Queue changed; reopen Tools"), NotificationIcon::Info);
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
        showStatus(std::string(tx("Nivel agregado a ", "Level added to ")) + m_targetQueue, true);
        return;
    }
    if (error == "duplicate") showStatus(std::string(tx("Ese nivel ya esta en ", "That level is already in ")) + m_targetQueue, false);
    else if (error == "full") showStatus(tx("Cola llena; limpia los revisados para liberar espacio", "Queue full; clear reviewed requests to free space"), false);
    else if (error == "filtered") showStatus(tx("El nivel no pasa los filtros actuales", "Level does not pass current filters"), false);
    else if (error == "blocked") showStatus(tx("Ese nivel o usuario esta en la lista de bloqueados", "That level or user is on the blocklist"), false);
    else showStatus(tx("Escribe una ID valida al inicio (ejemplo: 123456)", "Enter a valid ID first (example: 123456)"), false);
}

void RequestQueueToolsPopup::openPendingInGD() {
    auto const ids = TwitchRequestManager::get().pendingLevelIDs();
    if (ids.empty()) {
        showStatus(tx("No hay niveles pendientes para abrir", "No pending levels to open"), false);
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
    showStatus(tx("No se pudo abrir la lista en GD", "Could not open list in GD"), false);
}

void RequestQueueToolsPopup::shufflePending() {
    if (!queueStillSelected()) return;
    size_t const count = TwitchRequestManager::get().shufflePending();
    if (count < 2) {
        showStatus(tx("Necesitas al menos 2 pedidos pendientes sin fijar", "Need at least 2 unpinned pending requests"), false);
        return;
    }
    showStatus(fmt::format(fmt::runtime(tx("{} pedidos pendientes mezclados", "Shuffled {} pending requests")), count), true);
}

void RequestQueueToolsPopup::copyPendingIDs() {
    if (!queueStillSelected()) return;
    auto const ids = TwitchRequestManager::get().pendingLevelIDs();
    if (ids.empty()) {
        showStatus(tx("No hay IDs pendientes en esta cola", "No pending IDs in this queue"), false);
        return;
    }
    std::string text;
    for (int id : ids) {
        if (!text.empty()) text += '\n';
        text += std::to_string(id);
    }
    if (!geode::utils::clipboard::write(text)) {
        showStatus(tx("No se pudieron copiar los IDs", "Could not copy IDs"), false);
        return;
    }
    showStatus(fmt::format(fmt::runtime(tx("{} IDs pendientes copiados", "Copied {} pending IDs")), ids.size()), true);
}

void RequestQueueToolsPopup::confirmRemoveReviewed() {
    if (!queueStillSelected()) return;
    auto const count = TwitchRequestManager::get().reviewedCount();
    if (count == 0) {
        showStatus(tx("No hay requests revisados para limpiar", "No reviewed requests to clear"), false);
        return;
    }
    Ref<RequestQueueToolsPopup> self = this;
    auto* popup = geode::createQuickPopup(
        tx("Limpiar revisados", "Clear reviewed"),
        fmt::format(fmt::runtime(tx("Eliminar <cy>{}</c> requests revisados de <cy>{}</c>?\n"
                    "Los pendientes se conservan.",
                    "Delete <cy>{}</c> reviewed requests from <cy>{}</c>?\n"
                    "Pending ones are kept.")),
            count, m_queue.empty() ? std::string(tx("todas las colas", "all queues")) : m_queue),
        tx("Cancelar", "Cancel"), tx("Limpiar", "Clear"),
        [self](auto*, bool confirmed) {
            if (!confirmed || !self->getParent() || !self->queueStillSelected()) return;
            auto const removed = TwitchRequestManager::get().removeReviewed();
            self->showStatus(fmt::format(fmt::runtime(tx("{} requests revisados eliminados", "Removed {} reviewed requests")), removed), true);
        },
        false
    );
    kit::showAbove(popup, this);
}

void RequestQueueToolsPopup::confirmClearQueue() {
    if (!queueStillSelected()) return;
    if (TwitchRequestManager::get().selectedRequestCount() == 0) {
        showStatus(tx("La cola ya esta vacia", "The queue is already empty"), false);
        return;
    }
    Ref<RequestQueueToolsPopup> self = this;
    auto* popup = geode::createQuickPopup(
        tx("Vaciar requests", "Clear requests"),
        m_queue.empty()
            ? std::string(tx("Eliminar <cr>todos</c> los niveles de todas las colas?", "Delete <cr>all</c> levels from all queues?"))
            : fmt::format(fmt::runtime(tx("Eliminar los niveles de la cola <cy>{}</c>?", "Delete all levels from queue <cy>{}</c>?")), m_queue),
        tx("Cancelar", "Cancel"), tx("Vaciar", "Clear"),
        [self](auto*, bool confirmed) {
            if (!confirmed || !self->getParent() || !self->queueStillSelected()) return;
            TwitchRequestManager::get().clear();
            self->showStatus(tx("Cola vaciada", "Queue cleared"), true);
        },
        false
    );
    kit::showAbove(popup, this);
}

} // namespace paimon::twitch
