#include <Geode/Geode.hpp>
#include <Geode/modify/CCTextInputNode.hpp>
#include <Geode/binding/TextArea.hpp>
#include <Geode/binding/MultilineBitmapFont.hpp>
#include <Geode/loader/SettingV3.hpp>
#include <algorithm>
#include <string>
#include <vector>

using namespace geode::prelude;

// per-character fade/rise for gd text fields; off for geode's own settings inputs.
namespace {

constexpr int kInTag    = 0x9A11;
constexpr int kGhostTag = 0x9A12;

struct Cfg {
    bool  on;
    float fadeIn;
    float fadeOut;
    float rise;
    bool  pop;
};

Cfg readCfg() {
    auto* m = Mod::get();
    return {
        m->getSettingValue<bool>("smooth-text-enabled"),
        static_cast<float>(m->getSettingValue<double>("smooth-text-fade-in")),
        static_cast<float>(m->getSettingValue<double>("smooth-text-fade-out")),
        static_cast<float>(m->getSettingValue<double>("smooth-text-rise")),
        m->getSettingValue<bool>("smooth-text-scale-pop"),
    };
}

bool cfgAnimates(Cfg const& c) {
    return c.on && (c.fadeIn > 0.f || c.fadeOut > 0.f || c.rise > 0.f || c.pop);
}

// frozen glyph copy used for a fading deletion ghost.
struct GlyphShot {
    geode::Ref<CCTexture2D> tex = nullptr;
    CCRect       rect;
    CCPoint      world;
    CCPoint      anchor;
    float        scaleX = 1.f;
    float        scaleY = 1.f;
    float        rotation = 0.f;
    ccColor3B    color{255, 255, 255};
    GLubyte      opacity = 255;
};

// decode UTF-8 string into Unicode codepoints so multi-byte characters (ñ, Ñ, accents,
// emojis) map 1:1 to BMFont glyph slots instead of splitting bytes.
std::vector<uint32_t> decodeUtf8Codepoints(std::string_view s) {
    std::vector<uint32_t> out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            out.push_back(c);
            ++i;
        } else if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
            out.push_back(((c & 0x1Fu) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu));
            i += 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) {
            out.push_back(((c & 0x0Fu) << 12)
                | ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 6)
                | (static_cast<unsigned char>(s[i + 2]) & 0x3Fu));
            i += 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) {
            out.push_back(((c & 0x07u) << 18)
                | ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 12)
                | ((static_cast<unsigned char>(s[i + 2]) & 0x3Fu) << 6)
                | (static_cast<unsigned char>(s[i + 3]) & 0x3Fu));
            i += 4;
        } else {
            out.push_back(c);
            ++i;
        }
    }
    return out;
}

}

class $modify(SmoothTextInput, CCTextInputNode) {
    struct Fields {
        std::vector<uint32_t> lastCodepoints;
        std::vector<GlyphShot> lastShots;
        int setStringDepth = 0;
        std::string activeSetString;
    };

    CCNode* animLabel() {
        if (m_textArea && m_textArea->m_label) return m_textArea->m_label;
        return m_textLabel;
    }

    CCArray* glyphSprites() {
        if (m_textArea && m_textArea->m_label) return m_textArea->m_label->m_characters;
        if (!m_textLabel) return nullptr;
        return m_textLabel->getChildren();
    }

    GLubyte fullOpacity() {
        if (m_textArea && m_textArea->m_label) return m_textArea->m_label->getOpacity();
        return m_textLabel ? m_textLabel->getOpacity() : 255;
    }

    // codepoint index to glyph slot; newlines have no sprite.
    CCSprite* glyphAt(std::vector<uint32_t> const& cps, size_t i) {
        if (i >= cps.size()) return nullptr;

        if (m_textArea && m_textArea->m_label) {
            if (cps[i] == '\n' || cps[i] == '\r') return nullptr;
            auto* chars = glyphSprites();
            if (!chars) return nullptr;
            size_t slot = 0;
            for (size_t k = 0; k < i; ++k)
                if (cps[k] != '\n' && cps[k] != '\r') ++slot;
            if (slot >= chars->count()) return nullptr;
            return typeinfo_cast<CCSprite*>(chars->objectAtIndex(static_cast<unsigned int>(slot)));
        }

        if (!m_textLabel) return nullptr;
        return typeinfo_cast<CCSprite*>(m_textLabel->getChildByTag(static_cast<int>(i)));
    }

