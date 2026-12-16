#include "../CollabManager.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../CollabOverlay.hpp"
#include "../CollabPopups.hpp"
#include "../../editor-suite/EditorAssets.hpp"
#include "../../editor-suite/EditorModule.hpp"

#include <Geode/loader/Mod.hpp>
#include <Geode/loader/SettingV3.hpp>
#include <Geode/utils/Keyboard.hpp>
#include <Geode/binding/GJGameLevel.hpp>
#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/modify/ColorSelectPopup.hpp>
#include <Geode/modify/EditLevelLayer.hpp>
#include <Geode/modify/EditorPauseLayer.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/modify/LevelCell.hpp>
#include <Geode/modify/LevelEditorLayer.hpp>
#include <Geode/modify/LevelSettingsLayer.hpp>
#include <Geode/modify/SongSelectNode.hpp>
#include <Geode/ui/BasedButtonSprite.hpp>
#include <Geode/ui/Notification.hpp>
#include <Geode/ui/PopupManager.hpp>
#include <Geode/binding/SimplePlayer.hpp>

#include "../../../utils/ExtendedKeybind.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../framework/HookConventions.hpp"
#include "../../editor-suite/EditorHelpers.hpp"

using namespace geode::prelude;

namespace {

bool collabEnabled() {
    return paimon::editor::featureEnabled("collab-enabled");
}

bool collabActive() {
    return collabEnabled() &&
           paimon::collab::CollabManager::get().connected() &&
           !paimon::isRuntimeShuttingDown();
}

void showBlocked(std::string const& name) {
    auto popup = PopupManager::get().alert(
        "Collab Editor",
        fmt::format(
            fmt::runtime(paimon::loc::tx(
                "El host no permitio cambiar <cy>{}</c> en esta sala.",
                "The host did not allow changing <cy>{}</c> in this room.")),
            name
        )
    );
    popup.setPriority(true);
    popup.showQueue();
}

// duo-player button; wrapper gives simpleplayer size.
CCMenuItemSpriteExtra* makeCollabButton(std::function<void()> onClick) {
    auto* wrap = CCNode::create();
    if (!wrap) return nullptr;
    CCSize const sz{38.f, 34.f};
    wrap->setContentSize(sz);
    wrap->setAnchorPoint({0.5f, 0.5f});

    auto addPlayer = [&](float x, float scale, ccColor3B c1, ccColor3B c2, int z) {
        auto* p = SimplePlayer::create(1);
        if (!p) return;
        p->setColor(c1);
        p->setSecondColor(c2);
        p->setGlowOutline(c2);
        p->setScale(scale);
        p->setPosition({x, 20.f});
        wrap->addChild(p, z);
    };
    addPlayer(13.f, 0.60f, {0, 210, 255}, {0, 90, 210}, 0);
    addPlayer(26.f, 0.66f, {255, 150, 40}, {255, 225, 90}, 1);

    if (auto* label = CCLabelBMFont::create("COLLAB", "goldFont.fnt")) {
        label->limitLabelWidth(sz.width - 2.f, 0.4f, 0.05f);
        label->setPosition({sz.width / 2.f, 3.5f});
        wrap->addChild(label, 2);
    }

    auto* base = CircleButtonSprite::create(wrap, CircleBaseColor::Green, CircleBaseSize::Small);
    if (!base) return nullptr;
    base->setTopRelativeScale(1.f);
    return CCMenuItemExt::createSpriteExtra(
        base, [cb = std::move(onClick)](CCMenuItemSpriteExtra*) {
            if (cb) cb();
        }
    );
}

}

class $modify(PaimonCollabEditLevelLayer, EditLevelLayer) {
    $override
    bool init(GJGameLevel* level) {
        if (!EditLevelLayer::init(level)) return false;
        if (!collabEnabled()) return true;

        auto* folderMenu = typeinfo_cast<CCMenu*>(this->getChildByID("folder-menu"));
        if (!folderMenu) return true;

        // custom asset first, fallback to duo-cube icon.
        CCMenuItemSpriteExtra* btn = nullptr;
        if (paimon::editor::assets::hasCustom(paimon::editor::assets::files::collab)) {
            btn = paimon::editor::assets::circleButton(
                paimon::editor::assets::files::collab,
                { "accountBtn_friends_001.png" },
                0.75f,
                CircleBaseColor::Green,
                [this] { this->onCollab(nullptr); },
                CircleBaseSize::Small
            );
        } else {
            btn = makeCollabButton([this] { this->onCollab(nullptr); });
        }
        if (!btn) return true;
        btn->setID("collab-button"_spr);
        folderMenu->addChild(btn);
        folderMenu->updateLayout();
        return true;
    }

