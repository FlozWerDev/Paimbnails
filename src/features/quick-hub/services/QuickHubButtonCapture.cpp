#include "QuickHubButtonCapture.hpp"

#include "QuickButtonSfx.hpp"
#include "QuickHubManager.hpp"
#include "../ui/QuickButtonPopup.hpp"
#include "../../button-skins/ButtonSkinEntry.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/SafeNodeHandle.hpp"
#include "../../../core/RuntimeLifecycle.hpp"

#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/binding/CreatorLayer.hpp>
#include <Geode/binding/GJGarageLayer.hpp>
#include <Geode/binding/GauntletSelectLayer.hpp>
#include <Geode/binding/LevelSelectLayer.hpp>
#include <Geode/binding/MenuLayer.hpp>
#include <Geode/utils/cocos.hpp>
#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>
#include <typeinfo>
#include <unordered_map>

#ifndef _WIN32
#include <cxxabi.h>
#endif

using namespace geode::prelude;

namespace paimon::quickhub {
namespace {

using paimon::loc::tx;

std::string classNameOf(CCObject* obj) {
    if (!obj) return {};
#ifdef _WIN32
    std::string name = typeid(*obj).name();
    if (name.rfind("class ", 0) == 0) name.erase(0, 6);
    if (name.rfind("struct ", 0) == 0) name.erase(0, 7);
#else
    int status = 0;
    std::string name;
    if (char* demangled = abi::__cxa_demangle(typeid(*obj).name(), nullptr, nullptr, &status);
        status == 0 && demangled) {
        name = demangled;
        free(demangled);
    } else {
        name = typeid(*obj).name();
    }
#endif
    // $modify generates derived classes; keep the base name.
    if (auto colons = name.rfind("::"); colons != std::string::npos) {
        name.erase(0, colons + 2);
    }
    return name;
}

// ccmenu and scroll containers inherit cclayer: discard explicitly, they live inside a screen.
bool isGenericLayerClass(std::string const& cls) {
    return cls.empty() || cls == "CCLayer" || cls == "CCLayerColor" ||
           cls == "CCLayerRGBA" || cls == "CCLayerGradient" || cls == "CCNode" ||
           cls == "CCScene" || cls == "CCMenu" || cls == "ScrollLayer" ||
           cls == "ContentLayer" || cls == "CCScrollLayerExt" || cls == "CCContentLayer" ||
           cls == "BoomScrollLayer" || cls == "ListLayer" || cls == "TableView";
}

// outermost gd layer owning the button; inner one is usually a scroll body.
std::string ownerLayerClass(CCNode* node) {
    std::string outermost;
    for (auto* current = node; current; current = current->getParent()) {
        if (!typeinfo_cast<CCLayer*>(current)) continue;
        auto cls = classNameOf(current);
        if (!isGenericLayerClass(cls)) outermost = std::move(cls);
    }
    return outermost;
}

// main scene layer: first cclayer with its own class.
std::string sceneLayerClass(CCScene* scene) {
    if (!scene) return {};
    auto* children = scene->getChildren();
    if (!children) return {};
    for (unsigned int i = 0; i < children->count(); ++i) {
        auto* child = typeinfo_cast<CCLayer*>(children->objectAtIndex(i));
        if (!child) continue;
        auto cls = classNameOf(child);
        if (!isGenericLayerClass(cls)) return cls;
    }
    return {};
}

// early captures stored "ccmenu" as screen; ignoring those keeps the filter from dropping them.
std::string usableOwnerClass(CustomQuickButton const& def) {
    return isGenericLayerClass(def.ownerClass) ? std::string() : def.ownerClass;
}

std::string currentSceneClass() {
    auto* director = CCDirector::get();
    return sceneLayerClass(director ? director->getRunningScene() : nullptr);
}

// several names can point at one atlas crop; always pick the same (shortest, then alpha).
bool betterFrameName(std::string_view candidate, std::string_view current) {
    if (current.empty()) return true;
    bool candGD = candidate.ends_with("_001.png");
    bool currGD = current.ends_with("_001.png");
    if (candGD != currGD) return candGD;
    if (candidate.size() != current.size()) return candidate.size() < current.size();
    return candidate < current;
}

// crop -> name reverse index: sweep would query it hundreds of times, so build once per sheet load.
struct FrameKey {
    CCTexture2D* texture = nullptr;
    int x = 0, y = 0, w = 0, h = 0;
    bool rotated = false;

