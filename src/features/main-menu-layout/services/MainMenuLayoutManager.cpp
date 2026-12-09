#include "../../../utils/FilesystemPath.hpp"
#include "MainMenuLayoutManager.hpp"
#include "MainMenuLayoutSerialization.hpp"
#include "PauseMenuLayout.hpp"
#include "../../../utils/AtomicFileWrite.hpp"
#include "../../../core/modules/ModuleRegistry.hpp"

#include "../ui/MainMenuDrawShapeNode.hpp"
#include "../ui/MainMenuLayoutEditor.hpp"
#include "../../../utils/PauseMenuNodes.hpp"

#include <Geode/cocos/menu_nodes/CCMenuItem.h>
#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/binding/MenuGameLayer.hpp>
#include <Geode/binding/PauseLayer.hpp>
#include <Geode/binding/Slider.hpp>
#include <Geode/binding/SliderTouchLogic.hpp>
#include <Geode/cocos/sprite_nodes/CCSprite.h>
#include <Geode/cocos/sprite_nodes/CCSpriteBatchNode.h>
#include <Geode/cocos/label_nodes/CCLabelBMFont.h>
#include <Geode/utils/file.hpp>
#include <Geode/utils/general.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <functional>
#include <unordered_set>

#ifndef _WIN32
#include <cxxabi.h>
#endif

using namespace geode::prelude;
using namespace cocos2d;

namespace paimon::menu_layout {
namespace {
    constexpr int kConfigVersion = 1;
    constexpr float kPositionEpsilon = 0.05f;
    constexpr float kScaleEpsilon = 0.001f;
    constexpr char const* kShapeNodePrefix = "paimon-draw-shape-"_spr;
    constexpr char const* kShapeContainerID = "paimon-draw-shape-container"_spr;

    std::string afterLastScope(std::string result) {
        auto const pos = result.find_last_of("::");
        if (pos != std::string::npos && pos + 1 < result.size()) {
            return result.substr(pos + 1);
        }
        return result;
    }

    std::string demangleTypeName(char const* name) {
#ifdef _WIN32
        std::string result(name);
        if (result.rfind("class ", 0) == 0) result.erase(0, 6);
        return afterLastScope(std::move(result));
#else
        int status = 0;
        char* demangled = abi::__cxa_demangle(name, nullptr, nullptr, &status);
        if (status == 0 && demangled) {
            std::string result(demangled);
            free(demangled);
            return afterLastScope(std::move(result));
        }
        return afterLastScope(std::string(name));
#endif
    }

    CCNode* shapeContainer(CCNode* root, bool createIfMissing) {
        if (!root) return nullptr;
        if (auto* existing = root->getChildByID(kShapeContainerID)) {
            return existing;
        }
        if (!createIfMissing) return nullptr;

        auto* container = CCNode::create();
        container->setID(kShapeContainerID);
        container->setAnchorPoint({ 0.f, 0.f });
        container->setPosition({ 0.f, 0.f });
        container->setContentSize(CCDirector::get()->getWinSize());
        root->addChild(container, 0);
        return container;
    }

    bool approximatelyEqual(MenuButtonLayout const& a, MenuButtonLayout const& b) {
        return std::abs(a.position.x - b.position.x) <= kPositionEpsilon &&
               std::abs(a.position.y - b.position.y) <= kPositionEpsilon &&
               std::abs(a.scale - b.scale) <= kScaleEpsilon &&
               std::abs(a.scaleX - b.scaleX) <= kScaleEpsilon &&
               std::abs(a.scaleY - b.scaleY) <= kScaleEpsilon &&
               std::abs(a.rotation - b.rotation) <= kScaleEpsilon &&
               std::abs(a.opacity - b.opacity) <= kScaleEpsilon &&
               a.hidden == b.hidden &&
               a.locked == b.locked &&
               a.layer == b.layer &&
               a.linkGroup == b.linkGroup &&
               a.hasColor == b.hasColor &&
               a.color.r == b.color.r &&
               a.color.g == b.color.g &&
               a.color.b == b.color.b &&
               a.fontFile == b.fontFile;
    }

    bool shouldSkipDecorNode(CCNode* node) {
        if (!node) return true;
        if (typeinfo_cast<MenuGameLayer*>(node)) return true;
        auto id = std::string(node->getID());
        if (id.find("paimon-bg-container") != std::string::npos) return true;
        if (id.find("paimon-layerbg-container") != std::string::npos) return true;
        if (id.find("paimon-bg-sprite") != std::string::npos) return true;
        if (id.find("paimon-video-update") != std::string::npos) return true;
        if (id.find("paimon-we-credit-label") != std::string::npos) return true;
        if (id.find("paimon-ambient-") != std::string::npos) return true;
        if (id.find("paimon-glass-") != std::string::npos) return true;
        if (id.find("paimon-hidden-") != std::string::npos) return true;
        if (id.find("paimon-pet-") != std::string::npos) return true;
        if (id.find("paimon-levelinfo-pixel-bg") != std::string::npos) return true;
        if (id.find("paimon-levelinfo-pixel-overlay") != std::string::npos) return true;
        if (id.find("paimon-levelinfo-extra-darkness") != std::string::npos) return true;
        if (id.find("paimon-levelinfo-menu-scroller") != std::string::npos) return true;
        if (id == kShapeContainerID) return true;
        if (id == "main-menu-bg" || id == "background" || id == "bg") return true;
        return false;
    }

    int childIndex(CCNode* node) {
        if (!node || !node->getParent()) return 0;

        int index = 0;
        if (auto* children = node->getParent()->getChildren()) {
            for (auto* child : CCArrayExt<CCNode*>(children)) {
                if (!child) continue;
                if (child == node) break;
                if (shouldSkipDecorNode(child)) continue;
                ++index;
            }
        }
        return index;
    }

    std::string sanitizeSegment(std::string segment) {
        std::replace(segment.begin(), segment.end(), '/', '>');
        return segment;
    }

    std::string nodeSegment(CCNode* node) {
        if (!node) return "null";

        auto id = std::string(node->getID());
        if (!id.empty()) {
            return sanitizeSegment(id);
        }

        auto index = childIndex(node);
        if (typeinfo_cast<CCMenuItem*>(node)) {
            return fmt::format("button@{}", index);
        }
        if (typeinfo_cast<CCMenu*>(node)) {
            return fmt::format("menu@{}", index);
        }
        return fmt::format("node@{}", index);
    }

