#include "EmoteRenderer.hpp"
#include "services/EmoteService.hpp"
#include "services/EmoteCache.hpp"
#include "../../utils/AnimatedGIFSprite.hpp"
#include "../../utils/CommentTextLayout.hpp"
#include "../../core/RuntimeLifecycle.hpp"
#include "../../core/modules/ModuleRegistry.hpp"
#include "../comment-mentions/MentionLink.hpp"
#include <Geode/Geode.hpp>
#include <Geode/binding/EmoteSprite.hpp>
#include <cctype>
#include <optional>

using namespace geode::prelude;
using namespace cocos2d;
using namespace paimon::emotes;

static std::vector<std::string> splitTextChunks(std::string const& text) {
    std::vector<std::string> chunks;
    std::string current;

    enum class ChunkKind {
        None,
        Word,
        Space,
    };

    ChunkKind kind = ChunkKind::None;

    auto flushCurrent = [&]() {
        if (!current.empty()) {
            chunks.push_back(current);
            current.clear();
        }
    };

    for (char ch : text) {
        if (ch == '\n') {
            flushCurrent();
            chunks.emplace_back("\n");
            kind = ChunkKind::None;
            continue;
        }

        bool isSpace = std::isspace(static_cast<unsigned char>(ch)) != 0;
        auto nextKind = isSpace ? ChunkKind::Space : ChunkKind::Word;

        if (kind != ChunkKind::None && kind != nextKind) {
            flushCurrent();
        }

        current += ch;
        kind = nextKind;
    }

    flushCurrent();
    return chunks;
}

static bool isWhitespaceChunk(std::string const& chunk) {
    for (char ch : chunk) {
        if (!std::isspace(static_cast<unsigned char>(ch))) {
            return false;
        }
    }
    return true;
}

static bool isGDColorCode(std::string const& inner) {
    return paimon::text::isGDColorTag(inner);
}

struct EmoteMatch {
    std::string name;
    size_t end = 0;   // index of the closing ':' or '>'
    bool native = false;
};

// GD 2.2091 ships its own emotes (":exclaim:", ":normal:", ":hard:", ...).
// defForName lowercases the name itself and returns null for unknown ones.
static EmoteDef* nativeEmoteDef(std::string const& name) {
    if (name.empty() || name.size() > 32) return nullptr;
    for (char c : name) {
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_') return nullptr;
    }
    return EmoteSprite::defForName(name);
}

// closed emote reference at `i`: ":name:" or "<name>" (gd color tags excluded).
// catalog emotes keep priority; GD's own emotes only use the ":name:" form.
static std::optional<EmoteMatch> matchEmoteAt(std::string const& text, size_t i,
                                              EmoteService* catalog) {
    char closer;
    bool isAngle;
    if (text[i] == ':') { closer = ':'; isAngle = false; }
    else if (text[i] == '<') { closer = '>'; isAngle = true; }
    else return std::nullopt;

    auto end = text.find(closer, i + 1);
    if (end == std::string::npos || end <= i + 1) return std::nullopt;
    auto name = text.substr(i + 1, end - i - 1);
    if (isAngle && isGDColorCode(name)) return std::nullopt;
    if (catalog && isValidEmoteName(name) && catalog->getEmoteByName(name).has_value()) {
        return EmoteMatch{std::move(name), end, false};
    }
    if (!isAngle && nativeEmoteDef(name)) {
        return EmoteMatch{std::move(name), end, true};
    }
    return std::nullopt;
}

static bool isMentionWordChar(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
}

// '@everyone' is intentionally ignored (it has no profile to open).
static size_t matchMention(std::string const& text, size_t i) {
    if (text[i] != '@') return 0;
    if (i > 0 && isMentionWordChar(text[i - 1])) return 0;
    size_t j = i + 1;
    while (j < text.size() && isMentionWordChar(text[j])) ++j;
    size_t len = j - i - 1;
    if (len == 0) return 0;
    std::string lower;
    lower.reserve(len);
    for (size_t k = i + 1; k < j; ++k) lower += (char)std::tolower((unsigned char)text[k]);
    if (lower == "everyone") return 0;
    return len;
}