    void onCollab(CCObject*) {
        if (auto* popup = paimon::collab::CollabRoomPopup::create(m_level)) popup->show();
    }
};

class $modify(PaimonCollabLevelEditorLayer, LevelEditorLayer) {
    struct Fields {
        // pointer from init; get() is null during teardown.
        LevelEditorLayer* m_self = nullptr;
        bool m_wasMiddle = false;
        ~Fields() {
            if (paimon::isRuntimeShuttingDown()) return;
            paimon::collab::CollabManager::get().clearEditor(m_self);
        }
    };

    $override
    bool init(GJGameLevel* level, bool noUI) {
        if (!LevelEditorLayer::init(level, noUI)) return false;
        if (noUI || !collabEnabled()) return true;
        m_fields->m_self = this;
        paimon::collab::CollabManager::get().setEditor(this);
        if (auto* overlay = paimon::collab::CollabEditorOverlay::create(this)) {
            this->addChild(overlay, 10000);
        }
        this->schedule(schedule_selector(PaimonCollabLevelEditorLayer::collabTick), 0.05f);
        return true;
    }

    void collabTick(float dt) {
        auto& mgr = paimon::collab::CollabManager::get();
        mgr.tick(dt);
#if defined(GEODE_IS_DESKTOP)
        // middle-click pings the cursor; touch uses the overlay ping button.
        if (mgr.connected() && !mgr.isApplyingRemote()) {
            bool middle = paimon::keybinds::isMouseButtonHeld(paimon::keybinds::MouseButton::Middle);
            if (middle && !m_fields->m_wasMiddle) {
                auto* layer = m_objectLayer;
                if (layer) {
                    auto world = layer->convertToNodeSpace(geode::cocos::getMousePos());
                    mgr.sendPing(world.x, world.y);
                }
            }
            m_fields->m_wasMiddle = middle;
        }
#endif
    }

    $override
    void removeObject(GameObject* object, bool noUndo) {
        if (object && collabActive() &&
            !paimon::collab::CollabManager::get().isApplyingRemote()) {
            paimon::collab::CollabManager::get().sendDeletedObject(object);
        }
        LevelEditorLayer::removeObject(object, noUndo);
    }

    $override
    void levelSettingsUpdated() {
        LevelEditorLayer::levelSettingsUpdated();
        auto& mgr = paimon::collab::CollabManager::get();
        if (collabActive() && !mgr.isApplyingRemote()) {
            mgr.sendLevelSettings(false);
        }
    }
};

// color popups may skip levelsettingsupdated; push full metadata on close.
class $modify(PaimonCollabColorSelectPopup, ColorSelectPopup) {
#if !defined(GEODE_IS_ARM_MAC) && !defined(GEODE_IS_IOS) && !defined(GEODE_IS_ANDROID64)
    $override
    void keyBackClicked() {
        ColorSelectPopup::keyBackClicked();
        auto& mgr = paimon::collab::CollabManager::get();
        if (collabActive() && !mgr.isApplyingRemote()) {
            mgr.sendLevelSettings(false);
        }
    }
#endif

    $override
    void closeColorSelect(CCObject* sender) {
        ColorSelectPopup::closeColorSelect(sender);
        auto& mgr = paimon::collab::CollabManager::get();
        if (collabActive() && !mgr.isApplyingRemote()) {
            mgr.sendLevelSettings(false);
        }
    }
};

class $modify(PaimonCollabEditorUI, EditorUI) {
    $override
    void keyDown(cocos2d::enumKeyCodes key, double timestamp) {
        if (collabEnabled() && paimon::collab::CollabManager::get().connected() &&
            key == cocos2d::KEY_Escape &&
            paimon::collab::CollabManager::get().followClientId() > 0) {
            paimon::collab::CollabManager::get().clearFollow();
            Notification::create("Follow off", NotificationIcon::Info)->show();
            // fall through so pause still handles escape.
        }
        EditorUI::keyDown(key, timestamp);
    }

    $override
    GameObject* createObject(int objectID, CCPoint position) {
        auto* object = EditorUI::createObject(objectID, position);
        if (!collabActive()) return object;
        auto& mgr = paimon::collab::CollabManager::get();
        if (object && !mgr.canEditObjectLayer(object)) {
            // local-only placement, skip cross-layer sync.
            Notification::create(paimon::loc::tx("No es tu layer", "Not your layer"), NotificationIcon::Warning)->show();
        } else {
            mgr.sendCreatedObject(object);
        }
        return object;
    }