    std::string joinPath(std::vector<std::string> const& segments) {
        std::string result;
        for (size_t i = 0; i < segments.size(); ++i) {
            if (i != 0) result += "/";
            result += segments[i];
        }
        return result;
    }

    std::string buttonKey(CCMenuItem* item, CCNode* root) {
        std::vector<std::string> segments;
        for (CCNode* current = item; current && current != root; current = current->getParent()) {
            segments.push_back(nodeSegment(current));
        }
        std::reverse(segments.begin(), segments.end());
        return fmt::format("{}/{}", MainMenuLayoutManager::rootClassName(root), joinPath(segments));
    }

    std::string buttonLabel(CCMenu* menu, CCNode* node, std::string const& key) {
        auto menuID = std::string(menu ? menu->getID() : "");
        auto itemID = std::string(node ? node->getID() : "");

        if (!menuID.empty() && !itemID.empty()) {
            return fmt::format("{} / {}", menuID, itemID);
        }
        if (!itemID.empty()) {
            return itemID;
        }
        if (!menuID.empty()) {
            return fmt::format("{} / item", menuID);
        }
        return key;
    }

    bool containsKey(std::vector<EditableMenuButton> const& out, std::string const& key) {
        for (auto const& item : out) {
            if (item.key == key) return true;
        }
        return false;
    }

    void addStandaloneNode(CCNode* root, std::vector<EditableMenuButton>& out, char const* id, char const* label) {
        if (!root) return;

        auto* node = root->getChildByIDRecursive(id);
        if (!node) return;

        auto key = fmt::format("{}/labels/{}", MainMenuLayoutManager::rootClassName(root), sanitizeSegment(id));
        if (containsKey(out, key)) return;

        out.push_back({
            nullptr,
            node,
            {},
            key,
            label,
        });
    }

    void collectButtonsRecursive(CCNode* node, CCNode* root, std::vector<EditableMenuButton>& out) {
        if (!node) return;

        if (typeinfo_cast<PauseLayer*>(root)) {
            constexpr std::pair<std::string_view, char const*> widgets[] = {
                {"progress-bar", "Session progress"},
                {"normal-progress-bar", "Normal progress"},
                {"practice-progress-bar", "Practice progress"},
                {"music-slider", "Music volume"},
                {"sfx-slider", "SFX volume"},
                {"coin-container", "Coins"},
                {"startpos-container", "Start positions"},
            };
            for (auto const& [id, label] : widgets) {
                if (node->getID() != id) continue;
                auto* menu = typeinfo_cast<CCMenu*>(node);
                if (auto* slider = typeinfo_cast<Slider*>(node)) menu = slider->m_touchLogic;
                out.push_back({menu, node, {},
                    fmt::format("{}/widgets/{}", MainMenuLayoutManager::rootClassName(root), id), label});
                return;
            }
        }

        if (auto* menu = typeinfo_cast<CCMenu*>(node)) {
            if (auto* children = menu->getChildren()) {
                for (auto* child : CCArrayExt<CCNode*>(children)) {
                    auto* item = typeinfo_cast<CCMenuItem*>(child);
                    if (!item) continue;

                    auto key = buttonKey(item, root);
                    out.push_back({
                        menu,
                        item,
                        {},
                        key,
                        buttonLabel(menu, item, key),
                    });
                }
            }
        }

        if (auto* children = node->getChildren()) {
            for (auto* child : CCArrayExt<CCNode*>(children)) {
                collectButtonsRecursive(child, root, out);
            }
        }
    }

    bool hasMenuItemAncestor(CCNode* node, CCNode* root) {
        for (CCNode* p = node ? node->getParent() : nullptr; p && p != root; p = p->getParent()) {
            if (typeinfo_cast<CCMenuItem*>(p)) return true;
        }
        return false;
    }

    bool isProtectedBackgroundLayoutKey(std::string const& key) {
        return key.find("/paimon-bg-container/") != std::string::npos ||
               key.find("/paimon-layerbg-container/") != std::string::npos ||
               key.find("/paimon-bg-sprite") != std::string::npos ||
               key.find("/main-menu-bg") != std::string::npos;
    }

    std::string decorNodePathKey(CCNode* leaf, CCNode* root) {
        std::vector<std::string> segments;
        for (CCNode* current = leaf; current && current != root; current = current->getParent()) {
            segments.push_back(nodeSegment(current));
        }
        std::reverse(segments.begin(), segments.end());
        return fmt::format("{}/decor/{}", MainMenuLayoutManager::rootClassName(root), joinPath(segments));
    }

    std::string trimLabelText(std::string const& text, size_t maxLen) {
        if (text.size() <= maxLen) return text;
        return text.substr(0, maxLen) + "...";
    }

    void gatherDecorFonts(CCNode* node, CCNode* root, std::vector<CCLabelBMFont*>& outFonts,
                          std::unordered_set<CCNode*> const& claimed,
                          std::unordered_map<std::string, MenuButtonLayout> const* custom) {
        if (!node) return;
        if (claimed.contains(node)) return;

        // skip background containers, effects, and the animated player layer.
        if (node != root && shouldSkipDecorNode(node)) return;

        if (node != root && !claimed.count(node)) {
            if (auto* label = typeinfo_cast<CCLabelBMFont*>(node)) {
                if (!hasMenuItemAncestor(label, root)) {
                    auto* txt = label->getString();
                    if (txt && txt[0] != '\0') {
                        bool const keep = label->isVisible() ||
                            (custom && custom->contains(decorNodePathKey(label, root)));
                        if (keep) outFonts.push_back(label);
                    }
                }
            }
        }

        if (auto* children = node->getChildren()) {
            for (auto* child : CCArrayExt<CCNode*>(children)) {
                gatherDecorFonts(child, root, outFonts, claimed, custom);
            }
        }
    }

