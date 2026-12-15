#pragma once
#include "../../../ui/PaimonPopup.hpp"

#include <Geode/Geode.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/ui/Scrollbar.hpp>
#include <Geode/ui/TextInput.hpp>
#include <deque>
#include <functional>
#include <string>
#include <vector>

class SongSearchRowWidget;

struct SongSearchEntry {
    int songID = 0;
    std::string title;
    std::string artist;
    std::string audioPath;
    std::string haystack;
};

class SongSearchPopup : public PaimonPopup {
public:
    using SelectCallback = std::function<void(int songID)>;

    static SongSearchPopup* create(SelectCallback callback);

    void onSongSelected(int songID);
    void onSongPreview(SongSearchEntry const* entry);
    void refreshAllRowsPlayState();
    int getCurrentPreviewSongID() const { return m_currentPreviewSongID; }
    cocos2d::CCNode* getScrollViewport() const { return m_scroll; }

protected:
    bool init(SelectCallback callback);

    void refreshLibrary();
    void runSearch();
    void rebuildRows();
    void repoolRows(bool force);
    void tickRows(float dt);
    void refreshSummary();
    void updateEmptyState();
    void stopPreview();
    void onClose(cocos2d::CCObject*) override;

    static bool fuzzyMatch(std::string const& query, std::string const& target, int& outScore);

private:
    SelectCallback m_callback;
    geode::TextInput* m_searchInput = nullptr;
    geode::ScrollLayer* m_scroll = nullptr;
    geode::Scrollbar* m_scrollbar = nullptr;
    cocos2d::CCLabelBMFont* m_previewLabel = nullptr;
    cocos2d::CCLabelBMFont* m_previewCaption = nullptr;
    cocos2d::CCLabelBMFont* m_resultsLabel = nullptr;
    cocos2d::CCSprite* m_resultsIcon = nullptr;
    cocos2d::CCLabelBMFont* m_emptyLabel = nullptr;
    cocos2d::CCLabelBMFont* m_hintLabel = nullptr;
    CCMenuItemSpriteExtra* m_stopBtn = nullptr;
    CCMenuItemSpriteExtra* m_clearBtn = nullptr;

    std::vector<SongSearchEntry> m_allDownloaded;
    std::vector<SongSearchEntry const*> m_filtered;
    std::size_t m_libToken = 0;

    std::deque<SongSearchRowWidget*> m_rowPool;
    int m_lastStartRow = -1;
    int m_currentPreviewSongID = 0;
    std::string m_previewTitle;

    static constexpr int kPoolRows = 5;
};

class SongSearchRowWidget : public cocos2d::CCLayer {
public:
    static SongSearchRowWidget* create(SongSearchPopup* parent);
    void setSong(SongSearchEntry const* song);
    void setRowIndex(int index);
    void updatePlayButton();
    SongSearchEntry const* getSong() const { return m_song; }

protected:
    bool init(SongSearchPopup* parent);

    void onPlayClicked(cocos2d::CCObject*);
    void onSelectClicked(cocos2d::CCObject*);

private:
    SongSearchPopup* m_parent = nullptr;
    SongSearchEntry const* m_song = nullptr;
    cocos2d::CCLayerColor* m_bg = nullptr;
    cocos2d::CCLabelBMFont* m_nameLabel = nullptr;
    cocos2d::CCLabelBMFont* m_artistLabel = nullptr;
    CCMenuItemSpriteExtra* m_playButton = nullptr;
};
