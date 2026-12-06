#pragma once

#include <Geode/binding/CustomSongWidget.hpp>
#include "../core/RuntimeLifecycle.hpp"
#include <cocos2d.h>
#include <atomic>
#include <mutex>
#include <unordered_set>

// fmod may call back during onstopplaytest; liveness + teardown window guard uaf

namespace paimon::csw {

class Lifecycle {
public:
    static void registerWidget(CustomSongWidget* widget) {
        if (!widget) return;
        std::lock_guard lock(mutex());
        alive().insert(widget);
    }

    static void unregisterWidget(CustomSongWidget* widget) {
        if (!widget) return;
        std::lock_guard lock(mutex());
        alive().erase(widget);
    }

    static bool isAlive(CustomSongWidget const* widget) {
        if (!widget) return false;
        std::lock_guard lock(mutex());
        return alive().count(const_cast<CustomSongWidget*>(widget)) != 0;
    }

    static void beginEditorTeardown() {
        editorTeardownDepth().fetch_add(1, std::memory_order_acq_rel);
    }

    static void endEditorTeardown() {
        auto& depth = editorTeardownDepth();
        auto prev = depth.fetch_sub(1, std::memory_order_acq_rel);
        if (prev <= 1) {
            depth.store(0, std::memory_order_release);
        }
    }

    static bool isEditorTeardown() {
        return editorTeardownDepth().load(std::memory_order_acquire) > 0;
    }

    // cell delegate reads cell->m_tableView->m_cellDelegate; off-scene or stale-scene lists may be freed
    static bool isDetachedCellWidget(CustomSongWidget const* widget) {
        if (!widget || !widget->m_isInCell) return false;
        if (paimon::isRuntimeShuttingDown()) return true;
        // a live node's parent is live or null (ccnode dtor clears it)
        auto* node = static_cast<cocos2d::CCNode*>(const_cast<CustomSongWidget*>(widget));
        while (auto* parent = node->getParent()) node = parent;
        auto* scene = geode::cast::typeinfo_cast<cocos2d::CCScene*>(node);
        if (!scene) return true;
        if (auto* director = cocos2d::CCDirector::get()) {
            if (auto* running = director->getRunningScene(); running && scene != running) {
                return true;
            }
        }
        return false;
    }

    // parentless or cell-hosted widgets during editor teardown are detached or have stale delegates
    static bool shouldSkipDelegateCall(CustomSongWidget const* widget) {
        if (paimon::isRuntimeShuttingDown()) return true;
        if (!isAlive(widget)) return true;
        if (isDetachedCellWidget(widget)) return true;
        if (!isEditorTeardown()) return false;
        if (widget->m_isInCell) return true;
        auto* mutableWidget = const_cast<CustomSongWidget*>(widget);
        return mutableWidget->getParent() == nullptr;
    }

private:
    static std::mutex& mutex() {
        // Heap-leaked so late ~CustomSongWidget calls during exit never touch a destroyed mutex/set.
        static auto* m = new std::mutex();
        return *m;
    }

    static std::unordered_set<CustomSongWidget*>& alive() {
        static auto* s = new std::unordered_set<CustomSongWidget*>();
        return *s;
    }

    static std::atomic<int>& editorTeardownDepth() {
        static std::atomic<int> depth{0};
        return depth;
    }
};

struct EditorTeardownGuard {
    EditorTeardownGuard() { Lifecycle::beginEditorTeardown(); }
    ~EditorTeardownGuard() { Lifecycle::endEditorTeardown(); }
    EditorTeardownGuard(EditorTeardownGuard const&) = delete;
    EditorTeardownGuard& operator=(EditorTeardownGuard const&) = delete;
};

} // namespace paimon::csw