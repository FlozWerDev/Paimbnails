#include "../../../ui/PaimonPopup.hpp"
#include "RequestSourcesPopup.hpp"

#include "../TwitchRequestManager.hpp"
#include "../../../ui/PaiConfigKit.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/UnicodeLabel.hpp"

#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/ui/TextInput.hpp>

#include <algorithm>
#include <vector>

using namespace geode::prelude;
namespace kit = paimon::configkit;
namespace ui = paimon::ui;

namespace paimon::twitch {

namespace {

using paimon::loc::tx;

constexpr ccColor3B kAccent = {166, 112, 255};

void addCaption(CCNode* parent, char const* text, CCPoint position) {
    auto* label = ui::makeLabel(text, 340.f, 0.34f, kit::kDescColor);
    label->setAnchorPoint({0.f, 0.5f});
    label->setPosition(position);
    parent->addChild(label);
}

class RequestQueuePopup final : public PaimonPopup {
public:
    static RequestQueuePopup* create(std::string const& title, std::string const& value,
        std::function<void(std::string)> callback) {
        auto* popup = new RequestQueuePopup;
        if (popup->init(title, value, std::move(callback))) {
            popup->autorelease();
            return popup;
        }
        delete popup;
        return nullptr;
    }

private:
    ~RequestQueuePopup() override {
        ui::detachGeodeTextInputsRecursive(this);
    }

    bool init(std::string const& title, std::string const& value,
        std::function<void(std::string)> callback) {
        if (!PaimonPopup::init(330.f, 175.f)) return false;
        setTitle(title.c_str());
        addCorners();
        paimon::markDynamicPopup(this);
        m_actions = ui::makeZeroMenu("request-queue-name-menu");
        m_actions->setTouchPriority(CCDirector::get()->getTouchDispatcher()->getTargetPrio() - 2);
        m_mainLayer->addChild(m_actions, 5);
        m_callback = std::move(callback);
        m_input = TextInput::create(284.f, "General", "chatFont.fnt");
        if (!m_input) return false;
        ui::enableUnicodeTextInput(m_input, CommonFilter::Text);
        m_input->setMaxCharCount(48);
        m_input->setString(value);
        m_input->setPosition({165.f, 102.f});
        m_mainLayer->addChild(m_input);
        auto* hint = kit::makeHint(284.f, tx("El mismo nombre agrupa varios comandos, canjes o plataformas.", "The same name groups multiple commands, redeems, or platforms."));
        hint->setPosition({23.f, 52.f});
        m_mainLayer->addChild(hint);
        if (auto* btn = ui::makeButton(tx("Guardar", "Save"), [this] {
                if (m_callback) m_callback(normalizeQueueName(m_input->getString()));
                onClose(nullptr);
            }, ui::Btn::Green, 130.f, 0.7f)) {
            btn->setPosition({165.f, 26.f});
            m_actions->addChild(btn);
        }
        return true;
    }

    CCMenu* m_actions = nullptr;
    TextInput* m_input = nullptr;
    std::function<void(std::string)> m_callback;
};

class RequestRoutePopup final : public PaimonPopup {
public:
    static RequestRoutePopup* create(RequestRoute route, size_t index, std::function<void()> callback) {
        auto* popup = new RequestRoutePopup;
        if (popup->init(std::move(route), index, std::move(callback))) {
            popup->autorelease();
            return popup;
        }
        delete popup;
        return nullptr;
    }

private:
    ~RequestRoutePopup() override {
        ui::detachGeodeTextInputsRecursive(this);
    }

