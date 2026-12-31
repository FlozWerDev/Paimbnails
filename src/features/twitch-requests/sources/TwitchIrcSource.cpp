#include "TwitchIrcSource.hpp"

#include "../../../utils/Localization.hpp"
#include "../../../utils/WebSocketClient.hpp"

#include <random>

namespace paimon::twitch {

namespace {

using paimon::loc::tx;

constexpr char const* kHost = "irc-ws.chat.twitch.tv";
// twitch drops us silently when the channel does not exist, so the join gets
// this many seconds to answer with a roomstate before we call it a bad name.
constexpr float kJoinTimeout = 12.f;

std::string anonymousNick() {
    std::random_device device;
    std::mt19937 engine(device());
    std::uniform_int_distribution<int> digits(10000, 99999);
    return "justinfan" + std::to_string(digits(engine));
}

std::string unescapeTag(std::string_view value) {
    std::string result;
    result.reserve(value.size());
    for (size_t i = 0; i < value.size(); ++i) {
        if (value[i] != '\\' || i + 1 >= value.size()) {
            result.push_back(value[i]);
            continue;
        }
        switch (value[++i]) {
            case 's': result.push_back(' '); break;
            case ':': result.push_back(';'); break;
            case 'r': result.push_back('\r'); break;
            case 'n': result.push_back('\n'); break;
            case '\\': result.push_back('\\'); break;
            default: result.push_back(value[i]); break;
        }
    }
    return result;
}

std::string tagValue(std::string_view tags, std::string_view key) {
    size_t start = 0;
    while (start < tags.size()) {
        size_t end = tags.find(';', start);
        if (end == std::string_view::npos) end = tags.size();
        auto tag = tags.substr(start, end - start);
        size_t equal = tag.find('=');
        if (tag.substr(0, equal) == key) {
            return equal == std::string_view::npos
                ? std::string{}
                : unescapeTag(tag.substr(equal + 1));
        }
        start = end + 1;
    }
    return {};
}

} // namespace

TwitchIrcSource::TwitchIrcSource(std::string channel, ChatCallbacks callbacks)
    : ChatSourceBase(std::move(callbacks)), m_channel(std::move(channel)) {}

TwitchIrcSource::~TwitchIrcSource() {
    if (m_socket) m_socket->disconnect();
}

void TwitchIrcSource::start() {
    m_nick = anonymousNick();
    m_buffer.clear();
    m_joined = false;
    status(std::string(tx("Conectando al chat de #", "Connecting to #")) + m_channel + tx("...", " chat..."));

    m_socket = std::make_unique<paimon::net::WebSocketClient>();
    paimon::net::WebSocketClient::Options options;
    options.host = kHost;
    options.label = "Twitch";

    bool const started = m_socket->connect(
        std::move(options),
        [this, life = lifeToken()] {
            if (life.expired()) return;
            onMain([this] { handleOpen(); });
        },
        [this, life = lifeToken()](std::string message) {
            if (life.expired()) return;
            onMain([this, message = std::move(message)]() mutable {
                handleMessage(std::move(message));
            });
        },
        [this, life = lifeToken()](std::string error) {
            if (life.expired()) return;
            onMain([this, error = std::move(error)]() mutable {
                fail(error.empty() ? std::string(tx("Chat desconectado", "Chat disconnected")) : std::move(error));
            });
        }
    );
    if (!started) {
#if defined(GEODE_IS_WINDOWS) || defined(GEODE_IS_ANDROID)
        fail(tx("No se pudo iniciar la conexion al chat de Twitch", "Could not start Twitch chat connection"));
#else
        fail(tx("El chat de Twitch no esta disponible en esta plataforma", "Twitch chat is not available on this platform"));
#endif
        return;
    }

    later(kJoinTimeout, [this] {
        if (stopped() || m_joined) return;
        fail(std::string(tx("No encontramos el canal #", "Could not find channel #")) + m_channel + tx("; revisa el usuario", "; check the username"));
    });
}

void TwitchIrcSource::stop() {
    ChatSourceBase::stop();
    if (m_socket) m_socket->disconnect();
}

bool TwitchIrcSource::isOpen() const {
    return m_socket && m_socket->isOpen();
}

void TwitchIrcSource::handleOpen() {
    if (stopped() || !m_socket) return;
    m_socket->send("CAP REQ :twitch.tv/tags twitch.tv/commands\r\n");
    m_socket->send("PASS SCHMOOPIIE\r\n");
    m_socket->send("NICK " + m_nick + "\r\n");
    m_socket->send("JOIN #" + m_channel + "\r\n");
    status(std::string(tx("Entrando al chat de #", "Joining #")) + m_channel + tx("...", " chat..."));
    schedulePing();
}

void TwitchIrcSource::schedulePing() {
    later(120.f, [this] {
        if (stopped() || !m_socket || !m_socket->isOpen()) return;
        m_socket->send("PING :paimon\r\n");
        schedulePing();
    });
}

void TwitchIrcSource::handleMessage(std::string message) {
    if (stopped()) return;
    m_buffer += message;
    if (m_buffer.size() > 512 * 1024) {
        m_buffer.clear();
        return;
    }

    size_t newline = 0;
    while ((newline = m_buffer.find('\n')) != std::string::npos) {
        std::string line = m_buffer.substr(0, newline);
        m_buffer.erase(0, newline + 1);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        handleLine(line);
        if (stopped()) return;
    }
}

void TwitchIrcSource::handleLine(std::string_view line) {
    if (line.empty()) return;
    if (line.starts_with("PING")) {
        if (m_socket) m_socket->send("PONG" + std::string(line.substr(4)) + "\r\n");
        return;
    }

    // Parse IRC structural parts (@tags :prefix COMMAND params... :trailing)
    // so arbitrary chat/USERNOTICE payloads cannot match server commands by substring.
    std::string_view tags;
    std::string_view rest = line;
    if (rest.front() == '@') {
        size_t sp = rest.find(' ');
        if (sp == std::string_view::npos) return;
        tags = rest.substr(1, sp - 1);
        rest.remove_prefix(sp + 1);
    }
    while (!rest.empty() && rest.front() == ' ') rest.remove_prefix(1);

    std::string_view prefix;
    if (!rest.empty() && rest.front() == ':') {
        size_t sp = rest.find(' ');
        if (sp == std::string_view::npos) return;
        prefix = rest.substr(1, sp - 1);
        rest.remove_prefix(sp + 1);
    }
    while (!rest.empty() && rest.front() == ' ') rest.remove_prefix(1);

    size_t cmdEnd = rest.find(' ');
    std::string_view command = cmdEnd == std::string_view::npos ? rest : rest.substr(0, cmdEnd);
    std::string_view params = cmdEnd == std::string_view::npos ? std::string_view{} : rest.substr(cmdEnd + 1);
    while (!params.empty() && params.front() == ' ') params.remove_prefix(1);

    if (command == "PRIVMSG") {
        size_t msgSep = params.find(" :");
        if (msgSep == std::string_view::npos) return;
        std::string_view target = params.substr(0, msgSep);
        if (target.empty() || target.front() != '#' || target.substr(1) != m_channel) return;

        std::string requester;
        ChatMessage message;
        if (!tags.empty()) {
            requester = tagValue(tags, "display-name");
            message.messageID = tagValue(tags, "id");
            message.userID = tagValue(tags, "user-id");
            message.rewardID = tagValue(tags, "custom-reward-id");
            auto sourceRoom = tagValue(tags, "source-room-id");
            if (!sourceRoom.empty() && sourceRoom != tagValue(tags, "room-id")) return;
        }
        if (requester.empty() && !prefix.empty()) {
            size_t bang = prefix.find('!');
            if (bang != std::string_view::npos) requester = std::string(prefix.substr(0, bang));
        }
        if (requester.empty()) requester = "Twitch";

        std::string_view text = params.substr(msgSep + 2);
        // Unwrap CTCP /me ACTION messages so "!req ..." works with /me too.
        if (text.starts_with("\x01" "ACTION ") && text.size() >= 9 && text.back() == '\x01') {
            text = text.substr(8, text.size() - 9);
        }

        message.requester = std::move(requester);
        message.text = std::string(text);
        deliver(std::move(message));
        return;
    }

    if (command == "RECONNECT") {
        fail(tx("Twitch pidio reconectar", "Twitch requested reconnect"));
        return;
    }

    if (command == "NOTICE") {
        auto msgId = tagValue(tags, "msg-id");
        if (msgId == "msg_channel_suspended" || params.find("msg_channel_suspended") != std::string_view::npos) {
            fail(std::string(tx("El canal #", "Channel #")) + m_channel + tx(" esta suspendido", " is suspended"));
            return;
        }
        if (params.find("authentication failed") != std::string_view::npos) {
            fail(tx("Twitch rechazo la conexion anonima", "Twitch rejected anonymous connection"));
            return;
        }
        return;
    }

    // roomstate only arrives for channels that really exist, so it is what
    // confirms the username. the join echo comes back even for a bad name.
    if (command == "ROOMSTATE") {
        if (params.starts_with('#') && params.substr(1) == m_channel) {
            m_joined = true;
            ready(std::string(tx("Escuchando el chat de #", "Listening to #")) + m_channel + tx("", " chat"));
        }
    }
}

} // namespace paimon::twitch