    // adjacent bmfont labels sharing parent and line go in one entry.
    void emitGroupedDecorLabels(CCNode* root, std::vector<EditableMenuButton>& out, int& decorCount,
                                std::unordered_set<CCNode*> const& claimed,
                                std::unordered_map<std::string, MenuButtonLayout> const* custom) {
        if (!root) return;

        std::vector<CCLabelBMFont*> gathered;
        gatherDecorFonts(root, root, gathered, claimed, custom);
        std::unordered_map<CCNode*, std::vector<CCLabelBMFont*>> byParent;
        byParent.reserve(32);

        for (auto* lbl : gathered) {
            auto* parent = lbl->getParent();
            if (!parent) continue;
            byParent[parent].push_back(lbl);
        }

        constexpr float kGapPx = 48.f;
        constexpr float kDyPx = 10.f;

        for (auto& [parent, vec] : byParent) {
            (void)parent;
            std::sort(vec.begin(), vec.end(), [](CCLabelBMFont* a, CCLabelBMFont* b) {
                return a->boundingBox().getMinX() < b->boundingBox().getMinX();
            });

            std::vector<std::vector<CCLabelBMFont*>> runs;
            for (auto* cur : vec) {
                if (runs.empty()) {
                    runs.push_back({ cur });
                    continue;
                }

                auto* prev = runs.back().back();
                float gap = cur->boundingBox().getMinX() - prev->boundingBox().getMaxX();
                float dy = std::fabs(cur->getPositionY() - prev->getPositionY());
                if (gap <= kGapPx && dy <= kDyPx) {
                    runs.back().push_back(cur);
                } else {
                    runs.push_back({ cur });
                }
            }

            for (auto const& run : runs) {
                if (decorCount >= 300 || run.empty()) continue;

                CCLabelBMFont* anchor = run.front();

                EditableMenuButton eb;
                eb.menu = nullptr;
                eb.node = anchor;
                for (size_t i = 1; i < run.size(); ++i) {
                    eb.labelGroupFollowers.push_back(run[i]);
                }

                std::string stitched;
                for (auto* l : run) {
                    auto* s = l->getString();
                    if (s) stitched += std::string(s);
                }
                while (!stitched.empty() && stitched.front() == ' ') stitched.erase(stitched.begin());
                while (!stitched.empty() && stitched.back() == ' ') stitched.pop_back();
                eb.key = decorNodePathKey(anchor, root);
                eb.label = fmt::format("Label: {}", trimLabelText(stitched.empty() ? "text" : stitched, 48));

                if (containsKey(out, eb.key)) continue;

                out.push_back(std::move(eb));
                ++decorCount;
            }
        }
    }

    void collectDecorSpritesRecursive(CCNode* node, CCNode* root, std::vector<EditableMenuButton>& out, int& decorCount,
                                      std::unordered_set<CCNode*> const& claimed,
                                      std::unordered_map<std::string, MenuButtonLayout> const* custom) {
        if (!node || decorCount >= 300) return;
        if (claimed.contains(node)) return;

        // skip background containers, effects, and the animated player layer.
        if (node != root && shouldSkipDecorNode(node)) return;

    // skip per-glyph bmfont children.
        if (typeinfo_cast<CCLabelBMFont*>(node)) {
            return;
        }

    // do not recurse into batched sprites.
        bool isBatchNode = typeinfo_cast<CCSpriteBatchNode*>(node) != nullptr;

        if (node != root && !claimed.count(node)) {
            if (auto* sprite = typeinfo_cast<CCSprite*>(node)) {
                if (!hasMenuItemAncestor(sprite, root)) {
                    auto sz = sprite->getContentSize();
                    float w = std::abs(sz.width * sprite->getScaleX());
                    float h = std::abs(sz.height * sprite->getScaleY());
                    if (w >= 10.f && h >= 10.f && w <= 900.f && h <= 900.f) {
                        auto key = decorNodePathKey(sprite, root);
                        bool const keep = sprite->isVisible() || (custom && custom->contains(key));
                        if (keep && !containsKey(out, key)) {
                            std::string slug;
                            auto nodeId = std::string(sprite->getID());
                            if (!nodeId.empty()) {
                                slug = sanitizeSegment(nodeId);
                            } else if (auto* fr = sprite->displayFrame()) {
                                std::string const& fn = fr->getFrameName();
                                if (!fn.empty()) {
                                    slug = sanitizeSegment(std::string(fn.c_str()));
                                }
                            }
                            if (slug.empty()) slug = "icon";
                            out.push_back({
                                nullptr,
                                sprite,
                                {},
                                key,
                                fmt::format("Sprite: {}", trimLabelText(slug, 40)),
                            });
                            ++decorCount;
                        }
                    }
                }
            }
        }

        if (isBatchNode) return;

        if (auto* children = node->getChildren()) {
            for (auto* child : CCArrayExt<CCNode*>(children)) {
                collectDecorSpritesRecursive(child, root, out, decorCount, claimed, custom);
            }
        }
    }