    bool init(RequestRoute route, size_t index, std::function<void()> callback) {
        if (!PaimonPopup::init(410.f, 318.f)) return false;
        m_route = std::move(route);
        m_index = index;
        m_callback = std::move(callback);
        setTitle(m_route.reward ? tx("Vincular canje de Twitch", "Link Twitch Redeem") : tx("Destino de un comando", "Command Destination"));
        addCorners();
        addInfoButton(m_route.reward ? tx("Vincular canje de Twitch", "Link Twitch Redeem") : tx("Destino de un comando", "Command Destination"),
            m_route.reward
                ? tx("Activa <cy>Pedir texto</c> en el canje de Twitch. El espectador escribe: "
                  "ID descripcion. Usa <cg>Detectar siguiente</c> y haz el canje, o pega su "
                  "ID a mano. El mod no confirma ni reembolsa puntos.",
                  "Enable <cy>Require viewer to enter text</c> on the Twitch redeem. Viewers write: "
                  "ID description. Use <cg>Detect next</c> and redeem it, or paste its "
                  "ID manually. The mod does not confirm or refund points.")
                : tx("Manda un comando a una cola concreta. Ejemplo: <cy>!req</c> a General y "
                  "<cy>!vip</c> a Prioridad. Una regla con plataforma concreta gana a la de "
                  "Todos. El comando se acepta aunque no este en la lista del chat.",
                  "Send a command to a specific queue. Example: <cy>!req</c> to General and "
                  "<cy>!vip</c> to Priority. A platform-specific rule overrides All. "
                  "The command is accepted even if it is not in the chat command list."));
        paimon::markDynamicPopup(this);
        m_actions = ui::makeZeroMenu("request-route-actions");
        m_actions->setTouchPriority(CCDirector::get()->getTouchDispatcher()->getTargetPrio() - 2);
        m_mainLayer->addChild(m_actions, 5);

        float const center = 205.f;
        if (!m_route.reward) {
            std::vector<std::string> platforms{tx("Todos", "All"), "Twitch", "YouTube", "Kick", "TikTok"};
            int selected = m_route.platform == "*" ? 0 : static_cast<int>(platformFromKey(m_route.platform)) + 1;
            auto* selector = kit::makeSelectRow(366.f, tx("Plataforma", "Platform"), tx("Una regla especifica tiene prioridad.", "A specific rule takes priority."),
                platforms, selected, [this](int value) {
                    m_route.platform = value == 0 ? "*" : platformKey(platformFromIndex(value - 1));
                });
            selector->setPosition({22.f, 224.f});
            m_mainLayer->addChild(selector);
        } else {
            if (auto* lastBtn = ui::makeButton(tx("Ultimo canje", "Last redeem"), [this] { useLastReward(); },
                    ui::Btn::Cyan, 150.f, 0.68f)) {
                lastBtn->setPosition({116.f, 250.f});
                m_actions->addChild(lastBtn);
            }
            if (auto* detBtn = ui::makeButton(tx("Detectar siguiente", "Detect next"), [this] {
                    m_captureRevision = TwitchRequestManager::get().rewardDetectionRevision();
                    m_capturing = true;
                    m_hint->setString(tx("Haz un canje con texto en el canal conectado; se vinculara su ID.", "Redeem a text reward in the connected channel; its ID will be linked."));
                }, ui::Btn::Cyan, 180.f, 0.68f)) {
                detBtn->setPosition({292.f, 250.f});
                m_actions->addChild(detBtn);
            }
        }

        auto input = [this](char const* caption, char const* placeholder, std::string const& value,
            float y, int limit) {
            addCaption(m_mainLayer, caption, {22.f, y + 20.f});
            auto* field = TextInput::create(366.f, placeholder, "chatFont.fnt");
            if (!field) return static_cast<TextInput*>(nullptr);
            ui::enableUnicodeTextInput(field, CommonFilter::Text);
            field->setMaxCharCount(limit);
            field->setString(value);
            field->setPosition({205.f, y});
            m_mainLayer->addChild(field);
            return field;
        };
        m_key = input(m_route.reward ? tx("ID del canje", "Redeem ID") : tx("Comando", "Command"),
            m_route.reward ? tx("UUID del canje", "Redeem UUID") : "!req",
            m_route.key, 188.f, 80);
        m_name = input(tx("Nombre para reconocerlo (opcional)", "Label to recognize it (optional)"),
            tx("Prioridad, VIP...", "Priority, VIP..."), m_route.name, 138.f, 48);
        m_queue = input(tx("Cola de destino", "Target queue"), "General", m_route.queue, 88.f, 48);

        if (!m_key || !m_name || !m_queue) return false;

        m_hint = CCLabelBMFont::create(m_route.reward
            ? tx("Activa Pedir texto en Twitch. El espectador escribe: ID descripcion.", "Enable Require text in Twitch. Viewers write: ID description.")
            : tx("El comando tambien se acepta si no esta en la lista del chat.", "The command is also accepted if not in the chat list."),
            "chatFont.fnt", 366.f / 0.36f, kCCTextAlignmentCenter);
        m_hint->setScale(0.36f);
        m_hint->setColor(kit::kDescColor);
        m_hint->setPosition({center, 52.f});
        m_mainLayer->addChild(m_hint);

        if (auto* saveBtn = ui::makeButton(tx("Guardar", "Save"), [this] { save(); }, ui::Btn::Green, 132.f, 0.68f)) {
            saveBtn->setPosition({m_index == SIZE_MAX ? center : 132.f, 24.f});
            m_actions->addChild(saveBtn);
        }
        if (m_index != SIZE_MAX) {
            if (auto* delBtn = ui::makeButton(tx("Eliminar regla", "Delete rule"), [this] {
                    auto& manager = TwitchRequestManager::get();
                    auto config = manager.routing();
                    if (m_index < config.routes.size()) {
                        config.routes.erase(config.routes.begin() + static_cast<std::ptrdiff_t>(m_index));
                    }
                    manager.setRouting(std::move(config));
                    if (m_callback) m_callback();
                    onClose(nullptr);
                }, ui::Btn::Red, 146.f, 0.68f)) {
                delBtn->setPosition({278.f, 24.f});
                m_actions->addChild(delBtn);
            }
        }
        scheduleUpdate();
        return true;
    }

