#include "SongSearchPopup.hpp"

#include "../../../utils/FilesystemPath.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/LocalAssetStore.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../menu-music/services/MenuMusicLibrary.hpp"
#include "../services/ProfileMusicManager.hpp"

#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/binding/FMODAudioEngine.hpp>
#include <Geode/ui/General.hpp>

#include <algorithm>
#include <charconv>
#include <cctype>
#include <cmath>

using namespace geode::prelude;
namespace ui = paimon::ui;

namespace {
    constexpr float kPopupW = 460.f;
    constexpr float kPopupH = 300.f;
    constexpr float kListW = 384.f;
    constexpr float kListH = 141.f;
    constexpr float kListY = 41.f;
    constexpr float kLeftX = (kPopupW - kListW) * 0.5f;
    constexpr float kSummaryH = 38.f;
    constexpr float kSummaryY = 223.f;
    constexpr float kToolbarY = 203.f;
    constexpr float kFooterY = 22.f;
    constexpr float kRowH = 47.f;

    constexpr ccColor4B kListColor{191, 114, 62, 255};
    constexpr ccColor4B kRowDark{161, 88, 44, 255};
    constexpr ccColor4B kRowLight{194, 114, 62, 255};
    constexpr ccColor4B kRowLine{0, 0, 0, 55};
    constexpr ccColor3B kCPColor{95, 230, 255};
    constexpr ccColor3B kZeroColor{255, 230, 200};

    constexpr float kSearchInputScale = 0.75f;
    constexpr float kSearchInputW = 298.f;
    constexpr float kSearchBtnW = 21.f;
    constexpr float kClearBtnW = 50.f;
    constexpr float kToolbarBtnScale = 0.70f;

    inline std::string tr(std::string const& key) {
        return Localization::get().getString(key);
    }

    std::string asciiLower(std::string const& s) {
        std::string out;
        out.reserve(s.size());
        for (char c : s) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            out.push_back(c);
        }
        return out;
    }

    CCLabelBMFont* makeFontLabel(std::string const& text, char const* font, float scale,
        ccColor3B color = {255, 255, 255}) {
        auto* label = CCLabelBMFont::create(text.c_str(), font);
        label->setScale(scale);
        label->setColor(color);
        return label;
    }

    CCSprite* makeIcon(char const* frame, float height) {
        auto* icon = paimon::SpriteHelper::safeCreateWithFrameName(frame);
        if (icon) icon->setScale(height / std::max(1.f, icon->getContentHeight()));
        return icon;
    }

    class ViewportClippedMenu : public cocos2d::CCMenu {
    public:
        static ViewportClippedMenu* create(cocos2d::CCNode* viewport) {
            auto* ret = new ViewportClippedMenu();
            if (ret && ret->init()) {
                ret->m_viewport = viewport;
                ret->autorelease();
                return ret;
            }
            CC_SAFE_DELETE(ret);
            return nullptr;
        }

        bool ccTouchBegan(cocos2d::CCTouch* touch, cocos2d::CCEvent* event) override {
            for (CCNode* n = this; n != nullptr; n = n->getParent()) {
                if (!n->isVisible()) return false;
            }
            if (m_viewport) {
                auto pt = touch->getLocation();
                auto size = m_viewport->getContentSize();
                auto bl = m_viewport->convertToWorldSpace({0.f, 0.f});
                auto tr = m_viewport->convertToWorldSpace({size.width, size.height});
                float minX = std::min(bl.x, tr.x);
                float maxX = std::max(bl.x, tr.x);
                float minY = std::min(bl.y, tr.y);
                float maxY = std::max(bl.y, tr.y);
                if (pt.x < minX || pt.x > maxX || pt.y < minY || pt.y > maxY) {
                    return false;
                }
            }
            return CCMenu::ccTouchBegan(touch, event);
        }

    private:
        cocos2d::CCNode* m_viewport = nullptr;
    };
}