    // levelinfo layouts use non-empty ids so entries survive level changes.
    void collectStableRecursive(CCNode* node, CCNode* root, std::vector<EditableMenuButton>& out,
                                std::unordered_set<std::string>& keys,
                                std::unordered_map<std::string, MenuButtonLayout> const* custom) {
        if (!node) return;
        if (node != root && shouldSkipDecorNode(node)) return;

        if (auto* menu = typeinfo_cast<CCMenu*>(node)) {
            if (auto* children = menu->getChildren()) {
                for (auto* child : CCArrayExt<CCNode*>(children)) {
                    auto* item = typeinfo_cast<CCMenuItem*>(child);
                    if (!item) continue;
                    auto id = std::string(item->getID());
                    if (id.empty()) continue;
                    auto key = fmt::format("{}/btn/{}", MainMenuLayoutManager::rootClassName(root), sanitizeSegment(id));
                    if (!keys.insert(key).second) continue;
                    out.push_back({ menu, item, {}, key, id });
                }
            }
        }

        if (node != root && !typeinfo_cast<CCMenuItem*>(node) && !hasMenuItemAncestor(node, root)) {
            auto id = std::string(node->getID());
            if (!id.empty()) {
                if (auto* label = typeinfo_cast<CCLabelBMFont*>(node)) {
                    auto key = fmt::format("{}/lbl/{}", MainMenuLayoutManager::rootClassName(root), sanitizeSegment(id));
                    if ((label->isVisible() || (custom && custom->contains(key))) && keys.insert(key).second) {
                        out.push_back({ nullptr, node, {}, key, id });
                    }
                } else if (auto* sprite = typeinfo_cast<CCSprite*>(node)) {
                    auto sz = sprite->getContentSize();
                    float w = std::abs(sz.width * sprite->getScaleX());
                    float h = std::abs(sz.height * sprite->getScaleY());
                    auto key = fmt::format("{}/spr/{}", MainMenuLayoutManager::rootClassName(root), sanitizeSegment(id));
                    if ((sprite->isVisible() || (custom && custom->contains(key))) && w >= 10.f && h >= 10.f && w <= 900.f && h <= 900.f) {
                        if (keys.insert(key).second) out.push_back({ nullptr, node, {}, key, id });
                    }
                }
            }
        }

        if (typeinfo_cast<CCLabelBMFont*>(node)) return;

        if (auto* children = node->getChildren()) {
            for (auto* child : CCArrayExt<CCNode*>(children)) {
                collectStableRecursive(child, root, out, keys, custom);
            }
        }
    }


}

MainMenuLayoutManager& MainMenuLayoutManager::get() {
    // Heap-leaked so Ref<CCNode> never runs in atexit after Cocos2d teardown.
    static auto* instance = new MainMenuLayoutManager();
    return *instance;
}

std::filesystem::path MainMenuLayoutManager::configPath() const {
    return paimon::paths::toStdPath(Mod::get()->getSaveDir()) / "main_menu_layout.json";
}

void MainMenuLayoutManager::ensureLoaded() {
    if (!m_loaded) {
        this->load();
    }
}

void MainMenuLayoutManager::load() {
    if (m_loaded) return;
    m_loaded = true;

    m_defaults.clear();
    m_custom.clear();
    m_shapes.clear();
    m_labelFollowerOffsets.clear();

    auto raw = geode::utils::file::readString(paimon::paths::toSdkPath(this->configPath())).unwrapOr("");
    if (raw.empty()) {
        return;
    }

    auto parsed = matjson::parse(raw);
    if (parsed.isErr()) {
        log::warn("[MainMenuLayout] Failed to parse layout config");
        return;
    }

    auto root = parsed.unwrap();

    if (auto defaults = root["defaults"].asArray()) {
        for (auto const& entry : defaults.unwrap()) {
            auto key = entry["key"].asString().unwrapOr("");
            if (key.empty() || isProtectedBackgroundLayoutKey(key)) continue;
            m_defaults[key] = layoutFromJson(entry);
        }
    }

    if (auto custom = root["custom"].asArray()) {
        for (auto const& entry : custom.unwrap()) {
            auto key = entry["key"].asString().unwrapOr("");
            if (key.empty() || isProtectedBackgroundLayoutKey(key)) continue;
            m_custom[key] = layoutFromJson(entry);
        }
    }

    m_shapes.clear();
    if (auto shapes = root["shapes"].asArray()) {
        for (auto const& entry : shapes.unwrap()) {
            auto shape = shapeFromJson(entry);
            if (!shape.id.empty()) {
                m_shapes.push_back(std::move(shape));
            }
        }
    }

    if (auto loff = root["labelFollowerOffsets"].asArray()) {
        for (auto const& entry : loff.unwrap()) {
            auto key = entry["key"].asString().unwrapOr("");
            if (key.empty()) continue;
            auto oaOpt = entry["offsets"].asArray();
            if (!oaOpt) continue;
            std::vector<CCPoint> pts;
            for (auto const& pt : oaOpt.unwrap()) {
                float ox = static_cast<float>(pt["x"].asDouble().unwrapOr(0.0));
                float oy = static_cast<float>(pt["y"].asDouble().unwrapOr(0.0));
                pts.emplace_back(ox, oy);
            }
            m_labelFollowerOffsets[key] = std::move(pts);
        }
    }
}

LayoutSnapshot MainMenuLayoutManager::exportCustomSnapshot() {
    ensureLoaded();
    return {m_custom, m_shapes};
}

bool MainMenuLayoutManager::replaceCustomSnapshot(LayoutSnapshot const& snapshot) {
    ensureLoaded();
    // machine-specific defaults and follower offsets are never shared.
    auto root = serializeConfig();
    root["custom"] = matjson::Value::array();
    root["shapes"] = matjson::Value::array();
    m_custom.clear();
    for (auto const& [key, layout] : snapshot.buttons) {
        if (isProtectedBackgroundLayoutKey(key)) continue;
        root["custom"].push(layoutToJson(key, layout));
        m_custom[key] = layout;
    }
    for (auto const& shape : snapshot.shapes) root["shapes"].push(shapeToJson(shape));
    if (!paimon::file::writeAtomically(configPath(), root.dump())) return false;
    m_shapes = snapshot.shapes;
    ++m_customRevision;
    return true;
}

matjson::Value MainMenuLayoutManager::serializeConfig() const {
    matjson::Value root = matjson::makeObject({});
    root["version"] = kConfigVersion;

    matjson::Value defaults = matjson::Value::array();
    for (auto const& [key, layout] : m_defaults) {
        defaults.push(layoutToJson(key, layout));
    }
    root["defaults"] = defaults;

    matjson::Value custom = matjson::Value::array();
    for (auto const& [key, layout] : m_custom) {
        custom.push(layoutToJson(key, layout));
    }
    root["custom"] = custom;

    matjson::Value shapes = matjson::Value::array();
    for (auto const& shape : m_shapes) {
        shapes.push(shapeToJson(shape));
    }
    root["shapes"] = shapes;

    matjson::Value loff = matjson::Value::array();
    for (auto const& [key, offs] : m_labelFollowerOffsets) {
        if (offs.empty()) continue;
        matjson::Value entry = matjson::makeObject({});
        entry["key"] = key;
        matjson::Value arr = matjson::Value::array();
        for (auto const& p : offs) {
            matjson::Value xy = matjson::makeObject({});
            xy["x"] = static_cast<double>(p.x);
            xy["y"] = static_cast<double>(p.y);
            arr.push(std::move(xy));
        }
        entry["offsets"] = std::move(arr);
        loff.push(std::move(entry));
    }
    root["labelFollowerOffsets"] = loff;

    return root;
}

void MainMenuLayoutManager::save() {
    this->ensureLoaded();
    auto root = serializeConfig();

    auto path = this->configPath();
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);

    auto text = root.dump(matjson::TAB_INDENTATION);
    if (!paimon::file::writeAtomically(path, text)) {
        log::error("[MainMenuLayout] Failed to write config");
    }
}

