#include "QuickInbox.hpp"

#include "../../core/RuntimeLifecycle.hpp"
#include "../../utils/Base64.hpp"
#include "../../utils/GDRobTopCache.hpp"
#include "../../utils/Localization.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/GJAccountManager.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>

using namespace geode::prelude;

namespace paimon::statusdock {

namespace {

constexpr char const* kSecret = "Wmfd2893gb7";

std::vector<std::string> splitKeep(std::string const& text, char sep) {
    std::vector<std::string> out;
    std::string cur;
    out.reserve(8);
    for (char c : text) {
        if (c == sep) {
            out.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    out.push_back(cur);
    return out;
}

int toInt(std::string const& text) {
    return numFromString<int>(text).unwrapOr(0);
}

long long toLong(std::string const& text) {
    return numFromString<long long>(text).unwrapOr(0);
}

std::string formEncode(std::string const& value) {
    static char const* hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(value.size() * 1.2f);
    for (unsigned char c : value) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
            || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 15]);
        }
    }
    return out;
}

std::string decodeField(std::string text) {
    if (text.empty()) return {};
    for (char& c : text) {
        if (c == '-') c = '+';
        else if (c == '_') c = '/';
    }
    while (text.size() % 4) text.push_back('=');
    std::vector<uint8_t> bytes;
    if (!paimon::base64Decode(text, bytes) || bytes.empty()) return {};
    return std::string(bytes.begin(), bytes.end());
}

std::string encodeBody(std::string const& text) {
    std::vector<uint8_t> bytes(text.begin(), text.end());
    std::string out = paimon::base64Encode(bytes);
    for (char& c : out) {
        if (c == '+') c = '-';
        else if (c == '/') c = '_';
    }
    while (!out.empty() && out.back() == '=') out.pop_back();
    return out;
}

std::string stripTags(std::string const& text) {
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '<') {
            auto end = text.find('>', i);
            if (end != std::string::npos && end - i < 16) {
                i = end;
                continue;
            }
        }
        out.push_back(text[i]);
    }
    return out;
}

std::string clip(std::string text, size_t maxChars) {
    if (text.size() <= maxChars) return text;
    text.resize(maxChars);
    text += "...";
    return text;
}

bool spanish() {
    return Localization::get().getLanguage() == Localization::Language::SPANISH;
}

char const* tx(char const* es, char const* en) {
    return spanish() ? es : en;
}

std::string systemLine(std::string const& decoded) {
    auto parts = splitKeep(decoded, ',');
    if (parts.empty()) return tx("Aviso", "Notice");
    int type = toInt(parts[0]);
    std::string a = parts.size() > 2 ? parts[2] : "";
    std::string b = parts.size() > 4 ? parts[4] : "";
    switch (type) {
        case 2: return b.empty() ? tx("Alguien se unio", "Someone joined") : b + tx(" se unio", " joined");
        case 3: return a.empty() ? tx("Alguien salio", "Someone left") : a + tx(" salio", " left");
        case 4: return b.empty() ? tx("Alguien fue expulsado", "Someone was removed") : b + tx(" fue expulsado", " was removed");
        case 5: return tx("El grupo tiene dueno nuevo", "The group has a new owner");
        case 6: return b.empty() ? tx("Invitacion enviada", "Invite sent") : b + tx(" fue invitado", " was invited");
        case 7: return tx("Cambiaron la descripcion", "Description changed");
        case 8: return tx("Cambiaron el nombre", "Name changed");
        case 11: return tx("La conversacion se cerro", "The conversation was closed");
        default: return tx("Aviso del grupo", "Group notice");
    }
}

std::string presentMessage(int accountID, std::string const& rawBody) {
    std::string text = decodeField(rawBody);
    if (text.empty()) return "...";
    if (accountID == 0) return systemLine(text);
    if (text.find("[pimg:") != std::string::npos) return tx("Imagen", "Image");
    return clip(stripTags(text), 140);
}

struct Session {
    int accountID = 0;
    std::string gjp2;
};

std::optional<Session> session() {
    auto* account = GJAccountManager::sharedState();
    if (!account || account->m_accountID <= 0) return std::nullopt;
    Session out;
    out.accountID = account->m_accountID;
    out.gjp2 = std::string(account->m_GJP2);
    if (out.gjp2.empty()) return std::nullopt;
    return out;
}

