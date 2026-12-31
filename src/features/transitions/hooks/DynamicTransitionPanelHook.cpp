#include "../services/DynamicPanelTransitions.hpp"
#include "../../../utils/SafeNodeHandle.hpp"
#include <Geode/binding/GameObject.hpp>
#include <Geode/modify/CCNode.hpp>
#if !defined(GEODE_IS_ARM_MAC) && !defined(GEODE_IS_IOS) && !defined(GEODE_IS_ANDROID64)
#include <Geode/modify/CCBlockLayer.hpp>
#endif
#include <Geode/modify/GJDropDownLayer.hpp>
#include <Geode/modify/EndLevelLayer.hpp>
#include <Geode/modify/RetryLevelLayer.hpp>
#include <Geode/modify/ChallengesPage.hpp>
#include <Geode/modify/ColorSelectPopup.hpp>
#include <Geode/modify/CommunityCreditsPage.hpp>
#include <Geode/modify/CustomSongLayer.hpp>
#include <Geode/modify/InfoLayer.hpp>
#include <Geode/modify/SetIDPopup.hpp>
#include <Geode/modify/SetupPulsePopup.hpp>
#include <Geode/modify/UploadPopup.hpp>
#include <Geode/modify/DialogLayer.hpp>
#include <Geode/modify/ColorSelectLiveOverlay.hpp>
#include <Geode/modify/PagedListPopup.hpp>
#ifdef GEODE_IS_WINDOWS
#include <Geode/modify/EditorWindowPopup.hpp>
#include <Geode/modify/EmotePickerPopup.hpp>
#endif
#include <Geode/modify/IDNameBrowserPopup.hpp>
#include <Geode/modify/LevelBadgePopup.hpp>
#include <Geode/modify/MessageThreadsPage.hpp>
#include <Geode/modify/NewThreadPopup.hpp>
#if defined(GEODE_IS_MACOS) || defined(GEODE_IS_ANDROID)
#include <Geode/modify/SlideInLayer.hpp>
#endif

using namespace geode::prelude;
namespace dynamic = paimon::transitions::dynamic;

class $modify(PaimonDynamicPanelNodes, CCNode) {
    void addChild(CCNode* child, int z, int tag) {
        bool const animated = dynamic::isPanelTransitionsEnabled()
            && !dynamic::isInFastBypass()
            && !dynamic::defersOpenToShowLayer(child)
            && dynamic::panelWillChange(child, this, true);
        CCNode::addChild(child, z, tag);
        if (animated) dynamic::panelDidOpen(child);
    }

    void removeChild(CCNode* child, bool cleanup) {
        if (dynamic::isPanelTransitionsEnabled() && !dynamic::isInFastBypass()) {
            dynamic::panelWillChange(child, this, false);
        }
        CCNode::removeChild(child, cleanup);
    }

    void removeAllChildrenWithCleanup(bool cleanup) {
        if (dynamic::isInFastBypass() || !dynamic::isPanelTransitionsEnabled() ||
            typeinfo_cast<GameObject*>(this) != nullptr) {
            CCNode::removeAllChildrenWithCleanup(cleanup);
            return;
        }
        if (auto* director = CCDirector::get();
            director && static_cast<CCNode*>(this) == director->getRunningScene()) {
            dynamic::finishPanelAnimation();
            CCNode::removeAllChildrenWithCleanup(cleanup);
            return;
        }
        paimon::forEachChild(this, [&](CCNode* child) -> bool {
            return !dynamic::panelWillChange(child, this, false);
        });
        CCNode::removeAllChildrenWithCleanup(cleanup);
    }
};

class $modify(PaimonDynamicEndLevel, EndLevelLayer) {
    void showLayer(bool instant) {
        dynamic::PanelOpenScope scope(this, getParent());
        EndLevelLayer::showLayer(scope.active() || instant);
    }
};

class $modify(PaimonDynamicRetryLevel, RetryLevelLayer) {
    void showLayer(bool instant) {
        dynamic::PanelOpenScope scope(this, getParent());
        RetryLevelLayer::showLayer(scope.active() || instant);
    }
};

// several popup classes share each of these native show implementations.
class $modify(PaimonDynamicChallenges, ChallengesPage) {
    void show() { dynamic::PanelShowGuard guard(this); ChallengesPage::show(); }
};

class $modify(PaimonDynamicColorSelect, ColorSelectPopup) {
    void show() { dynamic::PanelShowGuard guard(this); ColorSelectPopup::show(); }
};

class $modify(PaimonDynamicCommunityCredits, CommunityCreditsPage) {
    void show() { dynamic::PanelShowGuard guard(this); CommunityCreditsPage::show(); }
};