    void useLastReward() {
        auto const& id = TwitchRequestManager::get().lastRewardID();
        if (id.empty()) {
            PaimonNotify::show(tx("Conecta Twitch y haz un canje que pida texto", "Connect Twitch and redeem a reward that asks for text"), NotificationIcon::Info);
            return;
        }
        if (m_key) m_key->setString(id);
        m_capturing = false;
        if (m_hint) m_hint->setString(tx("Canje detectado. Elige un nombre y su cola de destino.", "Redeem detected. Choose a name and target queue."));
    }

    void update(float) override {
        if (m_capturing && m_captureRevision != TwitchRequestManager::get().rewardDetectionRevision()) {
            useLastReward();
        }
    }

    void save() {
        m_route.key = std::string(m_key->getString());
        m_route.name = std::string(m_name->getString());
        m_route.queue = std::string(m_queue->getString());
        if (!normalizeRoute(m_route)) {
            PaimonNotify::show(m_route.reward
                ? tx("Usa un ID de canje valido o detectalo desde Twitch", "Enter a valid redeem ID or detect it from Twitch")
                : tx("Escribe un solo comando, por ejemplo !req", "Enter a single command, e.g. !req"), NotificationIcon::Warning);
            return;
        }
        auto& manager = TwitchRequestManager::get();
        auto config = manager.routing();

        // Update in-place if possible so rule order is preserved.
        size_t duplicateIdx = SIZE_MAX;
        for (size_t i = 0; i < config.routes.size(); ++i) {
            if (i == m_index) continue;
            auto const& r = config.routes[i];
            if (r.platform == m_route.platform && r.reward == m_route.reward && r.key == m_route.key) {
                duplicateIdx = i;
                break;
            }
        }
        if (m_index < config.routes.size()) {
            config.routes[m_index] = m_route;
            if (duplicateIdx != SIZE_MAX) {
                config.routes.erase(config.routes.begin() + static_cast<std::ptrdiff_t>(duplicateIdx));
            }
        } else if (duplicateIdx != SIZE_MAX) {
            config.routes[duplicateIdx] = m_route;
        } else {
            if (config.routes.size() >= 64) {
                PaimonNotify::show(tx("Limite de 64 reglas; edita o elimina una", "Limit of 64 rules; edit or delete one"), NotificationIcon::Warning);
                return;
            }
            config.routes.push_back(m_route);
        }

        manager.setRouting(std::move(config));
        if (m_callback) m_callback();
        onClose(nullptr);
    }