SongSearchRowWidget* SongSearchRowWidget::create(SongSearchPopup* parent) {
    auto* ret = new SongSearchRowWidget();
    if (ret && ret->init(parent)) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool SongSearchRowWidget::init(SongSearchPopup* parent) {
    if (!CCLayer::init()) return false;

    m_parent = parent;
    this->setContentSize({kListW, kRowH});
    this->setAnchorPoint({0.f, 0.f});
    this->ignoreAnchorPointForPosition(false);

    m_bg = CCLayerColor::create(kRowDark, kListW, kRowH);
    m_bg->setPosition({0.f, 0.f});
    this->addChild(m_bg, 0);

    auto* line = CCLayerColor::create(kRowLine, kListW, 1.f);
    line->setPosition({0.f, 0.f});
    this->addChild(line, 1);

    m_nameLabel = CCLabelBMFont::create("?", "bigFont.fnt");
    m_nameLabel->setAnchorPoint({0.f, 0.5f});
    m_nameLabel->setPosition({12.f, 31.f});
    this->addChild(m_nameLabel, 2);

    m_artistLabel = CCLabelBMFont::create("?", "goldFont.fnt");
    m_artistLabel->setAnchorPoint({0.f, 0.5f});
    m_artistLabel->setPosition({12.f, 16.f});
    m_artistLabel->setOpacity(195);
    this->addChild(m_artistLabel, 2);

    auto* menu = ViewportClippedMenu::create(parent ? parent->getScrollViewport() : nullptr);
    menu->setPosition({0.f, 0.f});
    this->addChild(menu, 3);

    auto* playSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_playMusicBtn_001.png");
    if (!playSpr) playSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_playBtn2_001.png");
    if (!playSpr) playSpr = CCSprite::create();
    m_playButton = CCMenuItemSpriteExtra::create(
        playSpr, this, menu_selector(SongSearchRowWidget::onPlayClicked));
    float const playScale = 24.f / std::max(1.f, playSpr->getContentHeight());
    m_playButton->setScale(playScale);
    m_playButton->m_baseScale = playScale;
    m_playButton->setPosition({kListW - 81.f, kRowH * 0.5f});
    menu->addChild(m_playButton);

    auto* useBtn = ui::makeButton(
        tr("music.search.use").c_str(),
        [this] { onSelectClicked(nullptr); },
        ui::Btn::Green, 56.f, 0.62f, "goldFont.fnt"
    );
    useBtn->setPosition({kListW - 40.f, kRowH * 0.5f});
    menu->addChild(useBtn);

    return true;
}

void SongSearchRowWidget::setRowIndex(int index) {
    m_bg->setColor(index % 2 == 0
        ? ccColor3B{kRowDark.r, kRowDark.g, kRowDark.b}
        : ccColor3B{kRowLight.r, kRowLight.g, kRowLight.b});
}

void SongSearchRowWidget::setSong(SongSearchEntry const* song) {
    m_song = song;
    if (!song) {
        m_nameLabel->setString("?");
        m_artistLabel->setString("?");
        return;
    }

    m_nameLabel->setString(song->title.c_str());
    m_nameLabel->limitLabelWidth(262.f, 0.48f, 0.1f);

    m_artistLabel->setString(song->artist.c_str());
    m_artistLabel->limitLabelWidth(262.f, 0.38f, 0.1f);

    updatePlayButton();
}

void SongSearchRowWidget::updatePlayButton() {
    if (!m_song || !m_playButton) return;

    auto* fmod = FMODAudioEngine::sharedEngine();
    bool playing = false;
    if (fmod && m_parent) {
        playing = (m_parent->getCurrentPreviewSongID() == m_song->songID) &&
                  fmod->isMusicPlaying(0);
    }

    char const* frame = playing ? "GJ_stopMusicBtn_001.png" : "GJ_playMusicBtn_001.png";
    auto* spr = paimon::SpriteHelper::safeCreateWithFrameName(frame);
    if (spr) {
        float const scale = 24.f / std::max(1.f, spr->getContentHeight());
        spr->setScale(scale);
        m_playButton->setNormalImage(spr);
        m_playButton->setScale(scale);
        m_playButton->m_baseScale = scale;
    }
}

void SongSearchRowWidget::onPlayClicked(CCObject*) {
    if (!m_song || !m_parent) return;
    m_parent->onSongPreview(m_song);
}

void SongSearchRowWidget::onSelectClicked(CCObject*) {
    if (!m_song || !m_parent) return;
    m_parent->onSongSelected(m_song->songID);
}


SongSearchPopup* SongSearchPopup::create(SelectCallback callback) {
    auto* ret = new SongSearchPopup();
    if (ret && ret->init(std::move(callback))) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool SongSearchPopup::init(SelectCallback callback) {
    if (!PaimonPopup::init(kPopupW, kPopupH)) return false;

    m_callback = std::move(callback);
    this->setID("SongSearchPopup"_spr);
    this->setTitle(tr("music.search.title").c_str(), "goldFont.fnt", 0.7f, 20.f);
    this->addInfoButton(tr("music.search.title"), tr("music.search.info"));

    auto* summary = CCNode::create();
    summary->setAnchorPoint({0.f, 0.f});
    summary->ignoreAnchorPointForPosition(false);
    summary->setContentSize({kListW, kSummaryH});
    summary->setPosition({kLeftX, kSummaryY});
    summary->addChild(ui::makeInset({kListW, kSummaryH}, 80), -1);
    m_mainLayer->addChild(summary, 2);

    if (auto* icon = makeIcon("GJ_playMusicBtn_001.png", 18.f)) {
        icon->setColor(kCPColor);
        icon->setPosition({17.f, kSummaryH * 0.5f});
        summary->addChild(icon);
    }

    m_previewLabel = makeFontLabel("", "bigFont.fnt", 0.50f, kCPColor);
    m_previewLabel->setAnchorPoint({0.f, 0.5f});
    m_previewLabel->setPosition({31.f, 25.f});
    summary->addChild(m_previewLabel);

    m_previewCaption = makeFontLabel(tr("music.preview"), "goldFont.fnt", 0.38f);
    m_previewCaption->setAnchorPoint({0.f, 0.5f});
    m_previewCaption->setPosition({31.f, 11.f});
    summary->addChild(m_previewCaption);

    m_resultsLabel = makeFontLabel("0", "bigFont.fnt", 0.40f);
    m_resultsLabel->setAnchorPoint({1.f, 0.5f});
    m_resultsLabel->setPosition({kListW - 10.f, 19.f});
    summary->addChild(m_resultsLabel);

    m_resultsIcon = makeIcon("GJ_downloadsIcon_001.png", 13.f);
    if (m_resultsIcon) {
        m_resultsIcon->setOpacity(210);
        summary->addChild(m_resultsIcon);
    }

    auto* toolbar = ui::makeZeroMenu("song-search-toolbar"_spr);
    m_mainLayer->addChild(toolbar, 6);

    m_searchInput = TextInput::create(
        kSearchInputW / kSearchInputScale,
        tr("music.search.placeholder").c_str(),
        "bigFont.fnt"
    );
    m_searchInput->setScale(kSearchInputScale);
    m_searchInput->setCommonFilter(CommonFilter::Any);
    m_searchInput->setMaxCharCount(60);
    m_searchInput->setID("song-search-input"_spr);
    m_searchInput->setPosition({kLeftX + kSearchInputW * 0.5f, kToolbarY});
    m_searchInput->setCallback([this](std::string const&) { runSearch(); });
    m_searchInput->setEnterCallback([this](std::string const&) { runSearch(); });
    m_mainLayer->addChild(m_searchInput, 4);

    auto const searchBtnX = kLeftX + kSearchInputW + 5.f + kSearchBtnW * 0.5f;
    CCMenuItemSpriteExtra* searchBtn = nullptr;
    if (auto* findSpr = paimon::SpriteHelper::safeCreateWithFrameName("gj_findBtn_001.png")) {
        searchBtn = CCMenuItemExt::createSpriteExtra(findSpr, [this](CCMenuItemSpriteExtra*) {
            runSearch();
        });
        float const scale = 22.f / std::max(1.f, findSpr->getContentHeight());
        searchBtn->setScale(scale);
        searchBtn->m_baseScale = scale;
    } else {
        searchBtn = ui::makeButton(
            tr("music.search.button").c_str(),
            [this] { runSearch(); },
            ui::Btn::Green, kSearchBtnW, 0.62f, "goldFont.fnt"
        );
    }
    searchBtn->setPosition({searchBtnX, kToolbarY});
    toolbar->addChild(searchBtn);

    m_clearBtn = ui::makeButton(
        tr("music.search.clear").c_str(),
        [this] {
            if (m_searchInput) m_searchInput->setString("");
            runSearch();
        },
        ui::Btn::Gray, kClearBtnW, kToolbarBtnScale, "goldFont.fnt"
    );
    m_clearBtn->setPosition({kLeftX + kListW - kClearBtnW * 0.5f, kToolbarY});
    toolbar->addChild(m_clearBtn);

    auto* listBg = CCLayerColor::create(kListColor, kListW, kListH);
    listBg->setPosition({kLeftX, kListY});
    m_mainLayer->addChild(listBg, 2);

    m_scroll = ScrollLayer::create({kListW, kListH});
    m_scroll->setAnchorPoint({0.f, 0.f});
    m_scroll->ignoreAnchorPointForPosition(false);
    m_scroll->setPosition({kLeftX, kListY});
    m_scroll->setStealingTouches(true);
    m_scroll->enableTouchClipping(true);
    m_scroll->enableScrollClipping(true);
    m_scroll->m_contentLayer->setContentSize({kListW, kListH});
    m_mainLayer->addChild(m_scroll, 3);

    auto const listMidY = kListY + kListH * 0.5f;
    if (auto* borders = ListBorders::create()) {
        borders->setContentSize({kListW, kListH});
        borders->setPosition({kLeftX + kListW * 0.5f, listMidY});
        m_mainLayer->addChild(borders, 5);
    }

    m_scrollbar = Scrollbar::create(m_scroll);
    m_scrollbar->setPosition({kLeftX + kListW + 12.f, listMidY});
    m_mainLayer->addChild(m_scrollbar, 6);

    m_emptyLabel = makeFontLabel(tr("music.search.empty"), "bigFont.fnt", 0.40f, kZeroColor);
    m_emptyLabel->setPosition({kPopupW * 0.5f, listMidY});
    m_emptyLabel->setVisible(false);
    m_mainLayer->addChild(m_emptyLabel, 8);

    for (int i = 0; i < kPoolRows; ++i) {
        auto* row = SongSearchRowWidget::create(this);
        if (!row) continue;
        row->setVisible(false);
        row->setPosition({0.f, -kRowH});
        m_scroll->m_contentLayer->addChild(row);
        m_rowPool.push_back(row);
    }

    auto* footer = ui::makeZeroMenu("song-search-footer"_spr);
    m_mainLayer->addChild(footer, 6);

    m_hintLabel = makeFontLabel(tr("music.search.hint"), "goldFont.fnt", 0.45f, kZeroColor);
    m_hintLabel->setAnchorPoint({0.f, 0.5f});
    m_hintLabel->setPosition({kLeftX + 4.f, kFooterY});
    ui::shrinkLabelToFit(m_hintLabel, kListW - 84.f);
    m_mainLayer->addChild(m_hintLabel, 6);

    m_stopBtn = ui::makeButton(
        tr("music.stop_preview").c_str(),
        [this] { stopPreview(); },
        ui::Btn::Gray, 64.f, 0.65f, "goldFont.fnt"
    );
    m_stopBtn->setPosition({kLeftX + kListW - 32.f, kFooterY});
    m_stopBtn->setVisible(false);
    footer->addChild(m_stopBtn);

    this->schedule(schedule_selector(SongSearchPopup::tickRows), 1.f / 60.f);
    this->setTouchEnabled(true);
    this->setMouseEnabled(true);

    auto& library = paimon::menumusic::MenuMusicLibrary::get();
    WeakRef<SongSearchPopup> selfRef = this;
    m_libToken = library.addListener([selfRef] {
        if (auto self = selfRef.lock()) self->refreshLibrary();
    });
    refreshLibrary();
    library.syncDownloadedSongsAsync();
    return true;
}

void SongSearchPopup::refreshLibrary() {
    namespace menumusic = paimon::menumusic;

    std::vector<SongSearchEntry> entries;
    for (auto const& track : menumusic::MenuMusicLibrary::get().tracks()) {
        if (track.source != menumusic::TrackSource::GeometryDash) continue;
        if (track.audioPath.empty()) continue;

        auto const stem = paimon::paths::toUtf8(
            paimon::assets::pathFromUtf8(track.audioPath).stem());
        int songID = 0;
        auto const [end, error] = std::from_chars(
            stem.data(), stem.data() + stem.size(), songID);
        if (error != std::errc{} || end != stem.data() + stem.size() || songID <= 0) continue;

        SongSearchEntry entry;
        entry.songID = songID;
        entry.title = track.displayName.empty()
            ? paimon::paths::toUtf8(std::filesystem::path(track.audioPath).stem())
            : track.displayName;
        entry.artist = track.artist;
        entry.audioPath = track.audioPath;
        entry.haystack = asciiLower(entry.title + " " + entry.artist);
        entries.push_back(std::move(entry));
    }

    m_allDownloaded = std::move(entries);
    runSearch();
}

void SongSearchPopup::runSearch() {
    m_filtered.clear();

    std::string query;
    if (m_searchInput) query = asciiLower(m_searchInput->getString());

    if (query.empty()) {
        m_filtered.reserve(m_allDownloaded.size());
        for (auto const& entry : m_allDownloaded) {
            m_filtered.push_back(&entry);
        }
        std::sort(m_filtered.begin(), m_filtered.end(),
            [](SongSearchEntry const* a, SongSearchEntry const* b) {
                return asciiLower(a->title) < asciiLower(b->title);
            });
    } else {
        std::vector<std::pair<int, SongSearchEntry const*>> scored;
        scored.reserve(m_allDownloaded.size());
        for (auto const& entry : m_allDownloaded) {
            int score = 0;
            if (fuzzyMatch(query, entry.haystack, score)) {
                scored.emplace_back(score, &entry);
            }
        }
        std::sort(scored.begin(), scored.end(),
            [](auto const& a, auto const& b) { return a.first > b.first; });
        m_filtered.reserve(scored.size());
        for (auto const& [_, entry] : scored) {
            m_filtered.push_back(entry);
        }
    }

    rebuildRows();
    refreshSummary();
    refreshAllRowsPlayState();
}

void SongSearchPopup::rebuildRows() {
    if (!m_scroll || !m_scroll->m_contentLayer) return;

    float const contentH = std::max(kListH, static_cast<float>(m_filtered.size()) * kRowH);
    m_scroll->m_contentLayer->setContentSize({kListW, contentH});
    m_scroll->scrollToTop();
    m_lastStartRow = -1;
    repoolRows(true);
    updateEmptyState();
}

void SongSearchPopup::repoolRows(bool force) {
    if (!m_scroll || !m_scroll->m_contentLayer) return;

    int const total = static_cast<int>(m_filtered.size());
    float const contentH = m_scroll->m_contentLayer->getContentHeight();
    int start = static_cast<int>(std::floor(std::max(0.f, m_scroll->getScrollFromTop()) / kRowH));
    if (total <= 0) {
        start = 0;
    } else {
        start = std::clamp(start, 0, std::max(0, total - 1));
    }
    m_lastStartRow = start;

    for (int i = 0; i < static_cast<int>(m_rowPool.size()); ++i) {
        auto* row = m_rowPool[i];
        int const index = start + i;
        if (index >= total) {
            row->setVisible(false);
            row->setPosition({0.f, -kRowH});
            continue;
        }
        row->setRowIndex(index);
        if (force || row->getSong() != m_filtered[index]) {
            row->setSong(m_filtered[index]);
        }
        row->setPosition({0.f, contentH - static_cast<float>(index + 1) * kRowH});
        row->setVisible(true);
    }
}

void SongSearchPopup::tickRows(float) {
    if (!m_scroll || !m_scroll->m_contentLayer) return;
    int const start = static_cast<int>(
        std::floor(std::max(0.f, m_scroll->getScrollFromTop()) / kRowH));
    if (start != m_lastStartRow) {
        repoolRows(false);
    }
}

void SongSearchPopup::refreshSummary() {
    int const count = static_cast<int>(m_filtered.size());

    float rightEdge = kListW - 10.f;
    if (m_resultsLabel) {
        std::string txt = fmt::format(fmt::runtime(tr("music.search.results_fmt")), count);
        m_resultsLabel->setString(txt.c_str());
        m_resultsLabel->setScale(0.40f);
        m_resultsLabel->setOpacity(count > 0 ? 255 : 150);
        float const labelW = m_resultsLabel->getScaledContentSize().width;
        rightEdge = kListW - 10.f - labelW - 8.f;
    }
    if (m_resultsIcon) {
        float const iconW = m_resultsIcon->getScaledContentSize().width;
        m_resultsIcon->setPosition({rightEdge - iconW * 0.5f, 19.f});
        rightEdge -= iconW + 8.f;
    }

    bool const playing = m_currentPreviewSongID != 0 && !m_previewTitle.empty();
    if (m_previewLabel) {
        std::string preview = playing ? m_previewTitle : tr("music.search.no_preview");
        m_previewLabel->setString(preview.c_str());
        m_previewLabel->setColor(playing ? kCPColor : kZeroColor);
        m_previewLabel->setOpacity(playing ? 255 : 170);
        m_previewLabel->setScale(0.50f);
        ui::shrinkLabelToFit(m_previewLabel, std::max(40.f, rightEdge - 31.f));
    }
    if (m_stopBtn) m_stopBtn->setVisible(playing);
}

void SongSearchPopup::updateEmptyState() {
    if (!m_emptyLabel) return;
    bool const empty = m_filtered.empty();
    m_emptyLabel->setVisible(empty);
    if (empty) {
        m_emptyLabel->setString(tr("music.search.empty").c_str());
        m_emptyLabel->setScale(0.40f);
        ui::shrinkLabelToFit(m_emptyLabel, kListW - 30.f);
    }
}

bool SongSearchPopup::fuzzyMatch(std::string const& query, std::string const& target, int& outScore) {
    outScore = 0;
    if (query.empty()) {
        outScore = 1;
        return true;
    }
    if (target.empty()) return false;

    auto pos = target.find(query);
    if (pos != std::string::npos) {
        outScore = 10000;
        if (pos == 0) {
            outScore += 500;
        } else {
            outScore -= static_cast<int>(pos);
        }
        return true;
    }

    size_t qIdx = 0;
    int contiguous = 0;
    int matchedAtStart = 0;
    for (size_t tIdx = 0; tIdx < target.size() && qIdx < query.size(); ++tIdx) {
        if (target[tIdx] == query[qIdx]) {
            outScore += 5 + contiguous * 3;
            if (tIdx < 3 && qIdx == 0) matchedAtStart = 50;
            qIdx++;
            contiguous++;
        } else {
            contiguous = 0;
        }
    }

    if (qIdx < query.size()) {
        outScore = 0;
        return false;
    }

    outScore += matchedAtStart;
    return true;
}

void SongSearchPopup::stopPreview() {
    ProfileMusicManager::get().stopPreview();
    m_currentPreviewSongID = 0;
    m_previewTitle.clear();
    refreshSummary();
    refreshAllRowsPlayState();
}

void SongSearchPopup::onSongSelected(int songID) {
    if (m_callback) m_callback(songID);
    this->onClose(nullptr);
}

void SongSearchPopup::onSongPreview(SongSearchEntry const* entry) {
    if (!entry) return;

    auto& manager = ProfileMusicManager::get();
    bool const sameSongPlaying = (m_currentPreviewSongID == entry->songID) && manager.isPlaying();

    if (sameSongPlaying) {
        manager.stopPreview();
        m_currentPreviewSongID = 0;
        m_previewTitle.clear();
    } else {
        manager.playPreview(entry->audioPath, 0, 0);
        m_currentPreviewSongID = entry->songID;
        m_previewTitle = entry->title;
    }

    refreshSummary();
    refreshAllRowsPlayState();
}

void SongSearchPopup::refreshAllRowsPlayState() {
    for (auto* row : m_rowPool) {
        if (row && row->isVisible()) {
            row->updatePlayButton();
        }
    }
}

void SongSearchPopup::onClose(cocos2d::CCObject* sender) {
    this->unschedule(schedule_selector(SongSearchPopup::tickRows));
    if (m_libToken) {
        paimon::menumusic::MenuMusicLibrary::get().removeListener(m_libToken);
        m_libToken = 0;
    }
    if (m_searchInput) {
        m_searchInput->setCallback(nullptr);
        m_searchInput->setEnterCallback(nullptr);
    }
    paimon::ui::detachGeodeTextInputsRecursive(this);
    m_searchInput = nullptr;

    ProfileMusicManager::get().stopPreview();
    m_currentPreviewSongID = 0;
    m_previewTitle.clear();
    PaimonPopup::onClose(sender);
}