    bool operator==(FrameKey const&) const = default;
};

struct FrameKeyHash {
    std::size_t operator()(FrameKey const& k) const noexcept {
        std::size_t h = reinterpret_cast<std::uintptr_t>(k.texture);
        h = h * 1099511628211ull ^ static_cast<std::size_t>(k.x);
        h = h * 1099511628211ull ^ static_cast<std::size_t>(k.y);
        h = h * 1099511628211ull ^ static_cast<std::size_t>(k.w);
        h = h * 1099511628211ull ^ static_cast<std::size_t>(k.h);
        h = h * 1099511628211ull ^ static_cast<std::size_t>(k.rotated ? 1 : 0);
        return h;
    }
};

FrameKey keyForFrame(CCSpriteFrame* frame, CCTexture2D* texture) {
    auto rect = frame->getRect();
    return {
        texture,
        static_cast<int>(std::lround(rect.origin.x)),
        static_cast<int>(std::lround(rect.origin.y)),
        static_cast<int>(std::lround(rect.size.width)),
        static_cast<int>(std::lround(rect.size.height)),
        frame->isRotated(),
    };
}

std::unordered_map<FrameKey, std::string, FrameKeyHash> const& frameNameIndex() {
    static std::unordered_map<FrameKey, std::string, FrameKeyHash> index;
    static unsigned int builtFrom = 0;
    static unsigned int builtTextures = 0;

    auto* cache = CCSpriteFrameCache::sharedSpriteFrameCache();
    auto* frames = cache ? cache->m_pSpriteFrames : nullptr;
    if (!frames) return index;
    auto* texCache = CCTextureCache::sharedTextureCache();
    unsigned int const texCount = (texCache && texCache->m_pTextures) ? texCache->m_pTextures->count() : 0;
    if (!index.empty() && frames->count() == builtFrom && texCount == builtTextures) return index;

    index.clear();
    index.reserve(frames->count());
    builtFrom = frames->count();
    builtTextures = texCount;
    for (auto [name, frame] : frames->asExt<std::string_view, CCSpriteFrame>()) {
        // Read m_pobTexture directly so we never trigger synchronous disk loads on lazy sheets.
        if (!frame || !frame->m_pobTexture) continue;
        auto& slot = index[keyForFrame(frame, frame->m_pobTexture)];
        if (betterFrameName(name, slot)) slot = std::string(name);
    }
    return index;
}

std::string frameNameForSprite(CCSprite* sprite) {
    if (!sprite) return {};
    auto* displayed = sprite->displayFrame();
    auto* tex = displayed ? displayed->m_pobTexture : nullptr;
    if (!displayed || !tex) return {};

    auto const& index = frameNameIndex();
    auto found = index.find(keyForFrame(displayed, tex));
    return found == index.end() ? std::string() : found->second;
}

// own sprite wins; else largest child area, so the item returns its icon, not a nine-slice corner.
void collectIconCandidate(CCNode* node, std::string& bestName, float& bestArea) {
    if (!node || typeinfo_cast<CCLabelBMFont*>(node)) return;

    if (auto* sprite = typeinfo_cast<CCSprite*>(node)) {
        auto size = sprite->getContentSize();
        float area = size.width * size.height;
        if (area > 36.f && area > bestArea) {
            if (auto name = frameNameForSprite(sprite); !name.empty()) {
                bestName = std::move(name);
                bestArea = area;
            }
        }
    }

    if (auto* children = node->getChildren()) {
        for (unsigned int i = 0; i < children->count(); ++i) {
            collectIconCandidate(typeinfo_cast<CCNode*>(children->objectAtIndex(i)), bestName, bestArea);
        }
    }
}

std::string findIconFrame(CCNode* node) {
    if (!node) return {};
    if (auto* sprite = typeinfo_cast<CCSprite*>(node)) {
        if (auto own = frameNameForSprite(sprite); !own.empty()) return own;
    }
    std::string best;
    float bestArea = 0.f;
    collectIconCandidate(node, best, bestArea);
    return best;
}

std::string iconFrameOfItem(CCMenuItem* item) {
    auto* spriteItem = typeinfo_cast<CCMenuItemSprite*>(item);
    return spriteItem ? findIconFrame(spriteItem->getNormalImage()) : std::string();
}

// every named frame drawn by the asset, in tree order; labels draw text, not frames.
void collectFrameNames(CCNode* node, std::string& out) {
    if (!node || typeinfo_cast<CCLabelBMFont*>(node)) return;
    if (auto* sprite = typeinfo_cast<CCSprite*>(node)) {
        if (auto name = frameNameForSprite(sprite); !name.empty()) {
            if (!out.empty()) out.push_back('|');
            out += name;
        }
    }
    if (auto* children = node->getChildren()) {
        for (unsigned int i = 0; i < children->count(); ++i) {
            collectFrameNames(typeinfo_cast<CCNode*>(children->objectAtIndex(i)), out);
        }
    }
}

std::string findLabelText(CCNode* node) {
    if (!node) return {};
    if (auto* bm = typeinfo_cast<CCLabelBMFont*>(node)) {
        if (auto const* s = bm->getString()) {
            if (std::string str = s; !str.empty()) return str;
        }
    }
    if (auto* ttf = typeinfo_cast<CCLabelTTF*>(node)) {
        if (auto const* s = ttf->getString()) {
            if (std::string str = s; !str.empty()) return str;
        }
    }
    if (auto* children = node->getChildren()) {
        for (unsigned int i = 0; i < children->count(); ++i) {
            auto text = findLabelText(typeinfo_cast<CCNode*>(children->objectAtIndex(i)));
            if (!text.empty()) return text;
        }
    }
    return {};
}

bool isActuallyVisible(CCNode* node) {
    for (auto* current = node; current; current = current->getParent()) {
        if (!current->isVisible()) return false;
    }
    return true;
}

// disabled ccmenu ignores touches for all its children.
bool isInteractable(CCMenuItem* item) {
    if (!item || !item->isEnabled()) return false;
    if (!isActuallyVisible(item)) return false;
    for (auto* current = item->getParent(); current; current = current->getParent()) {
        if (auto* menu = typeinfo_cast<CCMenu*>(current)) {
            if (!menu->isEnabled()) return false;
        }
    }
    return true;
}

std::vector<int> makeNodePath(CCNode* node, CCScene* scene) {
    std::vector<int> reversePath;
    for (auto* current = node; current && current != scene; current = current->getParent()) {
        auto* parent = current->getParent();
        auto* children = parent ? parent->getChildren() : nullptr;
        if (!children) return {};
        unsigned int index = children->indexOfObject(current);
        if (index == CC_INVALID_INDEX) return {};
        reversePath.push_back(static_cast<int>(index));
    }
    std::ranges::reverse(reversePath);
    return reversePath;
}

// node id path. id-less levels stay empty as wildcards, so other mods can insert containers.
std::vector<std::string> makeIdPath(CCNode* node, CCScene* scene) {
    std::vector<std::string> reversePath;
    for (auto* current = node; current && current != scene; current = current->getParent()) {
        reversePath.push_back(current->getID());
    }
    std::ranges::reverse(reversePath);
    return reversePath;
}

CCNode* resolvePath(CCScene* scene, std::vector<int> const& path) {
    if (path.empty()) return nullptr;
    CCNode* current = scene;
    for (int index : path) {
        auto* children = current ? current->getChildren() : nullptr;
        if (!children || index < 0 || index >= static_cast<int>(children->count())) return nullptr;
        current = typeinfo_cast<CCNode*>(children->objectAtIndex(index));
    }
    return current;
}

// depth-first search for the button matching idpath; dead ends keep searching other branches.
CCMenuItem* resolveIdPath(CCNode* root, std::vector<std::string> const& path, size_t depth,
                          bool requireInteractable = true) {
    if (!root) return nullptr;
    if (depth >= path.size()) {
        auto* item = typeinfo_cast<CCMenuItem*>(root);
        if (!item) return nullptr;
        return !requireInteractable || isInteractable(item) ? item : nullptr;
    }

    auto const& want = path[depth];
    auto* children = root->getChildren();
    if (!children) return nullptr;

    for (unsigned int i = 0; i < children->count(); ++i) {
        auto* child = typeinfo_cast<CCNode*>(children->objectAtIndex(i));
        if (!child) continue;
        // empty stretch in the original path accepts any middle node.
        if (!want.empty() && child->getID() != want) continue;
        if (auto* found = resolveIdPath(child, path, depth + 1, requireInteractable)) return found;
    }
    return nullptr;
}

CCPoint worldCenterOf(CCNode* node) {
    if (!node) return CCPointZero;
    auto size = node->getContentSize();
    return node->convertToWorldSpace(ccp(size.width * 0.5f, size.height * 0.5f));
}

CCPoint normalizedCenterOf(CCNode* node) {
    auto world = worldCenterOf(node);
    auto win = CCDirector::get()->getWinSize();
    if (win.width <= 0.f || win.height <= 0.f) return ccp(-1.f, -1.f);
    return ccp(world.x / win.width, world.y / win.height);
}

// topmost wins: children walk in reverse since cocos orders by z, so a popup button beats the layer below.
CCMenuItem* findButtonAt(CCNode* node, CCPoint worldPoint) {
    if (!node || !node->isVisible()) return nullptr;

    if (auto* children = node->getChildren()) {
        for (int i = static_cast<int>(children->count()) - 1; i >= 0; --i) {
            auto* child = typeinfo_cast<CCNode*>(children->objectAtIndex(i));
            if (auto* found = findButtonAt(child, worldPoint)) return found;
        }
    }

    auto* item = typeinfo_cast<CCMenuItem*>(node);
    if (!item || !isInteractable(item)) return nullptr;
    auto size = item->getContentSize();
    if (size.width <= 0.f || size.height <= 0.f) return nullptr;
    auto local = item->convertToNodeSpace(worldPoint);
    return CCRect(0.f, 0.f, size.width, size.height).containsPoint(local) ? item : nullptr;
}

// two scores: identity tells this button from siblings, total adds shared context; both required.
constexpr long kMinIdentity = 140;
constexpr long kMinConfidence = 320;

struct Score {
    long identity = 0;
    long total = 0;

