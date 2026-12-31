#pragma once
#include "../../../ui/PaimonPopup.hpp"
#include "../../../utils/SafeNodeHandle.hpp"

#include "../../editor-suite/EditorPopupKit.hpp"
#include "../GifImportTypes.hpp"

#include <Geode/Geode.hpp>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

class PaimonLoadingOverlay;

namespace paimon::gifimport {

struct ProcessingProgress;
struct SourceLoadState;
struct HistoryEntry;
struct HistoryRecordState;

class GifImportPopup : public PaimonPopup {
public:
    static GifImportPopup* create();
    ~GifImportPopup();

private:
    bool init() override;
    void buildSourcePanel(cocos2d::CCMenu* menu);
    void buildOptionsPanel(cocos2d::CCMenu* menu);
    void cancelSourceLoad();

    void pickSource();
    void openHistory();
    void loadFromHistory(HistoryEntry const& entry, bool restoreOptions);
    void loadSource(std::filesystem::path const& path);
    void loadAnimated(
        std::filesystem::path const& path,
        std::shared_ptr<std::vector<std::uint8_t>> bytes);
    void loadWebP(
        std::filesystem::path const& path,
        std::shared_ptr<std::vector<std::uint8_t>> bytes);
    void loadSvg(
        std::filesystem::path const& path,
        std::shared_ptr<std::vector<std::uint8_t>> bytes);
    void loadStill(
        std::filesystem::path const& path,
        std::shared_ptr<std::vector<std::uint8_t>> bytes);
    void loadVideo(std::filesystem::path const& path);
    void applySource(
        std::filesystem::path const& path,
        std::shared_ptr<SourceAnimation> source,
        std::shared_ptr<std::vector<std::uint8_t>> sourceBytes = nullptr,
        std::string mediaType = {});
    void recordActiveHistory(
        std::filesystem::path const& path,
        std::shared_ptr<SourceAnimation> const& source,
        std::shared_ptr<std::vector<std::uint8_t>> const& sourceBytes,
        std::string const& mediaType,
        std::string const& existingId,
        std::string const& displayName,
        std::string const& logicalOriginalPath);
    void markActiveHistoryImported();
    void requestProcess();
    void startProcess();
    void applyProcessed(BuildResult result);
    void importObjects();
    void runBackground();

    void adjustResolution(int direction);
    void adjustColors(int direction);
    void adjustBudget(int direction);
    void adjustFrames(int direction);
    void adjustPixelSize(int direction);
    void adjustTolerance(int direction);
    void cycleMode(int direction);
    void stepBackground(int direction);
    void toggleBackground();
    void toggleSampling();
    void toggleDither();
    void toggleLoop();
    void toggleGlow();

    void loadOptions();
    void saveOptions() const;
    void refreshControls();
    void setStats(std::string const& text, cocos2d::ccColor3B color);
    void pollSourceLoad();
    void pollProcessing();
    void pollPreview();
    void displayPixels(std::vector<std::uint8_t> const& pixels, int width, int height, bool alias);
    void displaySource();
    void refreshProgress();
    void refreshPreview();
    void tick(float dt);
    void showBusy(std::string const& text);
    void hideBusy();
    void onSpawnFailed();
    void openSvgCreditsPopup();
    void promptInstallOpenVector();
    void cancelVectorize();

    Options m_options;
    std::filesystem::path m_path;
    std::shared_ptr<SourceAnimation> m_source;
    std::shared_ptr<SourceAnimation> m_scaled;
    std::shared_ptr<ImportPlan> m_plan;
    std::shared_ptr<SourceLoadState> m_sourceLoad;
    std::shared_ptr<ProcessingProgress> m_progress;
    std::vector<SvgFrame> m_vectorizedFrames;
    int m_vectorizedQuality = -1;
    int m_vectorizedMaxFrames = -1;
    int m_vectorizedSourceFrames = 0;
    std::shared_ptr<std::atomic<bool>> m_vectorizeCancel;
    bool m_openVectorPromptDeclined = false;
    bool m_processing = false;
    bool m_reprocess = false;
    int m_scaledFor = 0;
    float m_scaledBlur = -1.f;
    int m_previewFrame = 0;
    float m_previewElapsed = 0.f;
    std::uint64_t m_previewVersion = 0;
    std::string m_activeHistoryId;
    std::string m_pendingHistoryId;
    std::string m_pendingHistoryName;
    std::string m_pendingHistoryOriginalPath;
    std::shared_ptr<HistoryRecordState> m_historyRecordState;

    cocos2d::CCLabelBMFont* m_fileLabel = nullptr;
    cocos2d::CCLabelBMFont* m_statsLabel = nullptr;
    cocos2d::CCLabelBMFont* m_resolutionValue = nullptr;
    cocos2d::CCLabelBMFont* m_colorsValue = nullptr;
    cocos2d::CCLabelBMFont* m_budgetValue = nullptr;
    cocos2d::CCLabelBMFont* m_framesValue = nullptr;
    cocos2d::CCLabelBMFont* m_pixelSizeValue = nullptr;
    cocos2d::CCLabelBMFont* m_backgroundValue = nullptr;
    cocos2d::CCLabelBMFont* m_toleranceValue = nullptr;
    cocos2d::CCLayerColor* m_progressTrack = nullptr;
    cocos2d::CCLayerColor* m_progressFill = nullptr;
    cocos2d::CCSprite* m_previewSprite = nullptr;
    cocos2d::CCNode* m_previewHint = nullptr;
    editor::kit::Pill m_modePill;
    editor::kit::Pill m_samplingPill;
    editor::kit::Pill m_ditherPill;
    editor::kit::Pill m_loopPill;
    editor::kit::Pill m_glowPill;
    paimon::SafeNodeHandle<PaimonLoadingOverlay> m_busyOverlay;
};

} // namespace paimon::gifimport