    $override
    CCArray* pasteObjects(std::string str, bool withColor, bool noUndo) {
        auto* objects = EditorUI::pasteObjects(str, withColor, noUndo);
        if (collabActive()) {
            paimon::collab::CollabManager::get().sendCreatedObjects(objects);
        }
        return objects;
    }

    $override
    void onDuplicate(CCObject* sender) {
        EditorUI::onDuplicate(sender);
        if (collabActive()) {
            paimon::collab::CollabManager::get().reconcileObjects(this->getSelectedObjects());
        }
    }

    $override
    void moveObject(GameObject* object, CCPoint offset) {
        EditorUI::moveObject(object, offset);
        if (collabActive()) paimon::collab::CollabManager::get().sendMovedObject(object);
    }

    $override
    void transformObjectCall(EditCommand command) {
        EditorUI::transformObjectCall(command);
        if (!collabActive()) return;
        auto& mgr = paimon::collab::CollabManager::get();
        auto* selected = this->getSelectedObjects();
        switch (command) {
            case EditCommand::SmallLeft:
            case EditCommand::SmallRight:
            case EditCommand::SmallUp:
            case EditCommand::SmallDown:
            case EditCommand::Left:
            case EditCommand::Right:
            case EditCommand::Up:
            case EditCommand::Down:
            case EditCommand::BigLeft:
            case EditCommand::BigRight:
            case EditCommand::BigUp:
            case EditCommand::BigDown:
            case EditCommand::TinyLeft:
            case EditCommand::TinyRight:
            case EditCommand::TinyUp:
            case EditCommand::TinyDown:
            case EditCommand::HalfLeft:
            case EditCommand::HalfRight:
            case EditCommand::HalfUp:
            case EditCommand::HalfDown:
                mgr.sendMovedObjects(selected);
                break;
            case EditCommand::FlipX:
            case EditCommand::FlipY:
                mgr.sendFlippedObjects(selected);
                break;
            case EditCommand::RotateCW:
            case EditCommand::RotateCCW:
            case EditCommand::RotateCW45:
            case EditCommand::RotateCCW45:
                mgr.sendRotatedObjects(selected);
                break;
            case EditCommand::Scale:
                mgr.sendScaledObjects(selected);
                break;
            default:
                mgr.sendUpdatedObjects(selected);
                break;
        }
    }

    $override
    void transformObjects(CCArray* objects, CCPoint anchor, float scaleX, float scaleY, float rotateX, float rotateY, float warpX, float warpY) {
        EditorUI::transformObjects(objects, anchor, scaleX, scaleY, rotateX, rotateY, warpX, warpY);
        if (collabActive()) paimon::collab::CollabManager::get().sendUpdatedObjects(objects);
    }

    $override
    void scaleObjects(CCArray* objects, float scaleX, float scaleY, CCPoint pivotPoint, ObjectScaleType type, bool lockMove) {
        EditorUI::scaleObjects(objects, scaleX, scaleY, pivotPoint, type, lockMove);
        if (collabActive()) paimon::collab::CollabManager::get().sendScaledObjects(objects);
    }

    $override
    void rotateObjects(CCArray* objects, float rotation, CCPoint pivotPoint, bool lock) {
        EditorUI::rotateObjects(objects, rotation, pivotPoint, lock);
        if (collabActive()) paimon::collab::CollabManager::get().sendRotatedObjects(objects);
    }

#if !defined(GEODE_IS_MACOS)
    $override
    void flipObjectsX(CCArray* objects) {
        EditorUI::flipObjectsX(objects);
        if (collabActive()) paimon::collab::CollabManager::get().sendFlippedObjects(objects);
    }

    $override
    void flipObjectsY(CCArray* objects) {
        EditorUI::flipObjectsY(objects);
        if (collabActive()) paimon::collab::CollabManager::get().sendFlippedObjects(objects);
    }
#endif

    $override
    void onPasteState(CCObject* sender) {
        EditorUI::onPasteState(sender);
        auto& mgr = paimon::collab::CollabManager::get();
        if (collabActive() && !mgr.isApplyingRemote()) {
            mgr.reconcileObjects(this->getSelectedObjects());
        }
    }