class $modify(PaimonDynamicCustomSong, CustomSongLayer) {
    void show() { dynamic::PanelShowGuard guard(this); CustomSongLayer::show(); }
};

class $modify(PaimonDynamicInfo, InfoLayer) {
    void show() { dynamic::PanelShowGuard guard(this); InfoLayer::show(); }
};

class $modify(PaimonDynamicSetID, SetIDPopup) {
    void show() { dynamic::PanelShowGuard guard(this); SetIDPopup::show(); }
};

class $modify(PaimonDynamicSetupPulse, SetupPulsePopup) {
    void show() { dynamic::PanelShowGuard guard(this); SetupPulsePopup::show(); }
};

class $modify(PaimonDynamicUpload, UploadPopup) {
    void show() { dynamic::PanelShowGuard guard(this); UploadPopup::show(); }
};

// new 2.2091 implementations, with one hook per shared native address.
class $modify(PaimonDynamicLiveColor, ColorSelectLiveOverlay) {
    void show() { dynamic::PanelShowGuard guard(this); ColorSelectLiveOverlay::show(); }
};

class $modify(PaimonDynamicPagedList, PagedListPopup) {
    void show() { dynamic::PanelShowGuard guard(this); PagedListPopup::show(); }
};

#if defined(GEODE_IS_WINDOWS)
// Android64/ARM64: EditorWindowPopup::show (12B) and EmotePickerPopup::show (8B)
// are tail-call stubs whose 16-byte TulipHook trampolines can overwrite the
// adjacent onExit/onClose, so only hook them on Windows x64. FLAlertLayer::show
// and PaimonDynamicPanelNodes::addChild handle their open animation elsewhere.
class $modify(PaimonDynamicEditorWindow, EditorWindowPopup) {
    void show() { dynamic::PanelShowGuard guard(this); EditorWindowPopup::show(); }
};

class $modify(PaimonDynamicEmotePicker, EmotePickerPopup) {
    void show() { dynamic::PanelShowGuard guard(this); EmotePickerPopup::show(); }
};
#endif

class $modify(PaimonDynamicIDBrowser, IDNameBrowserPopup) {
    void show() { dynamic::PanelShowGuard guard(this); IDNameBrowserPopup::show(); }
};

class $modify(PaimonDynamicLevelBadge, LevelBadgePopup) {
    void show() { dynamic::PanelShowGuard guard(this); LevelBadgePopup::show(); }
};

class $modify(PaimonDynamicMessageThreads, MessageThreadsPage) {
    void show() { dynamic::PanelShowGuard guard(this); MessageThreadsPage::show(); }
};

class $modify(PaimonDynamicNewThread, NewThreadPopup) {
    void show() { dynamic::PanelShowGuard guard(this); NewThreadPopup::show(); }
};

class $modify(PaimonDynamicDialog, DialogLayer) {
    void animateInRandomSide() {
        dynamic::PanelOpenScope scope(this, getParent());
        float duration = m_animateTime;
        if (scope.active()) m_animateTime = 0.f;
        DialogLayer::animateInRandomSide();
        m_animateTime = duration;
    }
};

#if defined(GEODE_IS_MACOS) || defined(GEODE_IS_ANDROID)
class $modify(PaimonDynamicSlideIn, SlideInLayer) {
    void showLayer(bool instant) {
        dynamic::PanelOpenScope scope(this, getParent());
        SlideInLayer::showLayer(scope.active() || instant);
    }
    void hideLayer(bool instant) {
        bool animated = dynamic::panelWillChange(this, getParent(), false);
        SlideInLayer::hideLayer(animated || instant);
    }
};
#endif

class $modify(PaimonDynamicDropdown, GJDropDownLayer) {
    void showLayer(bool instant) {
        dynamic::PanelOpenScope scope(this, getParent());
        GJDropDownLayer::showLayer(scope.active() || instant);
        if (scope.active() && m_mainLayer) {
            m_mainLayer->stopAllActions();
            m_mainLayer->setPosition(m_endPosition);
        }
    }

    void hideLayer(bool instant) {
        bool animated = dynamic::panelWillChange(this, getParent(), false);
        GJDropDownLayer::hideLayer(animated || instant);
    }
};

#if !defined(GEODE_IS_ARM_MAC) && !defined(GEODE_IS_IOS) && !defined(GEODE_IS_ANDROID64)
class $modify(PaimonDynamicBlockingLayer, CCBlockLayer) {
    void showLayer(bool instant) {
        dynamic::PanelOpenScope scope(this, getParent());
        CCBlockLayer::showLayer(scope.active() || instant);
    }

    void hideLayer(bool instant) {
        bool animated = dynamic::panelWillChange(this, getParent(), false);
        CCBlockLayer::hideLayer(animated || instant);
    }
};
#endif