    bool accepted() const { return identity >= kMinIdentity && total >= kMinConfidence; }
};

Score evaluateCandidate(CCMenuItem* item, CustomQuickButton const& def) {
    Score score;
    auto addIdentity = [&](long points) { score.identity += points; score.total += points; };

    // buttons don't change screen type; node ids repeat across layers, so discard before scoring.
    if (auto wanted = usableOwnerClass(def); !wanted.empty()) {
        auto owner = ownerLayerClass(item);
        if (owner.empty()) score.total -= 60;
        else if (owner != wanted) return score;
        else score.total += 180;
    }

    if (!def.targetNodeId.empty() && item->getID() == def.targetNodeId) addIdentity(900);

    if (!def.labelText.empty()) {
        auto text = findLabelText(item);
        if (!text.empty() && text == def.labelText) addIdentity(380);
    }

    if (!def.icon.empty() && iconFrameOfItem(item) == def.icon) addIdentity(200);
    if (def.tag != 0 && item->getTag() == def.tag) addIdentity(140);

    // position breaks ties between twins (arrows, list rows).
    if (def.relX >= 0.f && def.relY >= 0.f) {
        auto rel = normalizedCenterOf(item);
        float dx = rel.x - def.relX;
        float dy = rel.y - def.relY;
        float dist = std::sqrt(dx * dx + dy * dy);
        if (dist < 0.01f)      addIdentity(220);
        else if (dist < 0.04f) addIdentity(150);
        else if (dist < 0.12f) score.total += 70;
        else if (dist > 0.45f) score.total -= 90;
    }

    if (!def.listenerClass.empty()) {
        auto listener = classNameOf(item->m_pListener);
        if (!listener.empty() && listener == def.listenerClass) score.total += 260;
        else if (!listener.empty()) score.total -= 200; // other listener: other button
    }

    if (!def.itemClass.empty() && classNameOf(item) == def.itemClass) score.total += 90;
    if (!def.parentId.empty()) {
        auto* parent = item->getParent();
        if (parent && parent->getID() == def.parentId) score.total += 120;
    }

    return score;
}

// signals evaluatecandidate can score. without any, a scene sweep can't be trusted.
bool hasAnyIdentity(CustomQuickButton const& def) {
    return !def.targetNodeId.empty() || !def.labelText.empty() || !def.icon.empty() ||
           def.tag != 0 || (def.relX >= 0.f && def.relY >= 0.f);
}

struct ButtonMatch {
    CCMenuItem* item = nullptr;
    Score score;
};

void scanBestButton(CCNode* node, CustomQuickButton const& def, ButtonMatch& best) {
    if (!node || !node->isVisible()) return;

    if (auto* children = node->getChildren()) {
        for (unsigned int i = 0; i < children->count(); ++i) {
            scanBestButton(typeinfo_cast<CCNode*>(children->objectAtIndex(i)), def, best);
        }
    }

    auto* item = typeinfo_cast<CCMenuItem*>(node);
    if (!item || !isInteractable(item)) return;

    auto score = evaluateCandidate(item, def);
    if (!best.item || score.total > best.score.total) {
        best.score = score;
        best.item = item;
    }
}

CCMenuItem* locateButton(CustomQuickButton const& def) {
    auto* director = CCDirector::get();
    auto* scene = director ? director->getRunningScene() : nullptr;
    if (!scene) return nullptr;

    // Heap-leaked SafeNodeHandle cache avoids Geode WeakRefPool and static teardown issues.
    static auto& s_resolved = *new std::unordered_map<std::string, paimon::SafeNodeHandle<CCMenuItem>>();
    static CCScene* s_resolvedScene = nullptr;
    if (scene != s_resolvedScene) {
        s_resolved.clear();
        s_resolvedScene = scene;
    }
    if (!def.id.empty()) {
        if (auto it = s_resolved.find(def.id); it != s_resolved.end()) {
            if (auto item = it->second.lock()) {
                auto wanted = usableOwnerClass(def);
                if (isInteractable(item) &&
                    (wanted.empty() || ownerLayerClass(item) == wanted)) {
                    return item;
                }
            }
            s_resolved.erase(it);
        }
    }
    auto remember = [&](CCMenuItem* item) -> CCMenuItem* {
        if (item && !def.id.empty()) s_resolved[def.id] = item;
        return item;
    };

    // id path first: survives nodes other mods add/remove, needs the button to have an id.
    if (!def.idPath.empty() && !def.idPath.back().empty()) {
        if (auto* item = resolveIdPath(scene, def.idPath, 0)) {
            // ids repeat across screens; check the layer matches.
            auto wanted = usableOwnerClass(def);
            if (wanted.empty() || ownerLayerClass(item) == wanted) return remember(item);
        }
    }

    // 2. full sweep scoring all saved identity.
    if (hasAnyIdentity(def)) {
        ButtonMatch best;
        scanBestButton(scene, def, best);
        if (best.item && best.score.accepted()) return remember(best.item);
    }

    // 3. last resort: original index path.
    if (auto* item = typeinfo_cast<CCMenuItem*>(resolvePath(scene, def.nodePath))) {
        if (isInteractable(item)) {
            // no saved identity: nothing to verify; else the node there must be the same button.
            if (!hasAnyIdentity(def) || evaluateCandidate(item, def).accepted()) return remember(item);
        }
    }

    return nullptr;
}

CCScene* buildSceneForClass(std::string const& cls) {
    if (cls == "MenuLayer")           return MenuLayer::scene(false);
    if (cls == "CreatorLayer")        return CreatorLayer::scene();
    if (cls == "GJGarageLayer")       return GJGarageLayer::scene();
    if (cls == "LevelSelectLayer")    return LevelSelectLayer::scene(0);
    if (cls == "GauntletSelectLayer") return GauntletSelectLayer::scene(0);
    return nullptr;
}

// after a scene change the button doesn't exist until the transition ends; retry a few frames first.
class PendingActivation : public CCNode {
public:
    static void start(CustomQuickButton def) {
        auto* self = get();
        self->m_def = std::move(def);
        self->m_elapsed = 0.f;
        self->setTicking(true);
    }

