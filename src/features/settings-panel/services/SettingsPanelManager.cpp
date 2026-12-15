#include "SettingsPanelManager.hpp"
#include "../ui/PaimonMultiSettingsPanel.hpp"
#include "../../../core/modules/ModuleRegistry.hpp"
#include <Geode/Geode.hpp>

using namespace cocos2d;

void SettingsPanelManager::toggle(int initialCategory) {
    if (m_panel && !m_panel->isClosing()) {
        close();
        return;
    }

    open(initialCategory);
}

void SettingsPanelManager::open(int initialCategory) {
    if (!paimon::modules::isEnabled("paimbnails.settingspanel.menu")) return;

    auto director = CCDirector::get();
    auto scene = director->getRunningScene();
    if (!scene) return;

    if (m_panel) {
        if (!m_panel->isClosing() && m_panel->getParent() == scene) {
            showCategory(initialCategory);
            return;
        }
        if (m_panel->getParent()) m_panel->removeFromParent();
        m_panel = nullptr;
    }

    CCSprite* blurredBg = nullptr;

    m_panel = PaimonMultiSettingsPanel::create(blurredBg, initialCategory);
    if (!m_panel) return;

    scene->addChild(m_panel, 10000);
}

void SettingsPanelManager::showCategory(int initialCategory) {
    if (!m_panel) return;
    m_panel->setSelectedCategory(initialCategory);
}

void SettingsPanelManager::close() {
    if (!m_panel) return;
    m_panel->removeFromParent();
    m_panel = nullptr;
}
