#include "../../../utils/FileDialog.hpp"
#include "../../../utils/FilesystemPath.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "MashupExportPopup.hpp"
#include "../services/MenuMusicLibrary.hpp"

#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/binding/FLAlertLayer.hpp>
#include <Geode/binding/MusicDownloadManager.hpp>
#include <Geode/loader/Mod.hpp>
#include <Geode/ui/Notification.hpp>
#include <Geode/ui/PopupManager.hpp>
#include <Geode/ui/TextInput.hpp>
#include <Geode/utils/general.hpp>
#include <Geode/utils/file.hpp>
#include <Geode/utils/string.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <system_error>
#include <vector>

using namespace geode::prelude;

namespace paimon::menumusic {

namespace ui = paimon::ui;
using paimon::loc::tx;

namespace {

void updateExportButtonInPlace(
    CCMenuItemSpriteExtra* item,
    char const* text,
    ui::Btn skin,
    ccColor3B labelColor = {255, 255, 255}
) {
    if (!item) return;
    float const baseScale = item->m_baseScale;
    if (auto* btn = typeinfo_cast<ButtonSprite*>(item->getNormalImage())) {
        if (text) btn->setString(text);
        ui::setButtonSkin(item, skin);
        if (btn->m_label) {
            float const inner = std::max(8.f, btn->getContentSize().width - 14.f);
            btn->m_label->limitLabelWidth(inner, btn->m_scale, 0.1f);
            btn->m_label->setColor(labelColor);
        }
        item->updateSprite();
        item->setScale(baseScale);
        item->m_baseScale = baseScale;
    }
}

std::string formatExportDuration(double ms) {
    int const totalSec = std::max(0, static_cast<int>(std::lround(ms))) / 1000;
    return fmt::format("{}:{:02}", totalSec / 60, totalSec % 60);
}

} // namespace

MashupExportPopup* MashupExportPopup::create(
    MashupProject project,
    bool startInFolderMode,
    std::function<void()> onExported
) {
    auto* ret = new MashupExportPopup();
    if (ret && ret->init(std::move(project), startInFolderMode, std::move(onExported))) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool MashupExportPopup::init(
    MashupProject project,
    bool startInFolderMode,
    std::function<void()> onExported
) {
    if (!PaimonPopup::init(440.f, 296.f)) return false;
    paimon::markDynamicPopup(this);

    m_project = std::move(project);
    m_onExported = std::move(onExported);
    clampMashupProject(m_project);
    m_normalize = m_project.normalize;

    setTitle(tx("Exportar Mashup", "Export Mashup"), "goldFont.fnt", 0.62f, 20.f);
    addCorners(SideArtStyle::PopupGold, 0.60f, false);
    addInfoButton("Export Mashup",
        paimon::loc::isSpanish()
            ? "<cj>1.</c> <cg>Musica de GD</c>: guarda <ID>.mp3 en la carpeta de canciones de Geometry Dash. Usa ese ID como <cy>Song ID</c> en tus niveles.\n"
              "<cj>2.</c> <cl>Carpeta especifica</c>: elige cualquier carpeta y nombre de archivo.\n"
              "<cj>3.</c> <co>Formato</c>: MP3, WAV, OGG o M4A (GD usa MP3).\n"
              "<cj>4.</c> <cp>Normalizar</c>: iguala el volumen del mix.\n\n"
              "El mix se genera con <cb>ffmpeg</c> fuera del hilo principal."
            : "<cj>1.</c> <cg>GD Music</c>: saves <ID>.mp3 in Geometry Dash's music folder. Use that ID as <cy>Song ID</c> in levels.\n"
              "<cj>2.</c> <cl>Specific folder</c>: pick any folder and file name.\n"
              "<cj>3.</c> <co>Format</c>: MP3, WAV, OGG or M4A (GD uses MP3).\n"
              "<cj>4.</c> <cp>Normalize</c>: evens out the mix volume.\n\n"
              "The mix is rendered with <cb>ffmpeg</c> off the main thread.");

    m_folderFormat = mashupFormatFromId(
        Mod::get()->getSavedValue<std::string>("mashupFolderFormat", "mp3"));
    int const savedBitrate = Mod::get()->getSavedValue<int>("mashupBitrateKbps", 192);
    m_bitrateKbps = (savedBitrate == 128 || savedBitrate == 192 || savedBitrate == 320) ? savedBitrate : 192;
    m_folderPath = Mod::get()->getSavedValue<std::string>("mashupLastFolder", "");

    auto const size = m_mainLayer->getContentSize();
    int const activeCount = mashupActiveClipCount(m_project);
    std::string const summaryText = fmt::format(
        "{}  |  {} {}  |  {}",
        m_project.name.empty() ? "My Mashup" : m_project.name,
        activeCount, activeCount == 1 ? "clip" : "clips",
        formatExportDuration(mashupProjectDurationMs(m_project)));
    if (auto* summaryLbl = CCLabelBMFont::create(summaryText.c_str(), "chatFont.fnt")) {
        summaryLbl->setScale(0.35f);
        summaryLbl->setColor(ui::palette::info);
        summaryLbl->limitLabelWidth(size.width - 70.f, 0.35f, 0.16f);
        summaryLbl->setPosition({size.width * 0.5f, size.height - 37.f});
        m_mainLayer->addChild(summaryLbl, 3);
    }

    buildModeSelector(size.width, size.height);
    buildFieldsPanel(size.width, size.height);
    buildOptions(size.width, size.height);
    buildStatusRow(size.width, size.height);

    if (m_idInput) {
        auto const lastId = Mod::get()->getSavedValue<std::string>("mashupLastId", "");
        if (!lastId.empty()) m_idInput->setString(lastId);
    }
    if (m_fileNameInput) {
        m_fileNameInput->setString(mashupSafeFileName(m_project.name).c_str());
    }

    m_folderMode = startInFolderMode;
    m_format = startInFolderMode ? m_folderFormat : MashupFormat::Mp3;
    refreshOptionButtons();
    refreshModeFields();

    return true;
}

void MashupExportPopup::onExit() {
    m_alive->store(false, std::memory_order_release);
    if (m_renderHandle) {
        m_renderHandle->cancel();
        m_renderHandle.reset();
    }
    m_busy = false;
    paimon::ui::unfocusGeodeTextInputsRecursive(this);
    paimon::ui::detachGeodeTextInputsRecursive(this);
    Popup::onExit();
}

void MashupExportPopup::buildModeSelector(float width, float height) {
    float const modeY = height - 58.f;
    float const cx = width * 0.5f;

    auto* menu = CCMenu::create();
    menu->setPosition({0.f, 0.f});
    m_mainLayer->addChild(menu, 4);

    m_gdModeBtn = ui::makeButton(tx("Musica de GD", "GD Music"), [this] { this->setMode(false); },
        ui::Btn::Gray, 130.f, 0.40f, "bigFont.fnt");
    if (m_gdModeBtn) {
        m_gdModeBtn->setPosition({cx - 70.f, modeY});
        menu->addChild(m_gdModeBtn);
    }
    m_folderModeBtn = ui::makeButton(tx("Carpeta Especifica", "Specific Folder"), [this] { this->setMode(true); },
        ui::Btn::Gray, 130.f, 0.40f, "bigFont.fnt");
    if (m_folderModeBtn) {
        m_folderModeBtn->setPosition({cx + 70.f, modeY});
        menu->addChild(m_folderModeBtn);
    }
}

void MashupExportPopup::buildFieldsPanel(float width, float height) {
    constexpr float panelH = 98.f;
    float const panelX = 18.f;
    float const panelW = width - 36.f;
    float const panelY = height - 70.f - panelH;

    auto* panel = CCNode::create();
    panel->setAnchorPoint({0.f, 0.f});
    panel->setContentSize({panelW, panelH});
    panel->setPosition({panelX, panelY});
    m_mainLayer->addChild(panel, 2);
    if (auto* bg = ui::makeInset({panelW, panelH}, 95)) {
        bg->setPosition({0.f, 0.f});
        panel->addChild(bg, -1);
    }

    float const cx = panelW * 0.5f;

    if (auto* info = ui::makeText(tx(
            "Se guardara como <ID>.mp3 en la carpeta de musica de Geometry Dash. Usa ese ID como Song ID en tus niveles.",
            "Saved as <ID>.mp3 in Geometry Dash's music folder. Use that ID as Song ID in your levels."),
            panelW - 24.f, 0.37f, ui::palette::muted, kCCTextAlignmentCenter)) {
        info->setPosition({cx, 78.f});
        panel->addChild(info, 1);
        m_gdNodes.push_back(info);
    }

    auto* fieldsMenu = CCMenu::create();
    fieldsMenu->setPosition({0.f, 0.f});
    panel->addChild(fieldsMenu, 4);

    m_idInput = TextInput::create(165.f, tx("ID de cancion (ej. 1234567)", "Song ID (e.g. 1234567)"), "chatFont.fnt");
    if (m_idInput) {
        m_idInput->setCommonFilter(CommonFilter::Uint);
        m_idInput->setMaxCharCount(10);
        m_idInput->setPosition({cx - 44.f, 40.f});
        m_idInput->setID("mashup-id-input"_spr);
        m_idInput->setCallback(ui::safeTextInputCallback<MashupExportPopup>(this, &MashupExportPopup::onIdChanged));
        panel->addChild(m_idInput, 2);
        m_gdNodes.push_back(m_idInput);
    }

    m_autoIdBtn = ui::makeButton(tx("ID Libre", "Auto ID"), [this] { this->onAutoId(); },
        ui::Btn::Cyan, 76.f, 0.38f, "bigFont.fnt");
    if (m_autoIdBtn) {
        m_autoIdBtn->setPosition({cx + 84.f, 40.f});
        m_autoIdBtn->setID("mashup-auto-id-btn"_spr);
        fieldsMenu->addChild(m_autoIdBtn);
        m_gdNodes.push_back(m_autoIdBtn);
    }

    m_gdDirLabel = CCLabelBMFont::create("", "chatFont.fnt");
    if (m_gdDirLabel) {
        m_gdDirLabel->setScale(0.32f);
        m_gdDirLabel->setColor(ui::palette::dim);
        m_gdDirLabel->setPosition({cx, 13.f});
        m_gdDirLabel->setID("mashup-gd-dir-label"_spr);
        panel->addChild(m_gdDirLabel, 1);
        m_gdNodes.push_back(m_gdDirLabel);
    }

    if (auto* folderPrompt = CCLabelBMFont::create(tx("Carpeta destino:", "Destination folder:"), "goldFont.fnt")) {
        folderPrompt->setScale(0.36f);
        folderPrompt->setAnchorPoint({0.f, 0.5f});
        folderPrompt->setColor({245, 220, 145});
        folderPrompt->setPosition({14.f, 82.f});
        panel->addChild(folderPrompt, 1);
        m_folderNodes.push_back(folderPrompt);
    }
    m_folderPathLabel = CCLabelBMFont::create("", "chatFont.fnt");
    if (m_folderPathLabel) {
        m_folderPathLabel->setScale(0.34f);
        m_folderPathLabel->setAnchorPoint({0.f, 0.5f});
        m_folderPathLabel->setColor(ui::palette::text);
        m_folderPathLabel->setPosition({14.f, 64.f});
        m_folderPathLabel->setID("mashup-folder-path-label"_spr);
        panel->addChild(m_folderPathLabel, 1);
        m_folderNodes.push_back(m_folderPathLabel);
    }

    m_chooseFolderBtn = ui::makeButton(tx("Elegir Carpeta", "Choose Folder"), [this] { this->chooseFolder(); },
        ui::Btn::Cyan, 116.f, 0.38f, "bigFont.fnt");
    if (m_chooseFolderBtn) {
        m_chooseFolderBtn->setPosition({panelW - 68.f, 73.f});
        m_chooseFolderBtn->setID("mashup-choose-folder-btn"_spr);
        fieldsMenu->addChild(m_chooseFolderBtn);
        m_folderNodes.push_back(m_chooseFolderBtn);
    }

    if (auto* filePrompt = CCLabelBMFont::create(tx("Nombre de archivo:", "File name:"), "goldFont.fnt")) {
        filePrompt->setScale(0.36f);
        filePrompt->setAnchorPoint({0.f, 0.5f});
        filePrompt->setColor({245, 220, 145});
        filePrompt->setPosition({14.f, 44.f});
        panel->addChild(filePrompt, 1);
        m_folderNodes.push_back(filePrompt);
    }
    m_fileNameInput = TextInput::create((panelW - 28.f) / 0.88f, tx("Nombre del mashup", "Mashup file name"), "chatFont.fnt");
    if (m_fileNameInput) {
        m_fileNameInput->setScale(0.88f);
        m_fileNameInput->setCommonFilter(CommonFilter::Text);
        m_fileNameInput->setMaxCharCount(72);
        m_fileNameInput->setPosition({cx, 20.f});
        m_fileNameInput->setID("mashup-filename-input"_spr);
        panel->addChild(m_fileNameInput, 2);
        m_folderNodes.push_back(m_fileNameInput);
    }
}

void MashupExportPopup::buildOptions(float width, float height) {
    constexpr float panelH = 98.f;
    float const panelY = height - 70.f - panelH;
    float const optionsY = panelY - 20.f;

    auto* menu = CCMenu::create();
    menu->setPosition({0.f, 0.f});
    m_mainLayer->addChild(menu, 4);

    static constexpr MashupFormat kFormats[] = {
        MashupFormat::Mp3, MashupFormat::Wav, MashupFormat::Ogg, MashupFormat::M4a
    };
    constexpr float kFormatW = 50.f;
    constexpr float kFormatGap = 5.f;
    constexpr float kFormatTotal = 4.f * kFormatW + 3.f * kFormatGap; // 215
    constexpr float kBitrateW = 46.f;
    constexpr float kBitrateGap = 5.f;
    constexpr float kBitrateTotal = 3.f * kBitrateW + 2.f * kBitrateGap; // 148
    constexpr float kGroupGap = 14.f;
    float const startX = (width - (kFormatTotal + kGroupGap + kBitrateTotal)) * 0.5f;

    float x = startX;
    for (std::size_t i = 0; i < 4; ++i) {
        auto format = kFormats[i];
        auto* btn = ui::makeButton(mashupFormatLabel(format), [this, format] { this->selectFormat(format); },
            ui::Btn::Gray, kFormatW, 0.38f, "bigFont.fnt");
        if (btn) {
            btn->setPosition({x + kFormatW * 0.5f, optionsY});
            btn->setID(std::string("mashup-format-") + mashupFormatId(format));
            menu->addChild(btn);
            m_formatBtns.push_back(btn);
        }
        x += kFormatW + kFormatGap;
    }

    x = startX + kFormatTotal + kGroupGap;
    static constexpr int kBitrates[] = {128, 192, 320};
    for (std::size_t i = 0; i < 3; ++i) {
        int kbps = kBitrates[i];
        auto* btn = ui::makeButton(fmt::format("{}k", kbps).c_str(),
            [this, kbps] { this->selectBitrate(kbps); },
            ui::Btn::Gray, kBitrateW, 0.38f, "bigFont.fnt");
        if (btn) {
            btn->setPosition({x + kBitrateW * 0.5f, optionsY});
            btn->setID(std::string("mashup-bitrate-") + std::to_string(kbps));
            menu->addChild(btn);
            m_bitrateBtns.push_back(btn);
        }
        x += kBitrateW + kBitrateGap;
    }

    m_normalizeBtn = ui::makeButton(tx("Normalizar volumen", "Normalize volume"), [this] { this->toggleNormalize(); },
        ui::Btn::Gray, 158.f, 0.38f, "bigFont.fnt");
    if (m_normalizeBtn) {
        m_normalizeBtn->setPosition({width * 0.5f, optionsY - 22.f});
        m_normalizeBtn->setID("mashup-normalize-btn"_spr);
        menu->addChild(m_normalizeBtn);
    }
}

void MashupExportPopup::buildStatusRow(float width, float height) {
    constexpr float panelH = 98.f;
    float const panelY = height - 70.f - panelH;
    float const optionsY = panelY - 20.f;
    float const normalizeY = optionsY - 22.f;
    float const statusY = normalizeY - 20.f;
    float const progressY = statusY - 15.f;
    float const actionsY = 24.f;

    m_statusLabel = CCLabelBMFont::create(tx("Listo.", "Ready."), "chatFont.fnt");
    if (m_statusLabel) {
        m_statusLabel->setScale(0.36f);
        m_statusLabel->setColor(ui::palette::muted);
        m_statusLabel->setPosition({width * 0.5f, statusY});
        m_statusLabel->setID("mashup-status-label"_spr);
        m_mainLayer->addChild(m_statusLabel, 4);
    }

    constexpr float barW = 376.f;
    constexpr float barH = 10.f;
    m_progressMaxW = barW - 6.f;
    m_progressBg = ui::makeInset({barW, barH}, 220);
    if (m_progressBg) {
        m_progressBg->ignoreAnchorPointForPosition(false);
        m_progressBg->setAnchorPoint({0.5f, 0.5f});
        m_progressBg->setPosition({width * 0.5f, progressY});
        m_progressBg->setID("mashup-progress-bg"_spr);
        m_progressBg->setVisible(false);
        m_mainLayer->addChild(m_progressBg, 4);

        m_progressFill = CCLayerColor::create(ccc4(120, 220, 255, 255));
        if (m_progressFill) {
            m_progressFill->setAnchorPoint({0.f, 0.f});
            m_progressFill->ignoreAnchorPointForPosition(false);
            m_progressFill->setContentSize({0.f, barH - 4.f});
            m_progressFill->setPosition({3.f, 2.f});
            m_progressFill->setID("mashup-progress-fill"_spr);
            m_progressBg->addChild(m_progressFill, 1);
        }
    }

    auto* menu = CCMenu::create();
    menu->setPosition({0.f, 0.f});
    m_mainLayer->addChild(menu, 5);

    m_exportBtn = ui::makeButton(tx("Exportar", "Export"), [this] { this->onExport(); },
        ui::Btn::Green, 140.f, 0.46f, "bigFont.fnt");
    if (m_exportBtn) {
        m_exportBtn->setPosition({width * 0.5f, actionsY});
        m_exportBtn->setID("mashup-export-btn"_spr);
        menu->addChild(m_exportBtn);
    }

    m_copyIdBtn = ui::makeButton(tx("Copiar ID", "Copy ID"), [this] { this->onCopyId(); },
        ui::Btn::Blue, 96.f, 0.38f, "bigFont.fnt");
    if (m_copyIdBtn) {
        m_copyIdBtn->setPosition({62.f, actionsY});
        m_copyIdBtn->setID("mashup-copy-id-btn"_spr);
        m_copyIdBtn->setVisible(false);
        menu->addChild(m_copyIdBtn);
    }

    m_openFolderBtn = ui::makeButton(tx("Abrir Carpeta", "Open Folder"), [this] { this->onOpenFolder(nullptr); },
        ui::Btn::Cyan, 116.f, 0.38f, "bigFont.fnt");
    if (m_openFolderBtn) {
        m_openFolderBtn->setPosition({width - 68.f, actionsY});
        m_openFolderBtn->setID("mashup-open-folder-btn"_spr);
        m_openFolderBtn->setVisible(false);
        menu->addChild(m_openFolderBtn);
    }
}

void MashupExportPopup::setMode(bool folderMode) {
    if (folderMode == m_folderMode) {
        refreshOptionButtons();
        refreshModeFields();
        return;
    }
    if (m_folderMode) m_folderFormat = m_format;
    m_folderMode = folderMode;
    m_format = m_folderMode ? m_folderFormat : MashupFormat::Mp3;
    refreshOptionButtons();
    refreshModeFields();
}

void MashupExportPopup::selectFormat(MashupFormat format) {
    if (!m_folderMode || m_busy) return;
    m_format = format;
    m_folderFormat = format;
    Mod::get()->setSavedValue<std::string>("mashupFolderFormat", mashupFormatId(format));
    refreshOptionButtons();
}

void MashupExportPopup::selectBitrate(int kbps) {
    if (m_busy) return;
    if (kbps != 128 && kbps != 192 && kbps != 320) return;
    m_bitrateKbps = kbps;
    Mod::get()->setSavedValue<int>("mashupBitrateKbps", kbps);
    refreshOptionButtons();
}

void MashupExportPopup::toggleNormalize() {
    if (m_busy) return;
    m_normalize = !m_normalize;
    refreshOptionButtons();
}

void MashupExportPopup::refreshOptionButtons() {
    if (m_gdModeBtn) ui::setButtonSkin(m_gdModeBtn, m_folderMode ? ui::Btn::Gray : ui::Btn::Cyan);
    if (m_folderModeBtn) ui::setButtonSkin(m_folderModeBtn, m_folderMode ? ui::Btn::Cyan : ui::Btn::Gray);
    if (m_gdModeBtn) {
        m_gdModeBtn->setEnabled(!m_busy);
        m_gdModeBtn->setOpacity(m_busy ? 150 : 255);
    }
    if (m_folderModeBtn) {
        m_folderModeBtn->setEnabled(!m_busy);
        m_folderModeBtn->setOpacity(m_busy ? 150 : 255);
    }

    static constexpr MashupFormat kFormats[] = {
        MashupFormat::Mp3, MashupFormat::Wav, MashupFormat::Ogg, MashupFormat::M4a
    };
    for (std::size_t i = 0; i < m_formatBtns.size() && i < 4; ++i) {
        auto* btn = m_formatBtns[i];
        if (!btn) continue;
        bool const active = m_format == kFormats[i];
        ui::setButtonSkin(btn, active ? ui::Btn::Cyan : ui::Btn::Gray);
        bool const enabled = m_folderMode && !m_busy;
        btn->setEnabled(enabled);
        btn->setOpacity(enabled ? (active ? 255 : 220) : 110);
    }

    static constexpr int kBitrates[] = {128, 192, 320};
    bool const bitrateEnabled = !m_busy && (!m_folderMode || mashupFormatUsesBitrate(m_format));
    for (std::size_t i = 0; i < m_bitrateBtns.size() && i < 3; ++i) {
        auto* btn = m_bitrateBtns[i];
        if (!btn) continue;
        bool const active = m_bitrateKbps == kBitrates[i];
        ui::setButtonSkin(btn, active ? ui::Btn::Cyan : ui::Btn::Gray);
        btn->setEnabled(bitrateEnabled);
        btn->setOpacity(bitrateEnabled ? (active ? 255 : 220) : 110);
    }

    if (m_normalizeBtn) {
        ui::setButtonSkin(m_normalizeBtn, m_normalize ? ui::Btn::Cyan : ui::Btn::Gray);
        m_normalizeBtn->setEnabled(!m_busy);
        m_normalizeBtn->setOpacity(m_busy ? 150 : 255);
    }
}

void MashupExportPopup::refreshFolderLabel() {
    if (!m_folderPathLabel) return;
    if (m_folderPath.empty()) {
        m_folderPathLabel->setString(tx("Sin carpeta seleccionada", "No folder selected"));
        m_folderPathLabel->setColor(ui::palette::muted);
    } else {
        m_folderPathLabel->setString(paimon::paths::toUtf8(paimon::paths::fromUtf8(m_folderPath)).c_str());
        m_folderPathLabel->setColor(ui::palette::text);
    }
    auto const size = m_mainLayer->getContentSize();
    m_folderPathLabel->limitLabelWidth(std::max(60.f, size.width - 36.f - 150.f), 0.34f, 0.16f);
}

void MashupExportPopup::refreshGdIdStatus() {
    if (!m_gdDirLabel) return;
    auto const dir = mashupGdMusicDir();
    auto const size = m_mainLayer->getContentSize();
    if (dir.empty()) {
        m_gdDirLabel->setString(tx("No se encontro la carpeta de musica de GD.", "GD's music folder was not found."));
        m_gdDirLabel->setColor(ui::palette::warning);
        m_gdDirLabel->limitLabelWidth(std::max(80.f, size.width - 70.f), 0.32f, 0.14f);
        return;
    }

    std::string const typed = m_idInput ? std::string(m_idInput->getString()) : std::string();
    std::string const valid = mashupValidateSongId(typed);
    if (!valid.empty()) {
        std::error_code ec;
        bool const exists = std::filesystem::exists(dir / (valid + ".mp3"), ec) && !ec;
        if (exists) {
            auto text = fmt::format(
                fmt::runtime(tx("Ya existe ({}.mp3) - se sobrescribira", "Already exists ({}.mp3) - will overwrite")),
                valid);
            m_gdDirLabel->setString(text.c_str());
            m_gdDirLabel->setColor(ui::palette::warning);
        } else {
            auto text = fmt::format(
                fmt::runtime(tx("Slot libre ({}.mp3)", "Free slot ({}.mp3)")),
                valid);
            m_gdDirLabel->setString(text.c_str());
            m_gdDirLabel->setColor(ui::palette::success);
        }
    } else {
        auto text = fmt::format(fmt::runtime(tx("Carpeta: {}", "Folder: {}")), paimon::paths::toUtf8(dir));
        m_gdDirLabel->setString(text.c_str());
        m_gdDirLabel->setColor(ui::palette::dim);
    }
    m_gdDirLabel->limitLabelWidth(std::max(80.f, size.width - 70.f), 0.32f, 0.14f);
}

void MashupExportPopup::onIdChanged(std::string const&) {
    refreshGdIdStatus();
}

void MashupExportPopup::onAutoId() {
    if (m_busy || !m_idInput) return;
    std::string const freeId = mashupFindFreeGdSongId();
    m_idInput->setString(freeId);
    refreshGdIdStatus();
}

void MashupExportPopup::onCopyId() {
    if (m_lastGdId.empty()) return;
    geode::utils::clipboard::write(m_lastGdId);
    Notification::create(
        fmt::format(fmt::runtime(tx("ID {} copiado al portapapeles.", "ID {} copied to clipboard.")), m_lastGdId),
        NotificationIcon::Success, 2.5f)->show();
}

void MashupExportPopup::refreshModeFields() {
    for (auto* node : m_gdNodes) {
        if (node) node->setVisible(!m_folderMode);
    }
    for (auto* node : m_folderNodes) {
        if (node) node->setVisible(m_folderMode);
    }

    refreshGdIdStatus();

    if (m_idInput) {
        bool const enabled = !m_folderMode && !m_busy;
        if (!enabled) paimon::ui::unfocusGeodeTextInput(m_idInput);
        m_idInput->setEnabled(enabled);
    }
    if (m_autoIdBtn) {
        bool const enabled = !m_folderMode && !m_busy;
        m_autoIdBtn->setEnabled(enabled);
        m_autoIdBtn->setOpacity(enabled ? 255 : 150);
    }
    if (m_fileNameInput) {
        bool const enabled = m_folderMode && !m_busy;
        if (!enabled) paimon::ui::unfocusGeodeTextInput(m_fileNameInput);
        m_fileNameInput->setEnabled(enabled);
    }
    if (m_chooseFolderBtn) {
        bool const enabled = m_folderMode && !m_busy;
        m_chooseFolderBtn->setEnabled(enabled);
        m_chooseFolderBtn->setOpacity(enabled ? 255 : 150);
    }
    refreshFolderLabel();
}

void MashupExportPopup::setBusy(bool busy) {
    m_busy = busy;
    if (m_exportBtn) {
        m_exportBtn->setEnabled(true);
        m_exportBtn->setOpacity(255);
        updateExportButtonInPlace(
            m_exportBtn,
            busy ? tx("Cancelar", "Cancel") : tx("Exportar", "Export"),
            busy ? ui::Btn::Red : ui::Btn::Green);
    }
    refreshOptionButtons();
    refreshModeFields();
}

void MashupExportPopup::setStatus(std::string const& text, ccColor3B color) {
    if (!m_statusLabel) return;
    m_statusLabel->setString(text.c_str());
    m_statusLabel->setColor(color);
    auto const size = m_mainLayer->getContentSize();
    m_statusLabel->limitLabelWidth(std::max(120.f, size.width - 48.f), 0.36f, 0.16f);
}

void MashupExportPopup::showProgress(float ratio) {
    if (!m_progressBg) return;
    if (ratio < 0.f) {
        m_progressBg->setVisible(false);
        if (m_progressFill) m_progressFill->setVisible(false);
        return;
    }
    m_progressBg->setVisible(true);
    if (m_progressFill) {
        m_progressFill->setVisible(true);
        float const clamped = std::clamp(ratio, 0.f, 1.f);
        m_progressFill->setContentSize({m_progressMaxW * clamped, m_progressFill->getContentSize().height});
    }
}

void MashupExportPopup::chooseFolder() {
    std::filesystem::path defaultPath;
    if (!m_folderPath.empty()) defaultPath = paimon::paths::fromUtf8(m_folderPath);
    auto weakThis = WeakRef<CCNode>(this);
    auto alive = m_alive;
    pt::pickFolder(defaultPath, [weakThis, alive](Result<std::optional<std::filesystem::path>> res) {
        auto ref = weakThis.lock();
        auto* self = ref ? typeinfo_cast<MashupExportPopup*>(ref.data()) : nullptr;
        if (!self || !alive->load() || !self->m_alive->load()) return;
        if (!res) return;
        auto value = res.unwrap();
        if (!value.has_value()) return;
        self->m_folderPath = paimon::paths::toUtf8(value.value());
        Mod::get()->setSavedValue<std::string>("mashupLastFolder", self->m_folderPath);
        self->refreshFolderLabel();
    });
}

bool MashupExportPopup::buildDestination(
    std::filesystem::path& outPath,
    std::string& outGdId,
    std::string& outError
) const {
    outGdId.clear();
    outPath.clear();
    outError.clear();

    if (!m_folderMode) {
        std::string id = mashupValidateSongId(m_idInput ? std::string(m_idInput->getString()) : std::string());
        if (id.empty()) {
            outError = tx("Ingresa un ID de cancion valido (solo digitos positivos).",
                          "Enter a valid song ID (positive digits only).");
            return false;
        }
        auto dir = mashupGdMusicDir();
        if (dir.empty()) {
            outError = tx("No se encontro la carpeta de musica de Geometry Dash.",
                          "Could not resolve Geometry Dash's music folder.");
            return false;
        }
        outGdId = id;
        outPath = dir / (id + ".mp3");
        return true;
    }

    if (m_folderPath.empty()) {
        outError = tx("Elige una carpeta destino.", "Choose a destination folder.");
        return false;
    }
    std::string rawName = m_fileNameInput ? std::string(m_fileNameInput->getString()) : std::string();
    while (!rawName.empty() && (rawName.front() == ' ' || rawName.front() == '\t')) rawName.erase(rawName.begin());
    while (!rawName.empty() && (rawName.back() == ' ' || rawName.back() == '\t' || rawName.back() == '\r' || rawName.back() == '\n')) {
        rawName.pop_back();
    }
    if (rawName.empty()) {
        outError = tx("Escribe un nombre de archivo.", "Enter a file name.");
        return false;
    }
    std::string name = mashupSafeFileName(rawName);
    if (name.empty()) {
        outError = tx("Nombre de archivo invalido.", "Invalid file name.");
        return false;
    }
    auto folder = paimon::paths::fromUtf8(m_folderPath);
    outPath = folder / paimon::paths::fromUtf8(name + mashupFormatExtension(m_format));
    return true;
}

void MashupExportPopup::onExport() {
    if (m_busy) {
        if (m_renderHandle) {
            m_renderHandle->cancel();
        }
        setStatus(tx("Cancelando...", "Cancelling..."), ui::palette::warning);
        return;
    }
    std::filesystem::path destination;
    std::string gdId;
    std::string error;
    if (!buildDestination(destination, gdId, error)) {
        setStatus(error, ui::palette::warning);
        showProgress(-1.f);
        return;
    }

    std::error_code ec;
    if (std::filesystem::exists(destination, ec) && !ec) {
        std::string body = fmt::format(
            fmt::runtime(tx("Ya existe:\n{}\n\n¿Sobrescribirlo?", "It already exists:\n{}\n\nOverwrite it?")),
            paimon::paths::toUtf8(destination.filename()));
        auto weakThis = WeakRef<CCNode>(this);
        auto alive = m_alive;
        bool const folderMode = m_folderMode;
        PopupManager::get().quickPopup(
            tx("Sobrescribir archivo", "Overwrite file"),
            body.c_str(),
            tx("Cancelar", "Cancel"),
            tx("Sobrescribir", "Overwrite"),
            [weakThis, alive, destination, gdId, folderMode](FLAlertLayer*, bool yes) {
                if (!yes) return;
                auto ref = weakThis.lock();
                auto* self = ref ? typeinfo_cast<MashupExportPopup*>(ref.data()) : nullptr;
                if (!self || !alive->load() || !self->m_alive->load()) return;
                self->startRender(destination, gdId, folderMode);
            }
        ).showInstant();
        return;
    }

    startRender(destination, gdId, m_folderMode);
}

void MashupExportPopup::startRender(
    std::filesystem::path const& destination,
    std::string const& gdId,
    bool folderMode
) {
    MashupProject out = m_project;
    out.normalize = m_normalize;
    clampMashupProject(out);
    if (mashupActiveClipCount(out) <= 0) {
        setStatus(tx("Agrega al menos un clip audible.", "Add at least one audible clip."), ui::palette::warning);
        return;
    }
    MashupFormat const format = folderMode ? m_format : MashupFormat::Mp3;

    if (m_openFolderBtn) m_openFolderBtn->setVisible(false);
    if (m_copyIdBtn) m_copyIdBtn->setVisible(false);
    setBusy(true);
    setStatus(tx("Renderizando mashup...", "Rendering mashup..."), ui::palette::gold);
    showProgress(0.f);

    auto weakThis = WeakRef<CCNode>(this);
    auto alive = m_alive;
    m_renderHandle = mashupRenderAsync(
        std::move(out), destination, format, m_bitrateKbps,
        [weakThis, alive](MashupRenderProgress progress) {
            auto ref = weakThis.lock();
            auto* self = ref ? typeinfo_cast<MashupExportPopup*>(ref.data()) : nullptr;
            if (!self || !alive->load() || !self->m_alive->load()) return;
            self->showProgress(progress.percent);
            auto text = fmt::format(fmt::runtime(tx("Renderizando... {:.0f}%", "Rendering... {:.0f}%")),
                progress.percent * 100.f);
            self->setStatus(text, ui::palette::gold);
        },
        [weakThis, alive, destination, gdId, folderMode](MashupRenderResult result) {
            auto ref = weakThis.lock();
            auto* self = ref ? typeinfo_cast<MashupExportPopup*>(ref.data()) : nullptr;
            if (!self || !alive->load() || !self->m_alive->load()) return;
            self->m_renderHandle.reset();
            if (result.cancelled) {
                self->setBusy(false);
                self->showProgress(-1.f);
                self->setStatus(tx("Exportacion cancelada.", "Export cancelled."), ui::palette::muted);
                return;
            }
            if (!result.success) {
                self->setBusy(false);
                self->showProgress(-1.f);
                std::string error = result.error.empty()
                    ? tx("No se pudo exportar el mashup.", "Could not export the mashup.")
                    : result.error;
                self->setStatus(error, ui::palette::danger);
                Notification::create(error, NotificationIcon::Error, 4.5f)->show();
                return;
            }
            self->showProgress(1.f);
            self->setBusy(false);
            self->finishSuccess(destination, gdId, folderMode);
        });
}

void MashupExportPopup::finishSuccess(
    std::filesystem::path const& destination,
    std::string const& gdId,
    bool folderMode
) {
    m_success = true;
    m_lastExportDir = destination.parent_path();
    std::string const pathStr = paimon::paths::toUtf8(destination);

    if (!folderMode && !gdId.empty()) {
        m_lastGdId = gdId;
        int const songId = geode::utils::numFromString<int>(gdId).unwrapOr(0);
        bool adopted = MenuMusicLibrary::get().adoptDownloadedSong(songId);
        if (!adopted) {
            MusicTrack track;
            track.id = "mashup_" + gdId;
            track.audioPath = pathStr;
            track.displayName = m_project.name.empty() ? ("Mashup " + gdId) : m_project.name;
            track.artist = "Mashup Studio";
            track.source = TrackSource::Local;
            track.addedUnixMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            MenuMusicLibrary::get().addTrack(track);
        }
        if (auto* mdm = MusicDownloadManager::sharedState()) {
            mdm->songStateChanged();
        }
        Mod::get()->setSavedValue<std::string>("mashupLastId", gdId);
        if (m_copyIdBtn) {
            m_copyIdBtn->setVisible(true);
            m_copyIdBtn->setEnabled(true);
        }
        refreshGdIdStatus();
        auto msg = fmt::format(
            fmt::runtime(tx("Guardado como {}.mp3 en la carpeta de musica de GD.", "Saved as {}.mp3 in GD's music folder.")),
            gdId);
        setStatus(msg, ui::palette::success);
        auto note = fmt::format(
            fmt::runtime(tx("Mashup guardado como {}.mp3", "Mashup saved as {}.mp3")), gdId);
        Notification::create(note, NotificationIcon::Success, 4.f)->show();
    } else {
        m_lastGdId.clear();
        auto msg = fmt::format(
            fmt::runtime(tx("Exportado a {}", "Exported to {}")), pathStr);
        setStatus(msg, ui::palette::success);
        Notification::create(tx("Mashup exportado!", "Mashup exported!"), NotificationIcon::Success, 3.5f)->show();
    }

    if (m_openFolderBtn) {
        m_openFolderBtn->setVisible(true);
        m_openFolderBtn->setEnabled(true);
    }
    if (m_onExported) m_onExported();
}

void MashupExportPopup::onOpenFolder(CCObject*) {
    if (m_lastExportDir.empty()) return;
    std::string const dir = paimon::paths::toUtf8(m_lastExportDir);
#if defined(GEODE_IS_MOBILE)
    geode::utils::clipboard::write(dir);
    Notification::create(tx("Ruta copiada al portapapeles.", "Path copied to clipboard."), NotificationIcon::Info, 3.f)->show();
#else
    if (!geode::utils::file::openFolder(paimon::paths::toSdkPath(m_lastExportDir))) {
        geode::utils::clipboard::write(dir);
        Notification::create(tx("No se pudo abrir la carpeta; ruta copiada.", "Could not open the folder; path copied."),
            NotificationIcon::Warning, 3.5f)->show();
    }
#endif
}

} // namespace paimon::menumusic