std::vector<EditableMenuButton> MainMenuLayoutManager::collectButtons(CCNode* root) const {
    std::vector<EditableMenuButton> buttons;
    if (!root) return buttons;

    // levelinfo varies by level; use stable ids only.
    if (rootClassName(root) == "LevelInfoLayer") {
        std::unordered_set<std::string> keys;
        collectStableRecursive(root, root, buttons, keys, &m_custom);
        return buttons;
    }

    collectButtonsRecursive(root, root, buttons);
    addStandaloneNode(root, buttons, "main-title", "Geometry Dash Title");
    addStandaloneNode(root, buttons, "player-username", "Profile Username");

    // claim existing buttons so decoration collectors cannot duplicate them.
    std::unordered_set<CCNode*> claimed;
    claimed.reserve(buttons.size() * 2);
    for (auto const& b : buttons) {
        if (b.node) claimed.insert(b.node.data());
        for (auto const& f : b.labelGroupFollowers) {
            if (f) claimed.insert(f.data());
        }
    }

    int decorCount = 0;
    emitGroupedDecorLabels(root, buttons, decorCount, claimed, &m_custom);
    collectDecorSpritesRecursive(root, root, buttons, decorCount, claimed, &m_custom);
    return buttons;
}

void MainMenuLayoutManager::captureDefaultsAndApply(CCNode* root) {
    if (!paimon::modules::isEnabled("paimbnails.menulayout.menu")) return;
    this->ensureLoaded();
    if (!root) return;

    auto* pause = typeinfo_cast<PauseLayer*>(root);
    if (pause && MainMenuLayoutEditor::isActive()) return;
    bool const arrangedPause = pause && arrangePauseMenu(pause);
    auto const freshPauseDefault = [&](EditableMenuButton const& button) {
        return arrangedPause && button.menu &&
            (button.menu == findPauseButtonMenu(pause, "left-button-menu") ||
             button.menu == findPauseButtonMenu(pause, "right-button-menu") ||
             button.menu == findPauseButtonMenu(pause, "center-button-menu"));
    };

    auto buttons = this->collectButtons(root);
    bool changed = false;

    // refresh geometry for mode-dependent native controls; retain their original
    // visibility and styling even after custom layouts have been applied.
    for (auto const& button : buttons) {
        if (!button.node) continue;
        auto const current = this->readLayout(button.node);
        auto const previous = m_sessionDefaults.find(button.key);
        if (freshPauseDefault(button)) {
            auto layout = previous == m_sessionDefaults.end() ? current : previous->second;
            layout.position = current.position;
            layout.scale = current.scale;
            layout.scaleX = current.scaleX;
            layout.scaleY = current.scaleY;
            m_sessionDefaults[button.key] = layout;
        } else if (m_custom.find(button.key) == m_custom.end() || previous == m_sessionDefaults.end()) {
            // Keep live session defaults up-to-date while unmodified so late mod/RowLayout updates
            // aren't overwritten by stale disk defaults.
            m_sessionDefaults[button.key] = current;
        }
    }

    // menulayer and pauselayer are stable; no dynamic-scene path is needed.

    for (auto const& button : buttons) {
        if (!button.node) continue;
        if (freshPauseDefault(button)) {
            auto const& layout = m_sessionDefaults.at(button.key);
            auto const previous = m_defaults.find(button.key);
            if (previous == m_defaults.end() || !approximatelyEqual(previous->second, layout)) {
                m_defaults[button.key] = layout;
                changed = true;
            }
            continue;
        }
        if (m_defaults.find(button.key) != m_defaults.end()) continue;
        m_defaults[button.key] = this->readLayout(button.node);
        if (!button.labelGroupFollowers.empty()) {
            CCPoint anch = button.node->getPosition();
            std::vector<CCPoint> offs;
            offs.reserve(button.labelGroupFollowers.size());
            for (auto& f : button.labelGroupFollowers) {
                if (!f) continue;
                offs.push_back(ccpSub(f->getPosition(), anch));
            }
            m_labelFollowerOffsets[button.key] = std::move(offs);
        }
        changed = true;
    }

    for (auto const& button : buttons) {
        if (!button.node || button.labelGroupFollowers.empty()) continue;
        auto itOff = m_labelFollowerOffsets.find(button.key);
        if (itOff != m_labelFollowerOffsets.end() &&
            itOff->second.size() == button.labelGroupFollowers.size()) {
            continue;
        }
        CCPoint anch = button.node->getPosition();
        std::vector<CCPoint> offs;
        offs.reserve(button.labelGroupFollowers.size());
        for (auto& f : button.labelGroupFollowers) {
            if (!f) continue;
            offs.push_back(ccpSub(f->getPosition(), anch));
        }
        m_labelFollowerOffsets[button.key] = std::move(offs);
        changed = true;
    }

    if (changed) {
        this->save();
    }

    // disable axislayout or later updatelayout() calls will reset custom positions.
    std::unordered_set<CCMenu*> menusWithCustom;
    for (auto const& button : buttons) {
        if (!button.node) continue;
        if (m_custom.find(button.key) == m_custom.end()) continue;
        if (button.menu) {
            menusWithCustom.insert(button.menu);
        }
    }
    for (auto* menu : menusWithCustom) {
        if (menu && menu->getLayout()) {
            menu->setLayout(nullptr);
        }
    }

    for (auto const& button : buttons) {
        if (!button.node) continue;

        auto it = m_custom.find(button.key);
        if (it == m_custom.end()) continue;

        MenuButtonLayout effective = it->second;

        MainMenuLayoutManager::applyLayout(button, effective);
    }

    // shapes belong to menulayer/pauselayer, not levelinfolayer.
    if (rootClassName(root) != "LevelInfoLayer") {
        this->syncShapes(root, m_shapes);
    }
}

void MainMenuLayoutManager::applyCustom(CCNode* root) {
    if (!paimon::modules::isEnabled("paimbnails.menulayout.menu")) return;
    this->ensureLoaded();
    if (!root) return;

    auto* pause = typeinfo_cast<PauseLayer*>(root);
    if (pause && MainMenuLayoutEditor::isActive()) return;

    auto buttons = this->collectButtons(root);

    // Record live vanilla geometry into m_sessionDefaults before applying any custom layout.
    for (auto const& button : buttons) {
        if (!button.node) continue;
        if (m_sessionDefaults.find(button.key) == m_sessionDefaults.end()) {
            m_sessionDefaults[button.key] = this->readLayout(button.node);
        }
    }

    // disable axislayout or a later updatelayout() would reset the positions.
    std::unordered_set<CCMenu*> menusWithCustom;
    for (auto const& button : buttons) {
        if (!button.node) continue;
        if (m_custom.find(button.key) == m_custom.end()) continue;
        if (button.menu) menusWithCustom.insert(button.menu);
    }
    for (auto* menu : menusWithCustom) {
        if (menu && menu->getLayout()) menu->setLayout(nullptr);
    }

    for (auto const& button : buttons) {
        if (!button.node) continue;
        auto it = m_custom.find(button.key);
        if (it == m_custom.end()) continue;
        MainMenuLayoutManager::applyLayout(button, it->second);
    }

    if (rootClassName(root) != "LevelInfoLayer") {
        this->syncShapes(root, m_shapes);
    }
}

