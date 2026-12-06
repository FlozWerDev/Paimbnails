#pragma once

#include "CollabTypes.hpp"
#include "../emotes/EmoteRenderer.hpp"

#include <Geode/Geode.hpp>
#include <algorithm>
#include <sstream>
#include <string>
#include <vector>

// chat reuses the mod emote system; plain lines word-wrap cleanly to maxWidth.
namespace paimon::collab {

inline cocos2d::CCNode* buildChatLine(ChatMessage const& msg, float textScale, float maxWidth = 320.f) {
    std::string line = msg.from == 0 ? msg.text : fmt::format("{}: {}", msg.name, msg.text);

    if (paimon::emotes::EmoteRenderer::hasEmoteSyntax(line)) {
        if (auto* node = paimon::emotes::EmoteRenderer::renderComment(
                line, 14.f, maxWidth, "chatFont.fnt", textScale, true)) {
            node->setAnchorPoint({0.f, 0.f});
            return node;
        }
    }

    cocos2d::ccColor3B color = msg.from == 0
        ? (msg.hasJump ? cocos2d::ccColor3B{130, 225, 255} : cocos2d::ccColor3B{195, 200, 215})
        : peerColor(msg.from);

    auto* probe = cocos2d::CCLabelBMFont::create(line.c_str(), "chatFont.fnt");
    if (!probe) return nullptr;
    probe->setScale(textScale);
    if (probe->getScaledContentSize().width <= maxWidth) {
        probe->setAnchorPoint({0.f, 0.f});
        probe->setColor(color);
        return probe;
    }

    // Word-wrap into stacked labels so 200-char messages stay crisp and readable.
    std::vector<std::string> lines;
    std::istringstream iss(line);
    std::string word;
    std::string current;
    auto fits = [&](std::string const& s) {
        probe->setString(s.c_str());
        return probe->getContentSize().width * textScale <= maxWidth;
    };
    while (iss >> word) {
        std::string candidate = current.empty() ? word : (current + " " + word);
        if (fits(candidate)) {
            current = std::move(candidate);
        } else {
            if (!current.empty()) {
                lines.push_back(std::move(current));
                current.clear();
            }
            if (fits(word)) {
                current = std::move(word);
            } else {
                // Hard-split single giant token
                std::string chunk;
                for (char ch : word) {
                    if (!chunk.empty() && !fits(chunk + ch)) {
                        lines.push_back(std::move(chunk));
                        chunk.clear();
                    }
                    chunk.push_back(ch);
                }
                current = std::move(chunk);
            }
        }
    }
    if (!current.empty()) lines.push_back(std::move(current));
    if (lines.empty()) lines.push_back(line);

    auto* container = cocos2d::CCNode::create();
    container->setAnchorPoint({0.f, 0.f});
    float const lineH = std::max(probe->getContentSize().height * textScale, 10.f);
    float const gap = 1.5f;
    float totalH = static_cast<float>(lines.size()) * lineH +
                   static_cast<float>(std::max<size_t>(0, lines.size() - 1)) * gap;
    float maxLineW = 0.f;
    std::vector<cocos2d::CCLabelBMFont*> built;
    built.reserve(lines.size());
    for (auto const& l : lines) {
        auto* lbl = cocos2d::CCLabelBMFont::create(l.c_str(), "chatFont.fnt");
        if (!lbl) continue;
        lbl->setScale(textScale);
        lbl->setColor(color);
        lbl->setAnchorPoint({0.f, 0.f});
        maxLineW = std::max(maxLineW, lbl->getScaledContentSize().width);
        built.push_back(lbl);
    }
    container->setContentSize({std::min(maxLineW, maxWidth), totalH});
    float y = totalH - lineH;
    for (auto* lbl : built) {
        lbl->setPosition({0.f, y});
        container->addChild(lbl);
        y -= lineH + gap;
    }
    return container;
}

} // namespace paimon::collab
