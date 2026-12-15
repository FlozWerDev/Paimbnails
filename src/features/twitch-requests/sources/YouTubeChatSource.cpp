#include "YouTubeChatSource.hpp"

#include "../../../utils/Localization.hpp"

#include <Geode/Geode.hpp>

#include <algorithm>
#include <matjson.hpp>

using namespace geode::prelude;

namespace paimon::twitch {

namespace {

using paimon::loc::tx;

// first "key":"value" in the page, unescaped: every field we read here is ascii.
std::string jsonField(std::string const& html, std::string_view key) {
    auto needle = std::string("\"") + std::string(key) + "\":\"";
    auto pos = html.find(needle);
    if (pos == std::string::npos) return {};
    pos += needle.size();
    auto end = html.find('"', pos);
    if (end == std::string::npos) return {};
    return html.substr(pos, end - pos);
}

std::string firstVideoId(std::string const& html) {
    // Prefer canonical watch URL when YouTube reports a live stream.
    bool const liveMarked = html.find(R"("isLive":true)") != std::string::npos
        || html.find(R"("isLiveNow":true)") != std::string::npos;
    if (auto canonical = html.find(R"(<link rel="canonical" href="https://www.youtube.com/watch?v=)");
        canonical != std::string::npos) {
        size_t idPos = canonical + 60;
        if (idPos + 11 <= html.size() && liveMarked) {
            return html.substr(idPos, 11);
        }
    }
    if (!liveMarked && html.find(R"("liveBroadcastDetails")") == std::string::npos) {
        return {};
    }
    auto id = jsonField(html, "videoId");
    return id.size() == 11 ? id : std::string{};
}

// Prefer "Live chat" (unfiltered messages) over "Top chat" when both tokens appear in the menu.
std::string pickLiveChatContinuation(std::string const& html) {
    auto liveLabel = html.find(R"("Live chat")");
    if (liveLabel == std::string::npos) liveLabel = html.find(R"("Chat en vivo")");
    if (liveLabel == std::string::npos) liveLabel = html.find(R"("Chat en directo")");
    if (liveLabel != std::string::npos) {
        auto contPos = html.find(R"("continuation":")", liveLabel);
        if (contPos != std::string::npos && contPos - liveLabel < 800) {
            contPos += 16;
            auto end = html.find('"', contPos);
            if (end != std::string::npos && end > contPos) {
                return html.substr(contPos, end - contPos);
            }
        }
    }
    return jsonField(html, "continuation");
}

std::string runsText(matjson::Value const& message) {
    auto runs = message["runs"].asArray();
    if (!runs) return message["simpleText"].asString().unwrapOr("");

    std::string text;
    for (auto const& run : runs.unwrap()) {
        text += run["text"].asString().unwrapOr("");
        // emojis come as a shortcut like :face-blue-smiling:; the label is enough.
        if (auto emoji = run["emoji"]["shortcuts"].asArray(); emoji && !emoji.unwrap().empty()) {
            text += emoji.unwrap().front().asString().unwrapOr("");
        }
    }
    return text;
}

} // namespace

YouTubeChatSource::YouTubeChatSource(std::string channel, ChatCallbacks callbacks)
    : ChatSourceBase(std::move(callbacks)), m_channel(std::move(channel)) {}

bool YouTubeChatSource::isOpen() const {
    return !stopped() && !m_continuation.empty() && m_primed;
}

void YouTubeChatSource::start() {
    m_primed = false;
    m_failures = 0;

    // a link already points at one video; a handle needs a lookup.
    if (auto slash = m_channel.rfind('/'); slash != std::string::npos) {
        m_video = m_channel.substr(slash + 1);
        loadChatPage();
        return;
    }
    resolveVideo();
}

void YouTubeChatSource::resolveVideo() {
    status(std::string(tx("Buscando el directo de @", "Looking up @")) + m_channel + tx("...", "'s live stream..."));
    httpGet("https://www.youtube.com/@" + m_channel + "/live",
        [this](bool ok, std::string body) {
            if (stopped()) return;
            if (!ok || body.empty()) {
                fail(tx("YouTube no respondio; reintentando...", "YouTube did not respond; retrying..."));
                return;
            }
            m_video = firstVideoId(body);
            if (m_video.empty()) {
                fail("@" + m_channel + tx(" no tiene un directo ahora", " is not live right now"));
                return;
            }
            loadChatPage();
        });
}

void YouTubeChatSource::loadChatPage() {
    status(tx("Abriendo el chat del directo...", "Opening live stream chat..."));
    httpGet("https://www.youtube.com/live_chat?v=" + m_video + "&is_popout=1",
        [this](bool ok, std::string body) {
            if (stopped()) return;
            if (!ok || body.empty()) {
                fail(tx("No pudimos abrir el chat del directo", "Could not open the live stream chat"));
                return;
            }

            m_key = jsonField(body, "INNERTUBE_API_KEY");
            m_clientVersion = jsonField(body, "INNERTUBE_CLIENT_VERSION");
            m_continuation = pickLiveChatContinuation(body);
            if (m_key.empty() || m_continuation.empty()) {
                fail(tx("Ese directo no tiene chat en vivo", "That stream has no live chat"));
                return;
            }
            if (m_clientVersion.empty()) m_clientVersion = "2.20240101.00.00";
            poll();
        });
}

void YouTubeChatSource::poll() {
    if (stopped() || m_continuation.empty()) return;

    auto body = matjson::makeObject({
        {"context", matjson::makeObject({
            {"client", matjson::makeObject({
                {"clientName", "WEB"},
                {"clientVersion", m_clientVersion},
            })},
        })},
        {"continuation", m_continuation},
    });

    httpPostJson(
        "https://www.youtube.com/youtubei/v1/live_chat/get_live_chat?key=" + m_key
            + "&prettyPrint=false",
        body.dump(matjson::NO_INDENTATION),
        [this](bool ok, std::string response) {
            if (stopped()) return;
            if (!ok || response.empty()) {
                retryPollOrFail(m_failures, tx("Se corto el chat de YouTube", "YouTube chat disconnected"), 4.f,
                                [this] { poll(); });
                return;
            }
            handlePoll(response);
        });
}

void YouTubeChatSource::handlePoll(std::string const& body) {
    auto parsed = matjson::parse(body);
    if (!parsed) {
        retryPollOrFail(m_failures, tx("YouTube devolvio algo que no entendemos", "YouTube returned an unexpected response"), 5.f,
                        [this] { poll(); });
        return;
    }

    auto chat = parsed.unwrap()["continuationContents"]["liveChatContinuation"];
    if (!chat.isObject()) {
        fail(tx("El directo termino o cerro el chat", "The stream ended or closed chat"));
        return;
    }

    std::string next;
    float wait = 5.f;
    if (auto continuations = chat["continuations"].asArray(); continuations) {
        for (auto const& entry : continuations.unwrap()) {
            if (!entry.isObject()) continue;
            // the wrapper key changes (invalidation/timed/reload), the shape does not.
            for (auto const& data : entry) {
                if (auto token = data["continuation"].asString(); token) next = token.unwrap();
                if (auto timeout = data["timeoutMs"].asInt(); timeout) {
                    wait = std::clamp(static_cast<float>(timeout.unwrap()) / 1000.f, 2.f, 12.f);
                }
            }
        }
    }

    if (next.empty()) {
        fail(tx("YouTube corto el chat", "YouTube closed the chat"));
        return;
    }
    m_failures = 0;

    if (m_primed) {
        if (auto actions = chat["actions"].asArray(); actions) {
            for (auto const& action : actions.unwrap()) {
                auto wrapper = action["addChatItemAction"]["item"];
                auto item = wrapper["liveChatTextMessageRenderer"];
                if (!item.isObject()) item = wrapper["liveChatPaidMessageRenderer"];
                if (!item.isObject()) item = wrapper["liveChatMembershipItemRenderer"];
                if (!item.isObject()) continue;
                auto author = runsText(item["authorName"]);
                auto text = runsText(item["message"]);
                if (text.empty()) text = runsText(item["headerSubtext"]);
                if (text.empty()) continue;
                ChatMessage incoming;
                incoming.requester = author.empty() ? "YouTube" : std::move(author);
                incoming.text = std::move(text);
                incoming.messageID = item["id"].asString().unwrapOr("");
                incoming.userID = item["authorExternalChannelId"].asString().unwrapOr("");
                deliver(std::move(incoming));
                if (stopped()) return;
            }
        }
    } else {
        // the first page is the backlog; the queue only wants what comes next.
        m_primed = true;
        ready(tx("Escuchando el chat de YouTube", "Listening to YouTube chat"));
        if (stopped()) return;
    }

    m_continuation = std::move(next);
    later(wait, [this] { poll(); });
}

} // namespace paimon::twitch
