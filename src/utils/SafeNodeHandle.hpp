#pragma once

#include <Geode/Geode.hpp>
#include <Geode/binding/PlayLayer.hpp>
#include <Geode/cocos/layers_scenes_transitions_nodes/CCTransition.h>
#include <atomic>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>

namespace paimon {

namespace detail {

class NodeLivenessSentinel final : public cocos2d::CCObject {
public:
    std::shared_ptr<std::atomic<bool>> alive;

    NodeLivenessSentinel() : alive(std::make_shared<std::atomic<bool>>(true)) {}

    ~NodeLivenessSentinel() override {
        if (alive) {
            alive->store(false, std::memory_order_release);
        }
    }
};

inline std::string const& nodeSentinelKey() {
    static std::string const key = "paimon-node-sentinel"_spr;
    return key;
}

} // namespace detail

// Weak handle backed by a node user-object sentinel instead of Geode's WeakRefPool.
// Avoids Geode v6 WeakRefPool::forget() re-entrancy/out_of_range crashes when multiple
// weak references track the same CCNode across features.
template <class T>
class SafeNodeHandle final {
    T* m_ptr = nullptr;
    std::shared_ptr<std::atomic<bool>> m_alive;

public:
    SafeNodeHandle() = default;
    SafeNodeHandle(std::nullptr_t) {}

    explicit SafeNodeHandle(T* node) {
        reset(node);
    }

    void reset() {
        m_ptr = nullptr;
        m_alive.reset();
    }

    void reset(std::nullptr_t) {
        reset();
    }

    void reset(T* node) {
        static_assert(std::is_base_of_v<cocos2d::CCNode, T>,
            "SafeNodeHandle requires a CCNode-derived type");
        m_ptr = nullptr;
        m_alive.reset();
        if (!node) return;

        auto* existing = geode::cast::typeinfo_cast<detail::NodeLivenessSentinel*>(
            node->getUserObject(detail::nodeSentinelKey()));
        if (existing && existing->alive && existing->alive->load(std::memory_order_acquire)) {
            m_ptr = node;
            m_alive = existing->alive;
            return;
        }

        auto* sentinel = new detail::NodeLivenessSentinel();
        node->setUserObject(detail::nodeSentinelKey(), sentinel);
        sentinel->release();
        m_ptr = node;
        m_alive = sentinel->alive;
    }

    SafeNodeHandle& operator=(std::nullptr_t) {
        reset();
        return *this;
    }

    SafeNodeHandle& operator=(T* node) {
        reset(node);
        return *this;
    }

    T* get() const {
        return (m_ptr && m_alive && m_alive->load(std::memory_order_acquire)) ? m_ptr : nullptr;
    }

    bool valid() const {
        return get() != nullptr;
    }

    geode::Ref<T> lock() const {
        return geode::Ref<T>(get());
    }

    explicit operator bool() const {
        return get() != nullptr;
    }

    bool operator==(T const* other) const {
        return get() == other;
    }