    static void cancel() {
        get()->setTicking(false);
    }

private:
    static PendingActivation* get() {
        static PendingActivation* s_instance = nullptr;
        if (!s_instance) {
            s_instance = new PendingActivation();
            s_instance->init();
            s_instance->retain();
        }
        return s_instance;
    }

    void setTicking(bool on) {
        if (m_ticking == on) return;
        auto* director = CCDirector::get();
        auto* scheduler = director ? director->getScheduler() : nullptr;
        if (!scheduler) return;

        m_ticking = on;
        if (on) {
            scheduler->scheduleSelector(
                schedule_selector(PendingActivation::onUpdate), this, 0.f, false);
        } else {
            scheduler->unscheduleSelector(
                schedule_selector(PendingActivation::onUpdate), this);
        }
    }

    void onUpdate(float dt) {
        if (paimon::isRuntimeShuttingDown()) {
            setTicking(false);
            return;
        }

        m_elapsed += dt;

        if (auto* item = locateButton(m_def)) {
            setTicking(false);
            activateItemWithQuickButtonSfx(item, m_def);
            return;
        }

        constexpr float kTimeout = 3.f;
        if (m_elapsed >= kTimeout) {
            setTicking(false);
            std::string message = fmt::format(
                fmt::runtime(tx("No encontre \"{}\" en {}.", "Could not find \"{}\" in {}.")),
                m_def.name, friendlyScreenName(m_def.sceneClass));
            PaimonNotify::show(message.c_str(), NotificationIcon::Warning);
        }
    }