void MainMenuLayoutManager::applyDefaults(CCNode* root) {
    this->ensureLoaded();
    if (!root) return;

    auto buttons = this->collectButtons(root);
    bool changed = false;

    for (auto const& button : buttons) {
        if (!button.node) continue;
        if (m_defaults.find(button.key) != m_defaults.end()) continue;
        m_defaults[button.key] = this->readLayout(button.node);
        if (!button.labelGroupFollowers.empty()) {
            CCPoint anch = button.node->getPosition();
            std::vector<CCPoint> offs;
            offs.reserve(button.labelGroupFollowers.size());
            for (auto& f : button.labelGroupFollowers) {
                if (!f) continue;
                offs.push_back(ccpSub(f->getPosition(), anch));
            }
            m_labelFollowerOffsets[button.key] = std::move(offs);
        }
        changed = true;
    }

    if (changed) {
        this->save();
    }

    for (auto const& button : buttons) {
        if (!button.node) continue;

        auto sessIt = m_sessionDefaults.find(button.key);
        if (sessIt != m_sessionDefaults.end()) {
            MainMenuLayoutManager::applyLayout(button, sessIt->second);
            continue;
        }
        auto it = m_defaults.find(button.key);
        if (it == m_defaults.end()) continue;
        MainMenuLayoutManager::applyLayout(button, it->second);
    }

    this->syncShapes(root, {});
}

void MainMenuLayoutManager::applySnapshot(std::vector<EditableMenuButton> const& buttons, LayoutSnapshot const& snapshot, CCNode* root) {
    this->ensureLoaded();

    for (auto const& button : buttons) {
        if (!button.node) continue;

        auto it = snapshot.buttons.find(button.key);
        if (it != snapshot.buttons.end()) {
            MainMenuLayoutManager::applyLayout(button, it->second);
            continue;
        }

        if (auto sess = this->getSessionDefaultLayout(button.key)) {
            MainMenuLayoutManager::applyLayout(button, *sess);
        } else if (auto def = this->getDefaultLayout(button.key)) {
            MainMenuLayoutManager::applyLayout(button, *def);
        }
    }

    this->syncShapes(root, snapshot.shapes);
}

void MainMenuLayoutManager::commit(std::vector<EditableMenuButton> const& buttons, CCNode* root) {
    this->ensureLoaded();

    bool changed = false;
    for (auto const& button : buttons) {
        if (!button.node) continue;

        auto current = this->readLayout(button.node);

        auto sessIt = m_sessionDefaults.find(button.key);
        auto defaultIt = m_defaults.find(button.key);
        MenuButtonLayout const* baseline = (sessIt != m_sessionDefaults.end())
            ? &sessIt->second
            : (defaultIt != m_defaults.end() ? &defaultIt->second : nullptr);
        if (!baseline) {
            m_defaults[button.key] = current;
            changed = true;
            continue;
        }

    // stable scenes can store the live position directly.
        MenuButtonLayout toStore = current;

        if (approximatelyEqual(toStore, *baseline)) {
            auto customIt = m_custom.find(button.key);
            if (customIt != m_custom.end()) {
                m_custom.erase(customIt);
                changed = true;
            }
            continue;
        }

        auto customIt = m_custom.find(button.key);
        if (customIt == m_custom.end() || !approximatelyEqual(customIt->second, toStore)) {
            m_custom[button.key] = toStore;
            changed = true;
        }
    }

    auto capturedShapes = captureShapes(root);
    if (capturedShapes.size() != m_shapes.size()) {
        m_shapes = std::move(capturedShapes);
        changed = true;
    } else {
        for (size_t i = 0; i < capturedShapes.size(); ++i) {
            auto const& lhs = capturedShapes[i];
            auto const& rhs = m_shapes[i];
            if (lhs.id != rhs.id || lhs.kind != rhs.kind ||
                std::abs(lhs.position.x - rhs.position.x) > kPositionEpsilon ||
                std::abs(lhs.position.y - rhs.position.y) > kPositionEpsilon ||
                std::abs(lhs.scale - rhs.scale) > kScaleEpsilon ||
                std::abs(lhs.scaleX - rhs.scaleX) > kScaleEpsilon ||
                std::abs(lhs.scaleY - rhs.scaleY) > kScaleEpsilon ||
                std::abs(lhs.opacity - rhs.opacity) > kScaleEpsilon ||
                lhs.hidden != rhs.hidden ||
                std::abs(lhs.width - rhs.width) > kPositionEpsilon ||
                std::abs(lhs.height - rhs.height) > kPositionEpsilon ||
                std::abs(lhs.cornerRadius - rhs.cornerRadius) > kPositionEpsilon ||
                lhs.color.r != rhs.color.r || lhs.color.g != rhs.color.g || lhs.color.b != rhs.color.b ||
                lhs.zOrder != rhs.zOrder ||
                lhs.layer != rhs.layer ||
                lhs.linkGroup != rhs.linkGroup) {
                m_shapes = std::move(capturedShapes);
                changed = true;
                break;
            }
        }
    }

    if (changed) {
        this->save();
    }
}

void MainMenuLayoutManager::resetAll() {
    this->ensureLoaded();
    if (m_custom.empty() && m_shapes.empty()) return;
    m_custom.clear();
    m_shapes.clear();
    this->save();
}

void MainMenuLayoutManager::mergeCustomFromButtons(std::unordered_map<std::string, MenuButtonLayout> const& buttons) {
    this->ensureLoaded();

    bool changed = false;
    for (auto const& [key, layout] : buttons) {
        auto def = this->getSessionDefaultLayout(key);
        if (!def) def = this->getDefaultLayout(key);
        if (def && approximatelyEqual(layout, *def)) {
            if (m_custom.erase(key) > 0) changed = true;
            continue;
        }
        auto it = m_custom.find(key);
        if (it == m_custom.end() || !approximatelyEqual(it->second, layout)) {
            m_custom[key] = layout;
            changed = true;
        }
    }

    if (changed) {
        ++m_customRevision;
        this->save();
    }
}