std::string authBody(Session const& who) {
    return fmt::format(
        "accountID={}&gjp2={}&secret={}&gameVersion=22&binaryVersion=51",
        who.accountID, formEncode(who.gjp2), kSecret
    );
}

void post(char const* endpoint, std::string body, std::function<void(bool, std::string)> cb) {
    paimon::gd::postCached(endpoint, std::move(body), std::move(cb), paimon::gd::CachePolicy::None);
}

std::vector<ThreadItem> parseThreads(std::string const& payload) {
    std::vector<ThreadItem> items;
    auto hash = payload.find('#');
    std::string head = hash == std::string::npos ? payload : payload.substr(0, hash);
    if (head.empty()) return items;
    for (auto const& row : splitKeep(head, '|')) {
        if (row.empty()) continue;
        auto fields = splitKeep(row, ':');
        if (fields.size() < 13) continue;
        ThreadItem item;
        item.id = toInt(fields[0]);
        if (item.id <= 0) continue;
        item.dm = fields[12] == "1";
        std::string username = decodeField(fields[2]);
        std::string title = decodeField(fields.size() > 3 ? fields[3] : "");
        item.title = item.dm ? (username.empty() ? "DM" : username) : (title.empty() ? tx("Grupo", "Group") : title);
        item.unread = fields.size() > 4 ? toInt(fields[4]) : 0;
        item.age = fields.size() > 6 ? fields[6] : "";
        item.members = fields.size() > 7 ? toInt(fields[7]) : 0;
        item.lastSender = fields.size() > 8 ? decodeField(fields[8]) : "";
        items.push_back(std::move(item));
    }
    return items;
}

std::vector<NotifItem> parseNotifications(std::string const& payload) {
    std::vector<NotifItem> items;
    auto hash = payload.find('#');
    std::string head = hash == std::string::npos ? payload : payload.substr(0, hash);
    if (head.empty()) return items;
    for (auto const& row : splitKeep(head, '|')) {
        if (row.empty()) continue;
        NotifItem item;
        int key = -1;
        for (auto const& part : splitKeep(row, ':')) {
            if (key < 0) {
                if (part.empty()) continue;
                key = toInt(part);
                continue;
            }
            switch (key) {
                case 1: item.id = toInt(part); break;
                case 4: item.title = stripTags(decodeField(part)); break;
                case 5: item.body = stripTags(decodeField(part)); break;
                case 6: item.age = part; break;
                case 7: item.fresh = part == "1"; break;
                case 16: item.username = part; break;
                default: break;
            }
            key = -1;
        }
        if (item.id <= 0 && item.title.empty() && item.body.empty()) continue;
        if (item.title.empty()) item.title = tx("Aviso", "Notice");
        item.title = clip(item.title, 48);
        item.body = clip(item.body, 160);
        items.push_back(std::move(item));
    }
    return items;
}

std::vector<ChatLine> parseLines(std::string const& payload) {
    std::vector<ChatLine> lines;
    auto hash = payload.find('#');
    std::string head = hash == std::string::npos ? payload : payload.substr(0, hash);
    if (head.empty() || head == "none") return lines;
    for (auto const& row : splitKeep(head, '|')) {
        if (row.empty()) continue;
        auto fields = splitKeep(row, ':');
        if (fields.size() < 5) continue;
        if (fields[4] == "1") continue;
        ChatLine line;
        line.id = toLong(fields[0]);
        line.accountID = toInt(fields[1]);
        line.system = line.accountID == 0;
        line.text = presentMessage(line.accountID, fields[2]);
        lines.push_back(std::move(line));
    }
    std::sort(lines.begin(), lines.end(), [](ChatLine const& a, ChatLine const& b) {
        return a.id < b.id;
    });
    if (lines.size() > 6) {
        lines.erase(lines.begin(), lines.end() - 6);
    }
    return lines;
}

bool sendAccepted(std::string body) {
    while (!body.empty() && (body.back() == '\n' || body.back() == '\r' || body.back() == ' ')) body.pop_back();
    if (body.empty() || body[0] == '-') return false;
    bool sawColon = false;
    for (char c : body) {
        if (c == ':') sawColon = true;
        else if (c < '0' || c > '9') return false;
    }
    return sawColon;
}

} // namespace

QuickInbox& QuickInbox::get() {
    static QuickInbox inbox;
    return inbox;
}