    CustomQuickButton m_def;
    float m_elapsed = 0.f;
    bool m_ticking = false;
};

std::string humanName(std::string value) {
    if (auto slash = value.rfind('/'); slash != std::string::npos) value.erase(0, slash + 1);
    if (value.ends_with(".png")) value.resize(value.size() - 4);
    for (char& ch : value) {
        if (ch == '-' || ch == '_') ch = ' ';
    }
    // gd ids end in "_001"; noise in a display name.
    if (value.ends_with(" 001")) value.resize(value.size() - 4);
    while (!value.empty() && value.back() == ' ') value.pop_back();
    if (value.empty()) return tx("Boton rapido", "Quick button");
    value[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(value[0])));
    return value;
}

} // namespace

CustomQuickButton captureButtonIdentity(CCMenuItem* button, CCScene* scene) {
    CustomQuickButton candidate;
    if (!button) return candidate;

    auto* spriteItem = typeinfo_cast<CCMenuItemSprite*>(button);
    std::string icon = spriteItem ? findIconFrame(spriteItem->getNormalImage()) : std::string();
    std::string nodeId = button->getID();
    std::string label = findLabelText(button);

    std::string suggestedSource = !label.empty() ? label
                                : !nodeId.empty() ? nodeId
                                                  : icon;

    candidate.name          = humanName(suggestedSource);
    candidate.targetNodeId  = std::move(nodeId);
    candidate.icon          = std::move(icon);
    candidate.labelText     = std::move(label);
    candidate.nodePath      = makeNodePath(button, scene);
    candidate.idPath        = makeIdPath(button, scene);
    candidate.tag           = button->getTag();
    candidate.itemClass     = classNameOf(button);
    candidate.listenerClass = classNameOf(button->m_pListener);
    candidate.ownerClass    = ownerLayerClass(button);
    candidate.sceneClass    = sceneLayerClass(scene);
    if (auto* parent = button->getParent()) candidate.parentId = parent->getID();

    auto rel = normalizedCenterOf(button);
    candidate.relX = rel.x;
    candidate.relY = rel.y;
    return candidate;
}