void MainMenuLayoutManager::mergeCustomAndShapes(
    std::unordered_map<std::string, MenuButtonLayout> const& buttons,
    std::string const& scene,
    std::vector<DrawShapeLayout> const& sceneShapes) {
    this->ensureLoaded();

    bool changed = false;
    for (auto const& [key, layout] : buttons) {
        auto def = this->getSessionDefaultLayout(key);
        if (!def) def = this->getDefaultLayout(key);
        if (def && approximatelyEqual(layout, *def)) {
            if (m_custom.erase(key) > 0) changed = true;
            continue;
        }
        auto it = m_custom.find(key);
        if (it == m_custom.end() || !approximatelyEqual(it->second, layout)) {
            m_custom[key] = layout;
            changed = true;
        }
    }

    std::string const targetScene = scene.empty() ? "MenuLayer" : scene;
    std::vector<DrawShapeLayout> merged;
    merged.reserve(m_shapes.size() + sceneShapes.size());
    for (auto const& s : m_shapes) {
        std::string const sc = s.scene.empty() ? "MenuLayer" : s.scene;
        if (sc != targetScene) {
            merged.push_back(s);
        }
    }
    for (auto s : sceneShapes) {
        if (s.id.empty()) continue;
        s.scene = targetScene;
        merged.push_back(std::move(s));
    }

    m_shapes = std::move(merged);
    changed = true;

    if (changed) {
        ++m_customRevision;
        this->save();
    }
}

std::vector<DrawShapeLayout> MainMenuLayoutManager::getShapesForScene(std::string const& scene) const {
    const_cast<MainMenuLayoutManager*>(this)->ensureLoaded();
    std::string const targetScene = scene.empty() ? "MenuLayer" : scene;
    std::vector<DrawShapeLayout> out;
    for (auto const& s : m_shapes) {
        std::string const sc = s.scene.empty() ? "MenuLayer" : s.scene;
        if (sc == targetScene) {
            out.push_back(s);
        }
    }
    return out;
}

std::vector<DrawShapeLayout> MainMenuLayoutManager::getAllShapes() const {
    const_cast<MainMenuLayoutManager*>(this)->ensureLoaded();
    return m_shapes;
}

std::optional<MenuButtonLayout> MainMenuLayoutManager::getDefaultLayout(std::string const& key) const {
    auto it = m_defaults.find(key);
    if (it == m_defaults.end()) return std::nullopt;
    return it->second;
}

std::optional<MenuButtonLayout> MainMenuLayoutManager::getCustomLayout(std::string const& key) const {
    auto it = m_custom.find(key);
    if (it == m_custom.end()) return std::nullopt;
    return it->second;
}

std::optional<MenuButtonLayout> MainMenuLayoutManager::getSessionDefaultLayout(std::string const& key) const {
    auto it = m_sessionDefaults.find(key);
    if (it == m_sessionDefaults.end()) return std::nullopt;
    return it->second;
}

std::vector<DrawShapeLayout> MainMenuLayoutManager::captureShapes(CCNode* root) {
    std::vector<DrawShapeLayout> shapes;
    auto* container = shapeContainer(root, false);
    if (!container) return shapes;

    if (auto* children = container->getChildren()) {
        for (auto* child : CCArrayExt<CCNode*>(children)) {
            if (!isDrawShapeNode(child)) continue;
            shapes.push_back(readShapeLayout(child));
        }
    }

    std::sort(shapes.begin(), shapes.end(), [](auto const& a, auto const& b) {
        if (a.zOrder != b.zOrder) return a.zOrder < b.zOrder;
        return a.id < b.id;
    });
    return shapes;
}

MenuButtonLayout MainMenuLayoutManager::readLayout(CCNode* node) {
    MenuButtonLayout layout;
    if (!node) return layout;

    layout.position = node->getPosition();
    layout.scale = node->getScale();
    layout.scaleX = node->getScaleX();
    layout.scaleY = node->getScaleY();
    layout.rotation = node->getRotation();
    layout.hidden = !node->isVisible();
    layout.layer = node->getZOrder();

    if (auto* menuItem = typeinfo_cast<CCMenuItem*>(node)) {
        layout.hidden = layout.hidden || !menuItem->isEnabled();
    }

    if (auto* rgba = typeinfo_cast<CCRGBAProtocol*>(node)) {
        layout.opacity = static_cast<float>(rgba->getOpacity()) / 255.f;
        layout.color = rgba->getColor();
        layout.hasColor = true;
    } else if (auto* menuSprite = typeinfo_cast<CCMenuItemSprite*>(node)) {
        if (auto* normal = menuSprite->getNormalImage()) {
            if (auto* rgba = typeinfo_cast<CCRGBAProtocol*>(normal)) {
                layout.opacity = static_cast<float>(rgba->getOpacity()) / 255.f;
                layout.color = rgba->getColor();
                layout.hasColor = true;
            }
        }
    }

    if (auto* label = typeinfo_cast<CCLabelBMFont*>(node)) {
        auto* fnt = label->getFntFile();
        layout.fontFile = fnt ? std::string(fnt) : std::string();
    }
    return layout;
}

