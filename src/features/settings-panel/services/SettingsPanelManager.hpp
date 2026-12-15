#pragma once

class PaimonMultiSettingsPanel;

class SettingsPanelManager {
public:
    static SettingsPanelManager& get() {
        static SettingsPanelManager instance;
        return instance;
    }

    void toggle(int initialCategory = 0);
    void open(int initialCategory = 0);
    void showCategory(int initialCategory);
    void close();

    // called on close animation end or panel destruction
    void notifyPanelRemoved(PaimonMultiSettingsPanel* panel = nullptr) {
        if (panel && m_panel != panel) return;
        m_panel = nullptr;
    }

private:
    SettingsPanelManager() = default;
    PaimonMultiSettingsPanel* m_panel = nullptr;
};