std::string screenLayerClassOf(CCNode* node) {
    if (!node || !typeinfo_cast<CCLayer*>(node)) return {};
    auto cls = classNameOf(node);
    return isGenericLayerClass(cls) ? std::string() : cls;
}

std::string usableOwnerClassOf(CustomQuickButton const& def) {
    return usableOwnerClass(def);
}

std::string buttonVisualSignature(CCMenuItem* item) {
    if (!item) return {};
    std::string frames;
    if (auto* toggler = typeinfo_cast<CCMenuItemToggler*>(item)) {
        // both states, so flipping the toggle doesn't change which skins match it.
        for (auto* state : {toggler->m_offButton, toggler->m_onButton}) {
            std::string part;
            if (state) collectFrameNames(state->getNormalImage(), part);
            frames += part;
            frames.push_back('/');
        }
        if (frames == "//") frames.clear();
    } else if (auto* spriteItem = typeinfo_cast<CCMenuItemSprite*>(item)) {
        collectFrameNames(spriteItem->getNormalImage(), frames);
    }
    if (!frames.empty()) return frames;
    // text buttons (buttonsprite) draw a nine-slice with no frame name: the caption is their look.
    auto label = findLabelText(item);
    return label.empty() ? std::string() : "label:" + label;
}

CCMenuItem* locateButtonIn(CCScene* root, CustomQuickButton const& def,
                           std::vector<CCMenuItem*> const& candidates, bool allowSweep) {
    if (!root) return nullptr;
    auto wanted = usableOwnerClass(def);

    // hidden or disabled buttons still count here: their look must survive until they show up.
    if (!def.idPath.empty() && !def.idPath.back().empty()) {
        if (auto* item = resolveIdPath(root, def.idPath, 0, false)) {
            if (wanted.empty() || ownerLayerClass(item) == wanted) return item;
        }
    }
    if (!allowSweep) return nullptr;

    if (hasAnyIdentity(def)) {
        CCMenuItem* best = nullptr;
        Score bestScore;
        for (auto* item : candidates) {
            if (!item) continue;
            auto score = evaluateCandidate(item, def);
            if (!best || score.total > bestScore.total) {
                best = item;
                bestScore = score;
            }
        }
        if (best && bestScore.accepted()) return best;
        return nullptr;
    }

    if (auto* item = typeinfo_cast<CCMenuItem*>(resolvePath(root, def.nodePath))) return item;
    return nullptr;
}