void MainMenuLayoutManager::applyLayout(CCNode* node, MenuButtonLayout const& layout) {
    if (!node) return;

    node->setPosition(layout.position);
    node->setScale(layout.scale);
    node->setScaleX(layout.scaleX);
    node->setScaleY(layout.scaleY);
    node->setRotation(layout.rotation);
    node->setVisible(!layout.hidden);
    node->setZOrder(layout.layer);

    auto opacityByte = static_cast<GLubyte>(std::clamp(layout.opacity, 0.f, 1.f) * 255.f);

    // propagate opacity through composite buttons whose children do not inherit it.
    std::function<void(CCNode*, GLubyte)> setOpacityRecursive = [&](CCNode* n, GLubyte opacity) {
        if (!n) return;
        if (auto* rgba = typeinfo_cast<CCRGBAProtocol*>(n)) {
            rgba->setOpacity(opacity);
        }
        if (auto* children = n->getChildren()) {
            for (auto* child : CCArrayExt<CCNode*>(children)) {
                setOpacityRecursive(child, opacity);
            }
        }
    };

    if (auto* rgba = typeinfo_cast<CCRGBAProtocol*>(node)) {
        rgba->setOpacity(opacityByte);
        if (layout.hasColor) {
            rgba->setColor(layout.color);
        }
        if (auto* children = node->getChildren()) {
            for (auto* child : CCArrayExt<CCNode*>(children)) {
                setOpacityRecursive(child, opacityByte);
            }
        }
    } else {
        setOpacityRecursive(node, opacityByte);
        if (layout.hasColor) {
            if (auto* menuSprite = typeinfo_cast<CCMenuItemSprite*>(node)) {
                if (auto* normal = menuSprite->getNormalImage()) {
                    if (auto* rgba = typeinfo_cast<CCRGBAProtocol*>(normal)) {
                        rgba->setColor(layout.color);
                    }
                }
            }
        }
    }

    if (auto* item = typeinfo_cast<CCMenuItem*>(node)) {
        item->setEnabled(!layout.hidden);
    }

    if (auto* label = typeinfo_cast<CCLabelBMFont*>(node)) {
        if (!layout.fontFile.empty()) {
            auto* curFnt = label->getFntFile();
            if (!curFnt || layout.fontFile != curFnt) {
                if (CCFileUtils::sharedFileUtils()->isFileExist(layout.fontFile)) {
                    label->setFntFile(layout.fontFile.c_str());
                }
            }
        }
    }

    if (auto* spriteExtra = typeinfo_cast<CCMenuItemSpriteExtra*>(node)) {
        spriteExtra->m_baseScale = layout.scaleX;
    }
}

void MainMenuLayoutManager::ensureLabelFollowerOffsets(EditableMenuButton const& eb) {
    if (!eb.node || eb.labelGroupFollowers.empty()) return;
    auto it = m_labelFollowerOffsets.find(eb.key);
    if (it != m_labelFollowerOffsets.end() && it->second.size() == eb.labelGroupFollowers.size()) {
        return;
    }

    CCPoint anch = eb.node->getPosition();
    std::vector<CCPoint> offs(eb.labelGroupFollowers.size());
    for (size_t i = 0; i < eb.labelGroupFollowers.size(); ++i) {
        auto& f = eb.labelGroupFollowers[i];
        if (f) offs[i] = ccpSub(f->getPosition(), anch);
    }
    m_labelFollowerOffsets[eb.key] = std::move(offs);
}

void MainMenuLayoutManager::syncLabelFollowerNodes(EditableMenuButton const& eb) {
    if (!eb.node || eb.labelGroupFollowers.empty()) return;

    ensureLabelFollowerOffsets(eb);
    auto it = m_labelFollowerOffsets.find(eb.key);
    if (it == m_labelFollowerOffsets.end() || it->second.size() != eb.labelGroupFollowers.size()) {
        return;
    }

    auto* anchorParent = eb.node->getParent();
    CCPoint anch = eb.node->getPosition();
    GLubyte anchorOp = 255;
    if (auto* rgba = typeinfo_cast<CCRGBAProtocol*>(eb.node.data())) {
        anchorOp = rgba->getOpacity();
    }
    bool const show = eb.node->isVisible();

    for (size_t i = 0; i < eb.labelGroupFollowers.size(); ++i) {
        auto& fol = eb.labelGroupFollowers[i];
        if (!fol || fol->getParent() != anchorParent) continue;
        fol->setPosition(ccpAdd(anch, it->second[i]));
        fol->setVisible(show);
        if (auto* fr = typeinfo_cast<CCRGBAProtocol*>(fol.data())) {
            fr->setOpacity(anchorOp);
        }
    }
}

void MainMenuLayoutManager::applyLayout(EditableMenuButton const& button, MenuButtonLayout const& layout) {
    MainMenuLayoutManager::applyLayout(button.node, layout);
    if (button.labelGroupFollowers.empty()) return;
    MainMenuLayoutManager::get().syncLabelFollowerNodes(button);
}

bool MainMenuLayoutManager::isDrawShapeNode(CCNode* node) {
    auto id = std::string(node ? node->getID() : "");
    return node && id.rfind(kShapeNodePrefix, 0) == 0 && typeinfo_cast<MainMenuDrawShapeNode*>(node);
}

DrawShapeLayout MainMenuLayoutManager::readShapeLayout(CCNode* node) {
    if (auto* drawNode = typeinfo_cast<MainMenuDrawShapeNode*>(node)) {
        return drawNode->readLayout();
    }
    return {};
}

void MainMenuLayoutManager::applyShapeLayout(CCNode* node, DrawShapeLayout const& layout) {
    auto* drawNode = typeinfo_cast<MainMenuDrawShapeNode*>(node);
    if (!drawNode) return;
    drawNode->applyLayout(layout);
}

void MainMenuLayoutManager::syncShapes(CCNode* root, std::vector<DrawShapeLayout> const& shapes) {
    std::string const targetScene = root ? rootClassName(root) : std::string("MenuLayer");
    std::vector<DrawShapeLayout> filtered;
    filtered.reserve(shapes.size());
    for (auto const& s : shapes) {
        std::string const sc = s.scene.empty() ? "MenuLayer" : s.scene;
        if (sc == targetScene && !s.id.empty()) {
            filtered.push_back(s);
        }
    }

    auto* container = shapeContainer(root, !filtered.empty());
    if (!container) return;

    std::unordered_map<std::string, CCNode*> existing;
    if (auto* children = container->getChildren()) {
        for (auto* child : CCArrayExt<CCNode*>(children)) {
            if (!isDrawShapeNode(child)) continue;
            auto layout = readShapeLayout(child);
            existing[layout.id] = child;
        }
    }

    std::unordered_set<std::string> alive;
    for (auto shape : filtered) {
        if (shape.scene.empty()) shape.scene = targetScene;
        alive.insert(shape.id);

        auto it = existing.find(shape.id);
        CCNode* node = it != existing.end() ? it->second : nullptr;
        if (!node) {
            node = MainMenuDrawShapeNode::create(shape);
            container->addChild(node, shape.layer);
        }
        applyShapeLayout(node, shape);
    }

    for (auto const& [id, node] : existing) {
        if (!alive.contains(id) && node && node->getParent()) {
            node->removeFromParent();
        }
    }
}

std::string MainMenuLayoutManager::rootClassName(CCNode* root) {
    if (!root) return "Unknown";
    return demangleTypeName(typeid(*root).name());
}

}