int QuickInbox::addChangedListener(std::function<void()> listener) {
    int const token = m_nextListener++;
    m_listeners.emplace_back(token, std::move(listener));
    return token;
}

void QuickInbox::removeChangedListener(int token) {
    if (token == 0) return;
    std::erase_if(m_listeners, [token](auto const& entry) { return entry.first == token; });
}

void QuickInbox::emit() {
    auto listeners = m_listeners;
    for (auto& entry : listeners) {
        if (entry.second) entry.second();
    }
}

void QuickInbox::setStatus(std::string text) {
    m_status = std::move(text);
}

bool QuickInbox::loggedIn() const {
    return session().has_value();
}

int QuickInbox::unreadCount() const {
    int count = 0;
    for (auto const& thread : m_threads) count += std::max(0, thread.unread);
    for (auto const& note : m_notifs) if (note.fresh) ++count;
    return count;
}

void QuickInbox::refreshAll() {
    if (paimon::isRuntimeShuttingDown()) return;
    auto who = session();
    if (!who) {
        m_threads.clear();
        m_notifs.clear();
        m_lines.clear();
        m_openThread = 0;
        m_loadingList = false;
        setStatus("");
        emit();
        return;
    }

    int gen = ++m_listGen;
    m_loadingList = true;
    setStatus("");
    emit();

    std::string base = authBody(*who);
    post("getGJThreads.php", base + "&page=0&filter=0&removed=1", [this, gen](bool ok, std::string body) {
        if (gen != m_listGen || paimon::isRuntimeShuttingDown()) return;
        m_threads = ok ? parseThreads(body) : std::vector<ThreadItem>{};
        m_loadingList = false;
        if (!ok) setStatus(tx("No se pudieron cargar los mensajes", "Could not load messages"));
        emit();
    });
    post("getGJNotifications.php", base + "&page=0&total=12&mask=65535", [this, gen](bool ok, std::string body) {
        if (gen != m_listGen || paimon::isRuntimeShuttingDown()) return;
        if (ok) m_notifs = parseNotifications(body);
        emit();
    });
}

void QuickInbox::refreshThread(int threadID) {
    if (threadID <= 0 || paimon::isRuntimeShuttingDown()) return;
    auto who = session();
    if (!who) return;
    int gen = ++m_threadGen;
    m_openThread = threadID;
    m_loadingThread = true;
    m_lines.clear();
    emit();
    post("getGJThreadMessages.php", authBody(*who) + "&threadID=" + std::to_string(threadID),
        [this, gen, threadID](bool ok, std::string body) {
            if (gen != m_threadGen || m_openThread != threadID) return;
            m_loadingThread = false;
            m_lines = ok ? parseLines(body) : std::vector<ChatLine>{};
            if (!ok) setStatus(tx("No se pudo abrir la conversacion", "Could not open the conversation"));
            emit();
        });
}

void QuickInbox::send(int threadID, std::string text) {
    if (m_sending || threadID <= 0) return;
    while (!text.empty() && (text.back() == ' ' || text.back() == '\n' || text.back() == '\r')) text.pop_back();
    if (text.empty()) {
        setStatus(tx("Escribe un mensaje", "Write a message"));
        emit();
        return;
    }
    if (text.size() > 180) text.resize(180);
    auto who = session();
    if (!who) {
        setStatus(tx("Inicia sesion para responder", "Log in to reply"));
        emit();
        return;
    }

    auto now = std::chrono::system_clock::now().time_since_epoch();
    auto secs = std::chrono::duration_cast<std::chrono::seconds>(now).count();
    unsigned long long token = static_cast<unsigned long long>(std::max<long long>(secs, 0)) << 20;

    int gen = ++m_sendGen;
    m_sending = true;
    setStatus(tx("Enviando...", "Sending..."));
    emit();

    std::string body = authBody(*who)
        + "&threadID=" + std::to_string(threadID)
        + "&body=" + formEncode(encodeBody(text))
        + "&token=" + std::to_string(token);

    post("sendGJThreadMessage.php", std::move(body), [this, gen, threadID](bool ok, std::string response) {
        if (gen != m_sendGen) return;
        m_sending = false;
        if (!ok || !sendAccepted(response)) {
            setStatus(tx("No se pudo enviar", "Could not send"));
            emit();
            return;
        }
        setStatus(tx("Enviado", "Sent"));
        emit();
        refreshThread(threadID);
    });
}

} // namespace paimon::statusdock
