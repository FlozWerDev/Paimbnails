#pragma once

#include <Geode/Geode.hpp>
#include <Geode/binding/PlayLayer.hpp>
#include <Geode/cocos/layers_scenes_transitions_nodes/CCTransition.h>
#include <atomic>
#include <cstddef>
#include <memory>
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
    static_assert(std::is_base_of_v<cocos2d::CCNode, T>,
        "SafeNodeHandle requires a CCNode-derived type");

    T* m_ptr = nullptr;
    std::shared_ptr<std::atomic<bool>> m_alive;

public:
    SafeNodeHandle() = default;
    SafeNodeHandle(std::nullptr_t) {}

    explicit SafeNodeHandle(T* node) {
        reset(node);
    }

    void reset(T* node = nullptr) {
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

// Pure pointer-identity check against parent->getChildren(); never dereferences candidate.
inline bool isDirectChildOf(cocos2d::CCNode* parent, cocos2d::CCNode const* candidate) {
    if (!parent || !candidate) return false;
    auto* children = parent->getChildren();
    if (!children) return false;
    auto const count = children->count();
    for (unsigned int i = 0; i < count; ++i) {
        if (children->objectAtIndex(i) == static_cast<cocos2d::CCObject const*>(candidate)) {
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
    return (isDirectChildOf(scene, pl) && pl->isRunning()) ? pl : nullptr;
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