    CCMenu* m_actions = nullptr;
    RequestRoute m_route;
    size_t m_index = SIZE_MAX;
    TextInput* m_key = nullptr;
    TextInput* m_name = nullptr;
    TextInput* m_queue = nullptr;
    CCLabelBMFont* m_hint = nullptr;
    std::function<void()> m_callback;
    uint64_t m_captureRevision = 0;
    bool m_capturing = false;
};

class RequestQueueSelectorPopup final : public PaimonPopup {
public:
    static RequestQueueSelectorPopup* create() {
        auto* popup = new RequestQueueSelectorPopup;
        if (popup->init()) {
            popup->autorelease();
            return popup;
        }
        delete popup;
        return nullptr;
    }

private:
    bool init() override {
        if (!PaimonPopup::init(370.f, 290.f)) return false;
        setTitle(tx("Elegir cola", "Choose Queue"));
        addCorners();
        paimon::markDynamicPopup(this);

        auto* menu = ui::makeZeroMenu("queue-selector-footer");
        menu->setTouchPriority(CCDirector::get()->getTouchDispatcher()->getTargetPrio() - 2);
        m_mainLayer->addChild(menu, 5);
        if (auto* newBtn = ui::makeButton(tx("+ Nueva cola", "+ New queue"), [this] { createNewQueue(); },
                ui::Btn::Cyan, 140.f, 0.65f)) {
            newBtn->setPosition({185.f, 22.f});
            menu->addChild(newBtn);
        }

        rebuild();
        scheduleUpdate();
        return true;
    }

    void rebuild() {
        if (m_scroll) {
            m_scroll->removeFromParent();
            m_scroll = nullptr;
        }
        m_wheelTargetSet = false;

        auto& manager = TwitchRequestManager::get();
        auto names = manager.queueNames();
        names.insert(names.begin(), "");
        auto const requests = manager.requests();
        std::vector<CCNode*> rows;
        for (auto const& name : names) {
            size_t count = 0;
            size_t pending = 0;
            for (auto const& request : requests) {
                if (!name.empty() && request.queue != name) continue;
                ++count;
                if (!request.played) ++pending;
            }
            bool const active = manager.selectedQueue() == name;
            auto description = fmt::format(fmt::runtime(tx("{} pendientes / {} total", "{} pending / {} total")), pending, count);
            rows.push_back(kit::makeButtonRow(
                346.f,
                name.empty() ? tx("Todas las colas", "All queues") : name.c_str(),
                description.c_str(),
                active ? tx("Actual", "Current") : tx("Elegir", "Select"),
                [this, name] {
                    TwitchRequestManager::get().selectQueue(name);
                    onClose(nullptr);
                },
                active ? ui::Btn::Gray : ui::Btn::Green));
        }
        m_scroll = kit::makeScrollStack({346.f, 206.f}, rows, 6.f);
        if (m_scroll) {
            m_scroll->setPosition({12.f, 42.f});
            m_mainLayer->addChild(m_scroll);
        }
    }

    void createNewQueue() {
        Ref<RequestQueueSelectorPopup> self = this;
        auto* popup = RequestQueuePopup::create(tx("Nueva cola", "New queue"), "", [self](std::string name) {
            TwitchRequestManager::get().selectQueue(std::move(name));
            if (self && self->getParent()) self->onClose(nullptr);
        });
        kit::showAbove(popup, this);
    }