bool EmoteRenderer::hasEmoteSyntax(std::string const& text) {
    if (!paimon::modules::isEnabled("paimbnails.emotes.social")) return false;

    for (size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if (c == ':') {
            auto end = text.find(':', i + 1);
            if (end != std::string::npos && end - i >= 3) {
                return true;
            }
        }
        if (c == '<') {
            auto end = text.find('>', i + 1);
            if (end != std::string::npos && end > i + 1) {
                auto inner = text.substr(i + 1, end - i - 1);
                if (!isGDColorCode(inner) && inner.size() >= 2) return true;
            }
        }
    }
    return false;
}

bool EmoteRenderer::hasNativeEmoteSyntax(std::string const& text) {
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] != ':') continue;
        auto end = text.find(':', i + 1);
        if (end == std::string::npos || end <= i + 1) continue;
        auto name = text.substr(i + 1, end - i - 1);
        if (nativeEmoteDef(name)) return true;
    }
    return false;
}

bool EmoteRenderer::hasMentionSyntax(std::string const& text) {
    for (size_t i = 0; i < text.size(); ++i) {
        if (matchMention(text, i) > 0) return true;
    }
    return false;
}

std::vector<CommentToken> EmoteRenderer::parseTokens(std::string const& rawText) {
    std::vector<CommentToken> tokens;
    auto& service = EmoteService::get();
    // gD's built-in emotes need neither the catalog nor the emotes module.
    EmoteService* catalog = service.isLoaded() &&
        paimon::modules::isEnabled("paimbnails.emotes.social") ? &service : nullptr;

    std::string text = paimon::text::stripColorCodes(rawText);

    size_t i = 0;
    std::string currentText;
    size_t currentStart = 0;

    while (i < text.size()) {
        bool matched = false;

        if (size_t mlen = matchMention(text, i); mlen > 0) {
            if (!currentText.empty()) {
                tokens.push_back(TextToken{currentText, currentStart, i});
                currentText.clear();
            }
            tokens.push_back(MentionToken{text.substr(i + 1, mlen), i, i + mlen + 1});
            i += mlen + 1;
            matched = true;
        }

        if (!matched) {
            if (auto m = matchEmoteAt(text, i, catalog)) {
                if (!currentText.empty()) {
                    tokens.push_back(TextToken{currentText, currentStart, i});
                    currentText.clear();
                }
                tokens.push_back(EmoteToken{m->name, i, m->end + 1, m->native});
                i = m->end + 1;
                matched = true;
            }
        }

        if (!matched) {
            if (currentText.empty()) currentStart = i;
            currentText += text[i];
            ++i;
        }
    }

    if (!currentText.empty()) {
        tokens.push_back(TextToken{currentText, currentStart, i});
    }

    return tokens;
}