    $override
    void assignNewGroups(bool groupY) {
        EditorUI::assignNewGroups(groupY);
        auto& mgr = paimon::collab::CollabManager::get();
        if (collabActive() && !mgr.isApplyingRemote()) {
            mgr.reconcileObjects(this->getSelectedObjects());
        }
    }

    $override
    void onGroupSticky(CCObject* sender) {
        EditorUI::onGroupSticky(sender);
        auto& mgr = paimon::collab::CollabManager::get();
        if (collabActive() && !mgr.isApplyingRemote()) {
            mgr.reconcileObjects(this->getSelectedObjects());
        }
    }

    $override
    void undoLastAction(CCObject* object) {
        EditorUI::undoLastAction(object);
        auto& mgr = paimon::collab::CollabManager::get();
        if (collabActive() && !mgr.isApplyingRemote()) {
            mgr.reconcileObjects(this->getSelectedObjects());
            mgr.requestFastSweep();
        }
    }

    $override
    void redoLastAction(CCObject* sender) {
        EditorUI::redoLastAction(sender);
        auto& mgr = paimon::collab::CollabManager::get();
        if (collabActive() && !mgr.isApplyingRemote()) {
            mgr.reconcileObjects(this->getSelectedObjects());
            mgr.requestFastSweep();
        }
    }

    $override
    void updateObjectInfoLabel() {
        EditorUI::updateObjectInfoLabel();
        auto& mgr = paimon::collab::CollabManager::get();
        if (collabActive() && !mgr.isApplyingRemote()) {
            mgr.reconcileObjects(this->getSelectedObjects());
        }
    }

    $override
    void onDeleteSelected(CCObject* sender) {
        EditorUI::onDeleteSelected(sender);
        auto& mgr = paimon::collab::CollabManager::get();
        if (collabActive() && !mgr.isApplyingRemote()) {
            mgr.requestFastSweep();
        }
    }

    $override
    void onDeleteAll(CCObject* sender) {
        EditorUI::onDeleteAll(sender);
        auto& mgr = paimon::collab::CollabManager::get();
        if (collabActive() && !mgr.isApplyingRemote()) {
            mgr.requestFastSweep();
        }
    }
};

class $modify(PaimonCollabLevelCell, LevelCell) {
    $override
    void loadFromLevel(GJGameLevel* level) {
        LevelCell::loadFromLevel(level);
        if (auto* old = this->getChildByID("collab-live-dot"_spr)) old->removeFromParent();
        if (!collabEnabled()) return;

        auto& mgr = paimon::collab::CollabManager::get();
        if (!level || !mgr.connected() || !mgr.isHost() || level != mgr.hostLevel()) return;

        auto* dot = CCDrawNode::create();
        dot->drawDot({0.f, 0.f}, 6.f, ccColor4F{0.29f, 0.87f, 0.35f, 1.f});
        dot->setID("collab-live-dot"_spr);
        dot->setZOrder(50);
        dot->setPosition({10.f, this->getContentSize().height - 12.f});
        this->addChild(dot);
    }
};

class $modify(PaimonCollabEditorPauseLayer, EditorPauseLayer) {
    static void onModify(auto& self) {
        paimon::hooks::afterNodeIdsOrLate(self, "EditorPauseLayer::init");
    }

    $override
    bool init(LevelEditorLayer* editor) {
        if (!EditorPauseLayer::init(editor)) return false;
        if (!collabEnabled()) return true;

        paimon::editor::addPauseSideButton(
            this,
            "collab-room-button"_spr,
            "Collab",
            paimon::editor::assets::files::collab,
            { "accountBtn_friends_001.png" },
            [this] { this->onCollabRoom(nullptr); }
        );
        return true;
    }

    void onCollabRoom(CCObject*) {
        auto* scene = CCDirector::get()->getRunningScene();
        if (scene && scene->getChildByIDRecursive("collab-room"_spr)) return;
        if (auto* popup = paimon::collab::CollabRoomPopup::create(
                m_editorLayer ? m_editorLayer->m_level : nullptr)) {
            popup->show();
        }
    }

    $override
    void onOptions(CCObject* sender) {
        if (!paimon::collab::CollabManager::get().clientCanOpenOptions()) {
            showBlocked("options");
            return;
        }
        EditorPauseLayer::onOptions(sender);
    }
};

#if !defined(GEODE_IS_IOS)
class $modify(PaimonCollabSongSelect, SongSelectNode) {
    $override
    void showCustomSongSelect() {
        if (collabActive() && !paimon::collab::CollabManager::get().clientCanOpenSong()) {
            showBlocked(paimon::loc::tx("musica", "music"));
            return;
        }
        SongSelectNode::showCustomSongSelect();
    }
};

