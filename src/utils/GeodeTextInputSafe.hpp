#pragma once

#include <Geode/Geode.hpp>

namespace paimon::ui {

// detach ime/callbacks first; late key events can fire after exit otherwise.
// Never call this on a raw child pointer from a parent's destructor after
// removeAllChildrenWithCleanup() has already freed the child node.
inline void unfocusGeodeTextInput(geode::TextInput* input) {
    if (!input) return;

    input->unfocus();
    input->detachWithIME();
}

inline void unfocusGeodeTextInputsRecursive(cocos2d::CCNode* root) {
    if (!root) return;
    if (auto* input = geode::cast::typeinfo_cast<geode::TextInput*>(root)) {
        unfocusGeodeTextInput(input);
        return;
    }
    if (auto* children = root->getChildren()) {
        auto const count = children->count();
        for (unsigned int i = 0; i < count; ++i) {
            if (auto* child = geode::cast::typeinfo_cast<cocos2d::CCNode*>(children->objectAtIndex(i))) {
                unfocusGeodeTextInputsRecursive(child);
            }
        }
    }
}

inline void detachGeodeTextInput(geode::TextInput* input) {
    if (!input) return;

    input->setCallback(nullptr);
    input->setEnterCallback(nullptr);
    input->setFocusCallback(nullptr);
    input->setEnabled(false);
    input->unfocus();
    input->detachWithIME();
}

inline void detachGeodeTextInputsRecursive(cocos2d::CCNode* root) {
    if (!root) return;
    if (auto* input = geode::cast::typeinfo_cast<geode::TextInput*>(root)) {
        detachGeodeTextInput(input);
        return;
    }
    if (auto* children = root->getChildren()) {
        auto const count = children->count();
        for (unsigned int i = 0; i < count; ++i) {
            if (auto* child = geode::cast::typeinfo_cast<cocos2d::CCNode*>(children->objectAtIndex(i))) {
                detachGeodeTextInputsRecursive(child);
            }
        }
    }
}

template <class Owner>
inline geode::Function<void(std::string const&)> safeTextInputCallback(
    geode::WeakRef<Owner> owner,
    void (Owner::*method)(std::string const&)
) {
    return [owner, method](std::string const& text) {
        auto ref = owner.lock();
        if (!ref) return;
        (static_cast<Owner*>(ref.data())->*method)(text);
    };
}

} // namespace paimon::ui