CCNode* EmoteRenderer::renderComment(
    std::string const& rawText,
    float emoteSize,
    float maxWidth,
    const char* font,
    float fontSize,
    bool forceRender,
    bool animateGifs,
    bool singleLine
) {
    auto refProbe = CCLabelBMFont::create("Ag", "chatFont.fnt");
    if (emoteSize <= 0.f) {
        float originalRefHeight = refProbe ? refProbe->getContentSize().height * fontSize : 20.f;
        emoteSize = originalRefHeight * (singleLine ? 1.15f : 1.2f);
    }

    auto tokens = parseTokens(rawText);

    bool hasEmote = false;
    bool hasMention = false;
    for (auto& t : tokens) {
        if (std::holds_alternative<EmoteToken>(t)) hasEmote = true;
        else if (std::holds_alternative<MentionToken>(t)) hasMention = true;
    }
    if (!hasEmote && !hasMention && !forceRender) return nullptr;

    auto container = CCNode::create();
    container->setAnchorPoint({0.f, 1.f});

    float refHeight = refProbe ? refProbe->getContentSize().height * fontSize : 20.f;

    auto fontProbe = CCLabelBMFont::create("Ag", font);
    if (!fontProbe) {
        font = "chatFont.fnt";
        fontProbe = refProbe;
    }
    if (!fontProbe || maxWidth <= 0.f || fontSize <= 0.f) return nullptr;
    float fontScale = fontSize;
    if (refProbe && std::string(font) != "chatFont.fnt") {
        float fontRawH = fontProbe->getContentSize().height;
        float refRawH = refProbe->getContentSize().height;
        if (fontRawH > 1.f && refRawH > 1.f) {
            fontScale = fontSize * (refRawH / fontRawH);
        }
    }
    float fontHeight = fontProbe->getContentSize().height * fontScale;

    float const lineGap = singleLine ? 0.f : 3.f;
    float lineHeight = std::max(emoteSize, refHeight) + lineGap;

    float baselineAdjust = (refHeight - fontHeight) / 2.f;

    float curX = 0.f;
    float curY = -lineHeight;
    float maxUsedX = 0.f;

    CCMenu* mentionMenu = nullptr;
    auto ensureMentionMenu = [&]() -> CCMenu* {
        if (!mentionMenu) {
            mentionMenu = CCMenu::create();
            mentionMenu->ignoreAnchorPointForPosition(false);
            mentionMenu->setAnchorPoint({0.f, 0.f});
            mentionMenu->setPosition({0.f, 0.f});
            mentionMenu->setContentSize({0.f, 0.f});
            container->addChild(mentionMenu, 6);
        }
        return mentionMenu;
    };

    for (auto& token : tokens) {
        if (auto* tt = std::get_if<TextToken>(&token)) {
            size_t chunkOffset = tt->start;
            for (auto const& chunk : splitTextChunks(tt->text)) {
                size_t chunkStart = chunkOffset;
                chunkOffset += chunk.size();
                if (chunk == "\n") {
                    if (singleLine) {
                        if (curX > 0.f) {
                            float spaceW = fontHeight * 0.35f;
                            if (auto* spaceLbl = CCLabelBMFont::create(" ", font)) {
                                float w = spaceLbl->getContentSize().width * fontScale;
                                if (w > 0.f) spaceW = w;
                            }
                            curX += spaceW;
                            maxUsedX = std::max(maxUsedX, curX);
                        }
                        continue;
                    }
                    maxUsedX = std::max(maxUsedX, curX);
                    curX = 0.f;
                    curY -= lineHeight;
                    continue;
                }

                auto label = CCLabelBMFont::create(chunk.c_str(), font);
                if (!label) {
                    continue;
                }

                label->setScale(fontScale);
                label->setAnchorPoint({0.f, 0.f});

                float labelW = label->getContentSize().width * fontScale;

                if (!singleLine && curX + labelW > maxWidth && curX > 0.f) {
                    maxUsedX = std::max(maxUsedX, curX);
                    curX = 0.f;
                    curY -= lineHeight;

                    if (isWhitespaceChunk(chunk)) {
                        continue;
                    }
                }

                float labelH = label->getContentSize().height * fontScale;
                float textYOff = (lineHeight - labelH) / 2.f + baselineAdjust;
                label->setPosition({curX, curY + textYOff});
                paimon::text::CommentTextRange::attach(label, chunkStart, chunkOffset);
                container->addChild(label);
                curX += labelW;
                maxUsedX = std::max(maxUsedX, curX);
            }

        } else if (auto* et = std::get_if<EmoteToken>(&token)) {
            size_t emoteStart = et->start;
            if (!singleLine && curX + emoteSize > maxWidth && curX > 0.f) {
                maxUsedX = std::max(maxUsedX, curX);
                curX = 0.f;
                curY -= lineHeight;
            }

            auto placeholder = CCNode::create();
            placeholder->setContentSize({emoteSize, emoteSize});
            placeholder->setAnchorPoint({0.f, 0.f});
            float emoteYOff = (lineHeight - emoteSize) / 2.f;
            placeholder->setPosition({curX, curY + emoteYOff});
            paimon::text::CommentTextRange::attach(placeholder, emoteStart, et->end, true);
            container->addChild(placeholder, 5);

            if (et->native) {
                auto* def = nativeEmoteDef(et->name);
                if (auto* sprite = def ? EmoteSprite::createWithDef(def) : nullptr) {
                    float maxDim = std::max(sprite->getContentSize().width,
                                            sprite->getContentSize().height);
                    if (maxDim > 0.f) sprite->setScale(emoteSize / maxDim);
                    sprite->setAnchorPoint({0.5f, 0.5f});
                    sprite->setPosition({emoteSize / 2.f, emoteSize / 2.f});
                    placeholder->addChild(sprite);
                }
            } else if (auto info = EmoteService::get().getEmoteByName(et->name)) {
                auto phRef = Ref(placeholder);
                std::string emoteKey = et->name;
                EmoteCache::get().loadEmote(*info, [phRef, emoteSize, emoteKey, animateGifs](CCTexture2D* tex, bool isGif, std::vector<uint8_t> const& gifData) {
                    // cache eviction can release the texture before the queued task runs.
                    geode::Ref<CCTexture2D> texRef = tex;
                    Loader::get()->queueInMainThread([phRef, texRef, isGif, gifData, emoteSize, emoteKey, animateGifs]() {
                        if (paimon::isRuntimeShuttingDown()) return;
                        if (auto ph = phRef.data(); !ph || !ph->getParent()) return;

                        auto attach = [phRef, emoteSize](CCNode* sprite) {
                            if (paimon::isRuntimeShuttingDown()) return;
                            auto ph = phRef.data();
                            if (!ph || !ph->getParent() || !sprite) return;
                            float maxDim = std::max(sprite->getContentSize().width, sprite->getContentSize().height);
                            if (maxDim > 0.f) sprite->setScale(emoteSize / maxDim);
                            sprite->setAnchorPoint({0.5f, 0.5f});
                            sprite->setPosition({emoteSize / 2.f, emoteSize / 2.f});
                            ph->addChild(sprite);
                        };

                        if (isGif && !gifData.empty()) {
                            AnimatedGIFSprite::createAsync(gifData, emoteKey, [attach, animateGifs](AnimatedGIFSprite* spr) {
                                if (spr && !animateGifs) spr->stop();
                                attach(spr);
                            });
                        } else if (auto* tex = texRef.data()) {
                            attach(CCSprite::createWithTexture(tex));
                        }
                    });
                });
            }

            curX += emoteSize + 2.f;
            maxUsedX = std::max(maxUsedX, curX);
        } else if (auto* mt = std::get_if<MentionToken>(&token)) {
            std::string display = "@" + mt->username;
            size_t mentionStart = mt->start;
            auto label = CCLabelBMFont::create(display.c_str(), font);
            if (label) {
                label->setColor({90, 170, 255});
                // cCMenuItemSpriteExtra resets its own scale on press.
                label->setScale(fontScale);
                paimon::text::CommentTextRange::attach(label, mentionStart, mt->end);

                float labelW = label->getContentSize().width * fontScale;
                float labelH = label->getContentSize().height * fontScale;

                if (!singleLine && curX + labelW > maxWidth && curX > 0.f) {
                    maxUsedX = std::max(maxUsedX, curX);
                    curX = 0.f;
                    curY -= lineHeight;
                }

                float textYOff = (lineHeight - labelH) / 2.f + baselineAdjust;

                std::string username = mt->username;
                auto* item = CCMenuItemExt::createSpriteExtra(
                    label, [username](CCMenuItemSpriteExtra*) {
                        paimon::mentions::openProfile(username);
                    });
                item->setAnchorPoint({0.f, 0.f});
                item->setPosition({curX, curY + textYOff});
                ensureMentionMenu()->addChild(item);

                curX += labelW;
                maxUsedX = std::max(maxUsedX, curX);
            }
        }
    }

    float totalH = -curY;

    for (auto* child : CCArrayExt<CCNode*>(container->getChildren())) {
        child->setPositionY(child->getPositionY() + totalH);
    }

    container->setContentSize({maxUsedX, totalH});

    return container;
}