class $modify(PaimonCollabLevelSettingsLayer, LevelSettingsLayer) {
    bool collabModeBlocked() {
        if (paimon::collab::CollabManager::get().clientCanOpenLevelSettings()) return false;
        showBlocked(paimon::loc::tx("mode / ajustes del nivel", "mode / level settings"));
        return true;
    }

    $override
    void onMode(CCObject* sender) {
        if (collabModeBlocked()) return;
        LevelSettingsLayer::onMode(sender);
    }

    $override
    void onGameplayMode(CCObject* sender) {
        if (collabModeBlocked()) return;
        LevelSettingsLayer::onGameplayMode(sender);
    }

    $override
    void onSettings(CCObject* sender) {
        if (collabModeBlocked()) return;
        LevelSettingsLayer::onSettings(sender);
    }

    $override
    void onSpeed(CCObject* sender) {
        if (collabModeBlocked()) return;
        LevelSettingsLayer::onSpeed(sender);
    }

    $override
    void onClose(CCObject* sender) {
        LevelSettingsLayer::onClose(sender);
        // song, art, and mode changes apply on close.
        auto& mgr = paimon::collab::CollabManager::get();
        if (mgr.connected() && !mgr.isApplyingRemote()) {
            mgr.sendLevelSettings(false);
        }
    }
};
#endif

namespace {

paimon::collab::CollabEditorOverlay* activeCollabOverlay() {
    auto* editor = LevelEditorLayer::get();
    if (!editor) return nullptr;
    return typeinfo_cast<paimon::collab::CollabEditorOverlay*>(editor->getChildByID("collab-overlay"_spr));
}

bool canRunCollabKeybind(bool requireConnected) {
    if (!collabEnabled() || paimon::isRuntimeShuttingDown()) return false;
    if (paimon::editor::focusedTextInput()) return false;
    auto* editor = LevelEditorLayer::get();
    if (!editor || editor->m_playbackMode == PlaybackMode::Playing) return false;
    if (requireConnected && !paimon::collab::CollabManager::get().connected()) return false;
    return true;
}

template <typename Fn>
void registerCollabKeybind(char const* key, bool requireConnected, Fn&& fn) {
    KeybindSettingPressedEventV3(Mod::get(), key).listen(
        [requireConnected, fn = std::forward<Fn>(fn)](Keybind const&, bool down, bool repeat, double) {
            if (!down || repeat) return;
            if (!canRunCollabKeybind(requireConnected)) return;
            fn();
        }
    ).leak();
}

} // namespace

$execute {
    registerCollabKeybind("collab-room-keybind", false, [] {
        if (auto* ov = activeCollabOverlay()) {
            ov->triggerRoom();
            return;
        }
        auto* scene = CCDirector::sharedDirector()->getRunningScene();
        if (auto* existing = scene ? scene->getChildByIDRecursive("collab-room"_spr) : nullptr) {
            if (auto* popup = typeinfo_cast<paimon::collab::CollabRoomPopup*>(existing)) popup->onClose(nullptr);
            return;
        }
        auto* editor = LevelEditorLayer::get();
        if (auto* popup = paimon::collab::CollabRoomPopup::create(editor ? editor->m_level : nullptr)) {
            popup->show();
        }
    });
    registerCollabKeybind("collab-chat-keybind", true, [] {
        if (auto* ov = activeCollabOverlay()) ov->triggerChat();
    });
    registerCollabKeybind("collab-mic-keybind", true, [] {
        if (auto* ov = activeCollabOverlay()) ov->triggerMic();
    });
    registerCollabKeybind("collab-deafen-keybind", true, [] {
        if (auto* ov = activeCollabOverlay()) ov->triggerDeafen();
    });
    registerCollabKeybind("collab-ping-keybind", true, [] {
        if (auto* ov = activeCollabOverlay()) ov->triggerPing(true);
    });
    registerCollabKeybind("collab-follow-keybind", true, [] {
        if (auto* ov = activeCollabOverlay()) ov->triggerFollow();
    });
    registerCollabKeybind("collab-presence-keybind", true, [] {
        if (auto* ov = activeCollabOverlay()) ov->triggerPresence();
    });
    registerCollabKeybind("collab-dock-keybind", true, [] {
        if (auto* ov = activeCollabOverlay()) ov->toggleDock();
    });
}