    void forEachGlyph(auto&& fn) {
        auto* sprites = glyphSprites();
        if (!sprites) return;
        for (unsigned int i = 0; i < sprites->count(); ++i)
            if (auto s = typeinfo_cast<CCSprite*>(sprites->objectAtIndex(i))) fn(s);
    }

    void snapshot() {
        auto& shots = m_fields->lastShots;
        shots.clear();
        auto const& cps = m_fields->lastCodepoints;
        shots.reserve(cps.size());
        for (size_t i = 0; i < cps.size(); ++i) {
            GlyphShot g;
            if (auto s = glyphAt(cps, i)) {
                auto parent = s->getParent();
                g.tex      = s->getTexture();
                g.rect     = s->getTextureRect();
                g.world    = parent ? parent->convertToWorldSpace(s->getPosition()) : s->getPosition();
                g.anchor   = s->getAnchorPoint();
                g.scaleX   = s->getScaleX();
                g.scaleY   = s->getScaleY();
                g.rotation = s->getRotation();
                g.color    = s->getColor();
                g.opacity  = s->getOpacity();
            }
            shots.push_back(g);
        }
    }

    void popIn(CCSprite* s, Cfg const& c) {
        s->stopActionByTag(kInTag);

        // rest pose after createfontchars settles.
        CCPoint dest = s->getPosition();
        float   fx = s->getScaleX(), fy = s->getScaleY();
        GLubyte full = fullOpacity();
        float   dur = std::max(c.fadeIn, 0.05f);

        auto steps = CCArray::create();
        s->setOpacity(0);
        steps->addObject(CCFadeTo::create(dur, full));

        if (c.rise > 0.f) {
            // moveby keeps the rise relative if the label recenters mid-animation.
            s->setPosition(dest - CCPoint(0.f, c.rise));
            steps->addObject(CCEaseSineOut::create(CCMoveBy::create(dur, CCPoint(0.f, c.rise))));
        }
        if (c.pop) {
            s->setScaleX(fx * 0.3f);
            s->setScaleY(fy * 0.3f);
            steps->addObject(CCEaseBackOut::create(CCScaleTo::create(dur, fx, fy)));
        }

        auto act = CCSpawn::create(steps);
        act->setTag(kInTag);
        s->runAction(act);
    }

    void ghostOut(std::vector<GlyphShot> const& ghosts, Cfg const& c) {
        if (ghosts.empty() || c.fadeOut <= 0.f) return;
        auto label = animLabel();
        if (!label) return;
        auto parent = label->getParent();
        if (!parent) return;

        float lsx = label->getScaleX(), lsy = label->getScaleY(), lrot = label->getRotation();
        int   z = label->getZOrder();

        for (auto const& g : ghosts) {
            if (!g.tex) continue;
            auto s = CCSprite::createWithTexture(g.tex, g.rect);
            if (!s) continue;

            s->setPosition(parent->convertToNodeSpace(g.world));
            s->setAnchorPoint(g.anchor);
            s->setScaleX(g.scaleX * lsx);
            s->setScaleY(g.scaleY * lsy);
            s->setRotation(g.rotation + lrot);
            s->setColor(g.color);
            s->setOpacity(g.opacity);
            s->setTag(kGhostTag);
            parent->addChild(s, z);

            auto steps = CCArray::create();
            steps->addObject(CCFadeOut::create(c.fadeOut));
            if (c.rise > 0.f)
                steps->addObject(CCMoveBy::create(c.fadeOut, CCPoint(0.f, c.rise)));
            if (c.pop)
                steps->addObject(CCScaleTo::create(c.fadeOut, s->getScaleX() * 0.3f, s->getScaleY() * 0.3f));

            s->runAction(CCSequence::createWithTwoActions(
                CCSpawn::create(steps), CCRemoveSelf::create()));
        }
    }

