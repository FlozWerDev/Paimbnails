#pragma once
#include "../../../ui/PaimonPopup.hpp"
#include "../mashup/MashupRenderer.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace geode { class TextInput; }

namespace paimon::menumusic {

class MashupExportPopup : public PaimonPopup {
public:
    static MashupExportPopup* create(
        MashupProject project,
        bool startInFolderMode = false,
        std::function<void()> onExported = nullptr);

protected:
    bool init(MashupProject project, bool startInFolderMode, std::function<void()> onExported);
    void onExit() override;

    void buildModeSelector(float width, float height);
    void buildFieldsPanel(float width, float height);
    void buildOptions(float width, float height);
    void buildStatusRow(float width, float height);

    void setMode(bool folderMode);
    void selectFormat(MashupFormat format);
    void selectBitrate(int kbps);
    void toggleNormalize();
    void refreshOptionButtons();
    void refreshModeFields();
    void refreshFolderLabel();
    void refreshGdIdStatus();
    void onIdChanged(std::string const& text);
    void onAutoId();
    void onCopyId();

    void chooseFolder();
    void onExport();
    bool buildDestination(std::filesystem::path& outPath, std::string& outGdId, std::string& outError) const;
    void startRender(std::filesystem::path const& destination, std::string const& gdId, bool folderMode);
    void setBusy(bool busy);
    void setStatus(std::string const& text, cocos2d::ccColor3B color);
    void showProgress(float ratio);
    void finishSuccess(std::filesystem::path const& destination, std::string const& gdId, bool folderMode);
    void onOpenFolder(cocos2d::CCObject*);

    MashupProject m_project;
    std::function<void()> m_onExported;
    bool m_folderMode = false;
    bool m_normalize = false;
    MashupFormat m_format = MashupFormat::Mp3;
    MashupFormat m_folderFormat = MashupFormat::Mp3;
    int m_bitrateKbps = 192;
    bool m_busy = false;
    bool m_success = false;
    std::string m_folderPath;
    std::string m_lastGdId;
    std::filesystem::path m_lastExportDir;

    std::shared_ptr<std::atomic<bool>> m_alive = std::make_shared<std::atomic<bool>>(true);
    std::shared_ptr<MashupRenderHandle> m_renderHandle;

    geode::TextInput* m_idInput = nullptr;
    geode::TextInput* m_fileNameInput = nullptr;
    cocos2d::CCLabelBMFont* m_folderPathLabel = nullptr;
    cocos2d::CCLabelBMFont* m_gdDirLabel = nullptr;
    cocos2d::CCLabelBMFont* m_statusLabel = nullptr;

    cocos2d::CCNode* m_progressBg = nullptr;
    cocos2d::CCLayerColor* m_progressFill = nullptr;
    float m_progressMaxW = 0.f;

    CCMenuItemSpriteExtra* m_gdModeBtn = nullptr;
    CCMenuItemSpriteExtra* m_folderModeBtn = nullptr;
    CCMenuItemSpriteExtra* m_autoIdBtn = nullptr;
    CCMenuItemSpriteExtra* m_chooseFolderBtn = nullptr;
    CCMenuItemSpriteExtra* m_normalizeBtn = nullptr;
    CCMenuItemSpriteExtra* m_exportBtn = nullptr;
    CCMenuItemSpriteExtra* m_copyIdBtn = nullptr;
    CCMenuItemSpriteExtra* m_openFolderBtn = nullptr;

    std::vector<CCMenuItemSpriteExtra*> m_formatBtns;
    std::vector<CCMenuItemSpriteExtra*> m_bitrateBtns;
    std::vector<cocos2d::CCNode*> m_gdNodes;
    std::vector<cocos2d::CCNode*> m_folderNodes;
};

} // namespace paimon::menumusic