    bool operator!=(T const* other) const {
        return get() != other;
    }
};

inline bool isValidCCArray(cocos2d::CCArray const* arr) {
    return arr && arr->data && arr->data->arr && arr->data->num > 0;
}

template <class T, class Fn>
inline void forEachArrayObject(cocos2d::CCArray const* arr, Fn&& fn) {
    if (!isValidCCArray(arr)) return;
    auto* data = arr->data;
    auto const count = static_cast<unsigned int>(data->num);
    for (unsigned int i = 0; i < count; ++i) {
        if (auto* obj = geode::cast::typeinfo_cast<T*>(data->arr[i])) {
            if constexpr (std::is_same_v<std::invoke_result_t<Fn&, T*>, bool>) {
                if (!fn(obj)) break;
            } else {
                fn(obj);
            }
        }
    }
}

inline bool hasValidChildren(cocos2d::CCNode const* node) {
    return node && isValidCCArray(node->m_pChildren);
}

// Pure top-down pointer-identity check against root's children; never calls
// getChildren(), retain(), or dereferences target or m_pParent.
inline bool isNodeInSubtree(
    cocos2d::CCNode const* root,
    cocos2d::CCNode const* target,
    int maxDepth = 16
) {
    if (!root || !target || maxDepth < 0) return false;
    if (root == target) return true;
    if (maxDepth == 0 || !hasValidChildren(root)) return false;
    auto* data = root->m_pChildren->data;
    auto const count = static_cast<unsigned int>(data->num);
    for (unsigned int i = 0; i < count; ++i) {
        auto* raw = data->arr[i];
        if (raw == static_cast<cocos2d::CCObject const*>(target)) {
            return true;
        }
        if (auto* child = geode::cast::typeinfo_cast<cocos2d::CCNode*>(raw)) {
            if (isNodeInSubtree(child, target, maxDepth - 1)) return true;
        }
    }
    return false;
}

// Reads node ID without triggering GeodeNodeMetadata::set(node) when m_pUserObject is null.
inline std::string peekNodeID(cocos2d::CCNode* node) {
    if (!node || !node->m_pUserObject) return {};
    auto const id = node->getID();
    return std::string(id.data(), id.size());
}

// Reads a user object without triggering GeodeNodeMetadata::set(node) when m_pUserObject is null.
inline cocos2d::CCObject* peekUserObject(cocos2d::CCNode* node, std::string_view key) {
    if (!node || !node->m_pUserObject) return nullptr;
    return node->getUserObject(key);
}

template <class Fn>
inline void forEachChild(cocos2d::CCNode const* node, Fn&& fn) {
    if (!hasValidChildren(node)) return;
    auto* data = node->m_pChildren->data;
    auto const count = static_cast<unsigned int>(data->num);
    for (unsigned int i = 0; i < count; ++i) {
        if (auto* child = geode::cast::typeinfo_cast<cocos2d::CCNode*>(data->arr[i])) {
            if constexpr (std::is_same_v<std::invoke_result_t<Fn&, cocos2d::CCNode*>, bool>) {
                if (!fn(child)) break;
            } else {
                fn(child);
            }
        }
    }
}

template <class T>
inline T* safeGetChildByType(cocos2d::CCNode* node, int index = 0) {
    if (!hasValidChildren(node)) return nullptr;
    auto* data = node->m_pChildren->data;
    auto const count = static_cast<unsigned int>(data->num);
    int indexCounter = 0;
    if (index < 0) {
        int const target = -index - 1;
        for (unsigned int i = count; i-- > 0;) {
            if (auto* obj = geode::cast::typeinfo_cast<T*>(data->arr[i])) {
                if (indexCounter == target) return obj;
                ++indexCounter;
            }
        }
    } else {
        for (unsigned int i = 0; i < count; ++i) {
            if (auto* obj = geode::cast::typeinfo_cast<T*>(data->arr[i])) {
                if (indexCounter == index) return obj;
                ++indexCounter;
            }
        }
    }
    return nullptr;
}

// Pure pointer-identity check against parent->m_pChildren->data; never dereferences candidate.
inline bool isDirectChildOf(cocos2d::CCNode* parent, cocos2d::CCNode const* candidate) {
    if (!hasValidChildren(parent) || !candidate) return false;
    auto* data = parent->m_pChildren->data;
    auto const count = static_cast<unsigned int>(data->num);
    for (unsigned int i = 0; i < count; ++i) {
        if (data->arr[i] == static_cast<cocos2d::CCObject const*>(candidate)) {
            return true;
        }
    }
    return false;
}

// Validates PlayLayer::get() by pointer identity against the running scene's children
// without dereferencing the candidate pointer. Prevents crashes when a stale or zombie
// PlayLayer lingers in GameManager::m_playLayer (e.g. retained only by Geode WeakRefPool).
inline PlayLayer* getLivePlayLayer() {
    auto* pl = PlayLayer::get();
    if (!pl) return nullptr;
    auto* director = cocos2d::CCDirector::get();
    auto* scene = director ? director->getRunningScene() : nullptr;
    if (!scene || geode::cast::typeinfo_cast<cocos2d::CCTransitionScene*>(scene)) return nullptr;
    if (!isDirectChildOf(scene, pl)) return nullptr;
    // PlayLayer::pauseGame() calls PlayLayer::onExit(), clearing m_bRunning
    // while keeping PlayLayer attached to the running scene with m_isPaused == true.
    return (pl->isRunning() || pl->m_isPaused) ? pl : nullptr;
}

// CCMenuItemSprite stores m_pNormalImage/m_pSelectedImage/m_pDisabledImage as raw pointers.
// If another mod removes a child directly without calling setNormalImage, those getters can
// return a dangling pointer. Verify membership in item->getChildren() before dereferencing.
inline cocos2d::CCNode* safeMenuItemImage(
    cocos2d::CCMenuItemSprite* item,
    cocos2d::CCNode* candidate
) {
    return isDirectChildOf(item, candidate) ? candidate : nullptr;
}

inline cocos2d::CCNode* safeNormalImage(cocos2d::CCMenuItemSprite* item) {
    return item ? safeMenuItemImage(item, item->getNormalImage()) : nullptr;
}

inline cocos2d::CCNode* safeSelectedImage(cocos2d::CCMenuItemSprite* item) {
    return item ? safeMenuItemImage(item, item->getSelectedImage()) : nullptr;
}

inline cocos2d::CCNode* safeDisabledImage(cocos2d::CCMenuItemSprite* item) {
    return item ? safeMenuItemImage(item, item->getDisabledImage()) : nullptr;
}

} // namespace paimon