    void update(float dt) override {
        if (!kit::hasPopupAbove(this)) {
            kit::stepWheelScroll(m_scroll, m_wheelTargetY, m_wheelTargetSet, dt);
        }
    }

    bool scrollWheel(float x, float y) override {
        if (kit::hasPopupAbove(this)) return false;
        if (kit::queueWheelScroll(m_scroll, x, y, m_wheelTargetY, m_wheelTargetSet)) return true;
        return PaimonPopup::scrollWheel(x, y);
    }

    ScrollLayer* m_scroll = nullptr;
    float m_wheelTargetY = 0.f;
    bool m_wheelTargetSet = false;
};

} // namespace

Popup* createRequestQueueSelector() {
    return RequestQueueSelectorPopup::create();
}

RequestSourcesPopup* RequestSourcesPopup::create() {
    auto* popup = new RequestSourcesPopup;
    if (popup->init()) {
        popup->autorelease();
        return popup;
    }
    delete popup;
    return nullptr;
}

bool RequestSourcesPopup::init() {
    if (!PaimonPopup::init(440.f, 305.f)) return false;
    setTitle(tx("Origenes, colas y rutas", "Sources, Queues & Routes"));
    addCorners();
    addInfoButton(tx("Origenes, colas y rutas", "Sources, Queues & Routes"),
        tx("Configura de donde llegan los requests y a que cola van.\n\n"
        "<cg>Plataformas:</c> define la cola predeterminada y si acepta comandos de chat.\n"
        "<cj>Comandos:</c> envia comandos especificos (ej. !vip) a una cola distinta.\n"
        "<co>Puntos Twitch:</c> vincula canjes que pidan texto a una cola concreta.",
        "Configure where requests arrive from and which queue they enter.\n\n"
        "<cg>Platforms:</c> set the default queue and whether chat commands are accepted.\n"
        "<cj>Commands:</c> route specific commands (e.g. !vip) to a different queue.\n"
        "<co>Twitch Points:</c> link text-input redeems to a specific queue."));
    paimon::markDynamicPopup(this);
    m_platform = TwitchRequestManager::get().selected();

    auto const content = m_mainLayer->getContentSize();
    auto* tabs = kit::makeTabBar(content.width - 24.f,
        {tx("Plataformas", "Platforms"), tx("Comandos", "Commands"), tx("Puntos Twitch", "Twitch Points")}, m_tab, [this](int idx) {
            m_tab = idx;
            scheduleRebuild();
        });
    if (tabs) {
        tabs->setPosition({12.f, content.height - 62.f});
        m_mainLayer->addChild(tabs, 5);
    }

    m_status = CCLabelBMFont::create("", "chatFont.fnt");
    m_status->setPosition({content.width / 2.f, content.height - 72.f});
    m_mainLayer->addChild(m_status, 3);

    rebuild();
    scheduleUpdate();
    return true;
}

void RequestSourcesPopup::scheduleRebuild() {
    Ref<RequestSourcesPopup> self = this;
    Loader::get()->queueInMainThread([self] {
        if (self && self->getParent()) self->rebuild();
    });
}

void RequestSourcesPopup::rebuild() {
    if (m_scroll) m_scroll->removeFromParent();
    m_scroll = nullptr;
    m_wheelTargetSet = false;

    auto& manager = TwitchRequestManager::get();
    auto const& config = manager.routing();
    auto const& platform = config.platforms[static_cast<size_t>(m_platform)];
    constexpr float width = 416.f;
    float const inner = kit::cardInnerWidth(width);
    std::vector<CCNode*> items;

    if (m_tab == 0) {
        std::vector<CCNode*> sourceRows;
        sourceRows.push_back(kit::makeSelectRow(inner, tx("Origen", "Source"), tx("Configura cada chat o tu pagina web.", "Configure each chat or your web page."),
            {"Twitch", "YouTube", "Kick", "TikTok", "Web"}, static_cast<int>(m_platform), [this](int value) {
                m_platform = platformFromIndex(value);
                scheduleRebuild();
            }));
        if (m_platform != Platform::Web) {
            sourceRows.push_back(kit::makeToggleRow(inner,
                tx("Aceptar comandos en chat", "Accept chat commands"), tx("Apagalo en Twitch para recibir solo canjes vinculados.", "Turn off on Twitch to only accept linked redeems."),
                platform.commandsEnabled, [this](bool value) {
                    auto& mgr = TwitchRequestManager::get();
                    auto cfg = mgr.routing();
                    cfg.platforms[static_cast<size_t>(m_platform)].commandsEnabled = value;
                    mgr.setRouting(std::move(cfg));
                }));
        }
        sourceRows.push_back(kit::makeButtonRow(inner, tx("Cola predeterminada", "Default queue"), platform.queue.c_str(),
            tx("Elegir", "Select"), [this] { editQueue(); }));
        items.push_back(kit::makeCard(width, tx("Ajustes por plataforma", "Platform Settings"), kAccent, sourceRows));

        std::vector<CCNode*> summaryRows;
        for (int i = 0; i < kSelectableCount; ++i) {
            auto p = platformFromIndex(i);
            auto const& pc = config.platforms[static_cast<size_t>(p)];
            summaryRows.push_back(kit::makeHint(inner,
                fmt::format(fmt::runtime(tx("{}: cola \"{}\"  {}", "{}: queue \"{}\"  {}")), platformName(p), pc.queue,
                    p == Platform::Web ? tx("(pagina web)", "(web page)")
                        : (pc.commandsEnabled ? tx("(comandos activos)", "(commands active)") : tx("(solo canjes/manual)", "(redeems/manual only)"))).c_str()));
        }
        items.push_back(kit::makeCard(width, tx("Resumen actual", "Current Summary"), {115, 215, 255}, summaryRows));
    } else if (m_tab == 1) {
        items.push_back(kit::makeCard(width, tx("Rutas por comando", "Command Routes"), {115, 215, 255}, {
            kit::makeButtonRow(inner, tx("Agregar destino de comando", "Add command destination"),
                tx("Ejemplo: !req a General y !vip a Prioridad.", "Example: !req to General and !vip to Priority."), tx("Agregar", "Add"),
                [this] { editRoute(false); }),
        }));
        std::vector<CCNode*> cmdRows;
        for (size_t index = 0; index < config.routes.size(); ++index) {
            auto const& route = config.routes[index];
            if (route.reward) continue;
            auto title = route.name.empty() ? route.key : route.name;
            auto description = fmt::format("{} / {} -> {}", route.platform == "*" ? tx("Todos", "All") : route.platform.c_str(),
                route.key, route.queue);
            cmdRows.push_back(kit::makeButtonRow(inner, title.c_str(), description.c_str(), tx("Editar", "Edit"),
                [this, index] { editRoute(false, index); }, ui::Btn::Cyan));
        }
        if (cmdRows.empty()) {
            cmdRows.push_back(kit::makeHint(inner,
                tx("No hay rutas de comandos creadas. Todo comando ira a la cola de cada plataforma.", "No command routes created. Every command will go to each platform's queue.")));
        }
        items.push_back(kit::makeCard(width, tx("Comandos configurados", "Configured Commands"), kAccent, cmdRows));
    } else {
        items.push_back(kit::makeCard(width, tx("Puntos de Twitch", "Twitch Points"), {255, 205, 61}, {
            kit::makeToggleRow(inner, tx("Aceptar canjes vinculados", "Accept linked redeems"),
                tx("Cada canje se identifica por su ID y pide texto al espectador.", "Each redeem is identified by its ID and asks the viewer for text."),
                config.pointsEnabled, [](bool value) {
                    auto& mgr = TwitchRequestManager::get();
                    auto cfg = mgr.routing();
                    cfg.pointsEnabled = value;
                    mgr.setRouting(std::move(cfg));
                }),
            kit::makeButtonRow(inner, tx("Vincular un canje", "Link a redeem"),
                tx("Detecta el canje desde el chat y elige su cola.", "Detect the redeem from chat and choose its queue."), tx("Vincular", "Link"),
                [this] { editRoute(true); }),
        }));
        std::vector<CCNode*> rewardRows;
        for (size_t index = 0; index < config.routes.size(); ++index) {
            auto const& route = config.routes[index];
            if (!route.reward) continue;
            auto title = route.name.empty() ? std::string(tx("Canje de Twitch", "Twitch Redeem")) : route.name;
            auto description = fmt::format("{} -> {}", route.key, route.queue);
            rewardRows.push_back(kit::makeButtonRow(inner, title.c_str(), description.c_str(), tx("Editar", "Edit"),
                [this, index] { editRoute(true, index); }, ui::Btn::Cyan));
        }
        if (rewardRows.empty()) {
            rewardRows.push_back(kit::makeHint(inner,
                tx("Ningun canje vinculado todavia. Usa 'Vincular' para detectar el ID al canjearlo en tu chat.", "No redeems linked yet. Use 'Link' to detect the ID when redeemed in your chat.")));
        }
        items.push_back(kit::makeCard(width, tx("Canjes vinculados", "Linked Redeems"), kAccent, rewardRows));
    }

    m_scroll = kit::makeScrollStack({width, 204.f}, items);
    if (m_scroll) {
        m_scroll->setPosition({12.f, 10.f});
        m_mainLayer->addChild(m_scroll);
    }
}

void RequestSourcesPopup::editRoute(bool reward, size_t index) {
    auto const& routes = TwitchRequestManager::get().routing().routes;
    RequestRoute route;
    if (index < routes.size()) route = routes[index];
    else {
        route.reward = reward;
        route.platform = reward ? "twitch" : (m_platform == Platform::Web ? "*" : platformKey(m_platform));
        route.queue = reward ? tx("Canjes", "Redeems") : TwitchRequestManager::get().routing().platforms[static_cast<size_t>(m_platform)].queue;
    }
    Ref<RequestSourcesPopup> self = this;
    if (auto* popup = RequestRoutePopup::create(std::move(route), index, [self] {
        if (self && self->getParent()) self->scheduleRebuild();
    })) kit::showAbove(popup, this);
}

void RequestSourcesPopup::editQueue() {
    auto const platform = m_platform;
    auto const& name = TwitchRequestManager::get().routing().platforms[static_cast<size_t>(platform)].queue;
    Ref<RequestSourcesPopup> self = this;
    if (auto* popup = RequestQueuePopup::create(tx("Cola predeterminada", "Default queue"), name, [self, platform](std::string name) {
        auto& manager = TwitchRequestManager::get();
        auto config = manager.routing();
        config.platforms[static_cast<size_t>(platform)].queue = std::move(name);
        manager.setRouting(std::move(config));
        if (self && self->getParent()) self->scheduleRebuild();
    })) kit::showAbove(popup, this);
}

void RequestSourcesPopup::update(float dt) {
    auto const& status = TwitchRequestManager::get().lastIntakeStatus();
    if (m_lastStatus != status && m_status) {
        m_lastStatus = status;
        m_status->setString(status.c_str());
        m_status->limitLabelWidth(410.f, 0.4f, 0.22f);
    }
    if (!kit::hasPopupAbove(this)) {
        kit::stepWheelScroll(m_scroll, m_wheelTargetY, m_wheelTargetSet, dt);
    }
}

bool RequestSourcesPopup::scrollWheel(float x, float y) {
    if (kit::hasPopupAbove(this)) return false;
    if (kit::queueWheelScroll(m_scroll, x, y, m_wheelTargetY, m_wheelTargetSet)) return true;
    return PaimonPopup::scrollWheel(x, y);
}

} // namespace paimon::twitch