bool handleQuickButtonRightClick() {
    if (QuickButtonPopup::isOpen() || paimon::buttonskin::isButtonSkinUiOpen()) return true;
    auto* director = CCDirector::get();
    auto* scene = director ? director->getRunningScene() : nullptr;
    if (!scene) return false;

    auto* button = findButtonAt(scene, geode::cocos::getMousePos());
    if (!button) return false;

    paimon::buttonskin::openButtonActions(button, scene);
    return true;
}

void openQuickHubButtonPopup(CustomQuickButton candidate) {
    if (QuickButtonPopup::isOpen()) return;
    if (candidate.id.empty()) {
        candidate.id = QuickHubManager::get().makeUniqueCustomId(candidate.name);
    }
    if (auto* popup = QuickButtonPopup::create(std::move(candidate))) popup->show();
}

bool isCustomQuickButtonReachable(std::string const& id) {
    auto definition = QuickHubManager::get().getCustomButton(id);
    if (!definition) return false;
    return locateButton(*definition) != nullptr;
}

bool activateCustomQuickButton(std::string const& id) {
    auto definition = QuickHubManager::get().getCustomButton(id);
    if (!definition) return false;

    auto* director = CCDirector::get();
    if (!director || !director->getRunningScene() || paimon::isRuntimeShuttingDown()) return true;

    if (auto* item = locateButton(*definition)) {
        activateItemWithQuickButtonSfx(item, *definition);
        return true;
    }

    // not here: if we can build its screen, go there and press it.
    if (isNavigableScreen(definition->sceneClass) &&
        currentSceneClass() != definition->sceneClass) {
        if (auto* scene = buildSceneForClass(definition->sceneClass)) {
            PendingActivation::start(*definition);
            director->replaceScene(scene);
            return true;
        }
    }

    PendingActivation::cancel();
    std::string message = definition->sceneClass.empty()
        ? fmt::format(fmt::runtime(tx("\"{}\" no esta en esta pantalla.", "\"{}\" is not on this screen.")), definition->name)
        : fmt::format(fmt::runtime(tx("\"{}\" vive en {}. Abre esa pantalla.", "\"{}\" lives in {}. Open that screen.")),
                      definition->name, friendlyScreenName(definition->sceneClass));
    PaimonNotify::show(message.c_str(), NotificationIcon::Warning);
    return true;
}

} // namespace paimon::quickhub