    void purgeGhosts() {
        CCNode* labels[] = {
            m_textLabel,
            m_textArea ? static_cast<CCNode*>(m_textArea->m_label) : nullptr,
        };
        for (auto label : labels) {
            if (!label) continue;
            auto parent = label->getParent();
            if (!parent) continue;
            auto kids = parent->getChildren();
            if (!kids) continue;
            std::vector<CCNode*> dead;
            for (unsigned int i = 0; i < kids->count(); ++i) {
                auto n = typeinfo_cast<CCNode*>(kids->objectAtIndex(i));
                if (n && n->getTag() == kGhostTag) dead.push_back(n);
            }
            for (auto n : dead) n->removeFromParent();
        }
    }

    // stop entrances and restore state after refreshlabel rewrites layout (bmfont reuses letters as-is).
    void settle() {
        GLubyte full = fullOpacity();
        forEachGlyph([&](CCSprite* s) {
            s->stopActionByTag(kInTag);
            s->setOpacity(full);
            // createfontchars leaves letter scale alone; residuals are ours.
            s->setScaleX(1.f);
            s->setScaleY(1.f);
        });
    }

    void plainRefresh() {
        CCTextInputNode::refreshLabel();
        purgeGhosts();
        settle();
        std::string raw = m_textField ? m_textField->getString() : "";
        m_fields->lastCodepoints = decodeUtf8Codepoints(raw);
        snapshot();
    }

    void setString(std::string text) {
        auto* fields = m_fields.self();
        if (fields->setStringDepth >= 4 ||
            (fields->setStringDepth > 0 && text == fields->activeSetString)) {
            return;
        }
        struct ScopedSetStringGuard {
            Fields* f;
            std::string prev;
            ScopedSetStringGuard(Fields* f_, std::string const& next)
                : f(f_), prev(std::move(f_->activeSetString)) {
                f->activeSetString = next;
                ++f->setStringDepth;
            }
            ~ScopedSetStringGuard() {
                --f->setStringDepth;
                f->activeSetString = std::move(prev);
            }
        } guard(fields, text);
        CCTextInputNode::setString(text);
    }

    void refreshLabel() {
        if (m_fields->setStringDepth > 0 || !m_selected || getParentByType<SettingNodeV3>(0)) {
            plainRefresh();
            return;
        }

        auto cfg = readCfg();
        if (!cfgAnimates(cfg)) { plainRefresh(); return; }

        auto oldCps = m_fields->lastCodepoints;
        auto newCps = decodeUtf8Codepoints(m_textField ? m_textField->getString() : "");

        if (oldCps == newCps) {
            CCTextInputNode::refreshLabel();
            settle();
            m_fields->lastCodepoints = std::move(newCps);
            snapshot();
            return;
        }

        // animate only the changed range via common prefix/suffix (by UTF-8 codepoint).
        size_t bound = std::min(oldCps.size(), newCps.size());
        size_t p = 0;
        while (p < bound && oldCps[p] == newCps[p]) ++p;
        size_t suf = 0;
        while (suf < bound - p &&
               oldCps[oldCps.size() - 1 - suf] == newCps[newCps.size() - 1 - suf]) ++suf;

        size_t newStart = p, newEnd = newCps.size() - suf;
        size_t oldStart = p, oldEnd = oldCps.size() - suf;

        std::vector<GlyphShot> ghosts;
        for (size_t i = oldStart; i < oldEnd && i < m_fields->lastShots.size(); ++i)
            ghosts.push_back(m_fields->lastShots[i]);

        CCTextInputNode::refreshLabel();
        m_fields->lastCodepoints = std::move(newCps);

        settle();
        snapshot();

        for (size_t i = newStart; i < newEnd; ++i)
            if (auto g = glyphAt(m_fields->lastCodepoints, i)) popIn(g, cfg);

        ghostOut(ghosts, cfg);
    }
};
