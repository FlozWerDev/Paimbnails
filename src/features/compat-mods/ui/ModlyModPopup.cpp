#include "ModlyModPopup.hpp"
#include "ModlyCommentsPopup.hpp"
#include "ModlyProfilePopup.hpp"
#include "ModlyUIHelpers.hpp"
#include "../services/ModlyRepo.hpp"
#include "../../mod-previews/ui/ModPreviewGalleryPopup.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include <Geode/Geode.hpp>
#include <Geode/binding/CCMenuItemSpriteExtra.hpp>
#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/ui/Scrollbar.hpp>
#include <Geode/ui/TextArea.hpp>
#include <Geode/utils/web.hpp>

using namespace geode::prelude;

namespace paimon::compat_mods {

namespace {
    constexpr float kWidth = 440.f;
    constexpr float kHeight = 300.f;
    constexpr float kScrollW = 396.f;
    constexpr float kScrollH = 132.f;
    constexpr float kPreviewW = 78.f;
    constexpr float kPreviewH = 44.f;
}

bool ModlyModPopup::init(ModlyMod const& mod, bool reviewMode, geode::CopyableFunction<void()> onReviewed) {
    if (!PaimonPopup::init(kWidth, kHeight)) return false;
    paimon::markDynamicPopup(this);

    m_mod = mod;
    m_reviewMode = reviewMode;
    m_onReviewed = std::move(onReviewed);
    this->setTitle(m_mod.name.c_str());

    addInfoButton(paimon::loc::tx("Detalles del mod", "Mod Details"),
        paimon::loc::tx(
            "Informacion del mod, plataformas detectadas y su autor. Toca el nombre del autor para ver su "
            "perfil y las miniaturas para ampliarlas. Abajo: <cg>Descargar</c> abre "
            "el enlace del .geode, y GitHub/Discord/Ko-fi llevan a sus paginas.",
            "Mod details, detected platforms, and author. Tap the author's name to view their "
            "profile and thumbnails to enlarge them. Below: <cg>Download</c> opens "
            "the .geode link, and GitHub/Discord/Ko-fi open their pages."
        ));

    buildHeader();
    buildBody();
    buildButtons();
    return true;
}

void ModlyModPopup::buildHeader() {
    auto& repo = ModlyRepo::get();
    auto& loc = Localization::get();

    auto logo = createAvatar(repo.logoUrl(m_mod), m_mod.hasLogo, m_mod.name, 44.f, 9.f);
    logo->setPosition({36.f, kHeight - 66.f});
    m_mainLayer->addChild(logo, 2);

    float textX = 66.f;
    float rowY = kHeight - 54.f;

    auto version = CCLabelBMFont::create(fmt::format("v{}", m_mod.version).c_str(), "goldFont.fnt");
    version->setScale(0.42f);
    version->setAnchorPoint({0.f, 0.5f});
    version->setPosition({textX, rowY});
    m_mainLayer->addChild(version, 2);

    float pillX = textX + version->getContentSize().width * 0.42f + 8.f;

    auto addPill = [&](std::string const& text, ccColor3B color) {
        auto pill = createPill(text, color);
        pill->setPosition({pillX, rowY});
        m_mainLayer->addChild(pill, 2);
        pillX += pill->getContentSize().width + 5.f;
    };

    if (m_mod.state == "alpha") addPill("ALPHA", {235, 120, 60});
    else if (m_mod.state == "beta") addPill("BETA", {120, 110, 235});
    if (!m_mod.geodeVersion.empty()) addPill(fmt::format("Geode {}", m_mod.geodeVersion), {65, 125, 165});
    if (!m_mod.gdps.empty()) addPill(fmt::format("GDPS: {}", m_mod.gdps), {60, 160, 180});
    if (m_mod.isPack()) addPill(loc.getString("modly.type_pack"), {180, 110, 190});
    if (m_mod.isPrivateRepo) addPill("PRIV", {220, 145, 50});
    for (auto const& plat : m_mod.platforms) {
        if (pillX > kWidth - 46.f) break;
        auto [lbl, col] = platformBadgeStyle(plat, true);
        addPill(lbl, col);
    }

    auto const* author = repo.user(m_mod.authorUid);
    std::string authorName = author && !author->name.empty() ? author->name : m_mod.authorName;
    if (authorName.empty()) authorName = loc.getString("modly.unknown_author");

    auto authorMenu = CCMenu::create();
    authorMenu->setPosition(CCPointZero);
    authorMenu->setContentSize({kWidth, kHeight});
    m_mainLayer->addChild(authorMenu, 3);

    auto authorRow = CCNode::create();
    float avatarSize = 18.f;
    float rowMid = avatarSize / 2.f;

    auto avatar = createAvatar(
        author ? repo.photoUrl(*author) : "",
        author && author->hasPhoto,
        authorName, avatarSize);
    avatar->setPosition({rowMid, rowMid});
    authorRow->addChild(avatar, 1);

    auto nameLabel = CCLabelBMFont::create(
        fmt::format("{} {}", loc.getString("modly.by"), authorName).c_str(), "bigFont.fnt");
    nameLabel->setScale(0.36f);
    nameLabel->setAnchorPoint({0.f, 0.5f});
    nameLabel->setPosition({avatarSize + 5.f, rowMid});
    fitLabelWidth(nameLabel, 150.f);
    authorRow->addChild(nameLabel, 1);

    float rowW = avatarSize + 5.f + nameLabel->getScaledContentSize().width;
    if (author) {
        if (auto* seal = createRankSeal(*author, 13.f)) {
            seal->setPosition({rowW + 4.f, rowMid});
            authorRow->addChild(seal, 1);
            rowW += 17.f;
        }
    }
    authorRow->setContentSize({rowW, avatarSize});

    auto authorBtn = CCMenuItemSpriteExtra::create(authorRow, this, menu_selector(ModlyModPopup::onAuthor));
    authorBtn->setAnchorPoint({0.f, 0.5f});
    authorBtn->setPosition({textX, kHeight - 78.f});
    authorBtn->setEnabled(author != nullptr);
    authorMenu->addChild(authorBtn);

    std::string sizePart;
    if (m_mod.fileSize > 0) {
        double mb = static_cast<double>(m_mod.fileSize) / (1024.0 * 1024.0);
        sizePart = mb >= 0.1
            ? fmt::format(" - {:.1f} MB", mb)
            : fmt::format(" - {} KB", std::max<int64_t>(1, m_mod.fileSize / 1024));
    }
    auto meta = CCLabelBMFont::create(
        fmt::format("{} - {} {}{}",
            formatModlyDate(m_mod.date),
            m_mod.downloads,
            loc.getString("modly.downloads"),
            sizePart).c_str(),
        "chatFont.fnt");
    meta->setScale(0.5f);
    meta->setAnchorPoint({1.f, 0.5f});
    meta->setOpacity(190);
    meta->setPosition({kWidth - 24.f, kHeight - 78.f});
    m_mainLayer->addChild(meta, 2);
}

void ModlyModPopup::buildBody() {
    auto& loc = Localization::get();

    if (auto* inset = paimon::ui::makeInset({kScrollW + 8.f, kScrollH + 8.f}, 90)) {
        inset->setPosition({(kWidth - kScrollW - 8.f) / 2.f, 64.f});
        m_mainLayer->addChild(inset, 1);
    }

    auto scroll = ScrollLayer::create({kScrollW, kScrollH});
    if (scroll) scroll->setAnchorPoint({0.f, 0.f});
    scroll->setPosition({(kWidth - kScrollW) / 2.f, 68.f});
    m_mainLayer->addChild(scroll, 2);

    auto content = scroll->m_contentLayer;
    float innerW = kScrollW - 16.f;
    float y = 0.f;

    auto* previews = buildPreviewStrip(innerW);
    if (previews) {
        y += previews->getContentSize().height + 10.f;
    }

    std::string bodyText;
    if (!m_mod.supportsCurrentPlatform()) {
        bodyText += "[!] " + loc.getString("compat.platform.unsupported") + "\n\n";
    }
    if (m_reviewMode) {
        if (m_mod.isPrivateRepo) bodyText += "[PRIVATE REPO] Contact author / FlozWer on Discord.\n";
        if (!m_mod.fileSha256.empty()) bodyText += "SHA-256: " + m_mod.fileSha256 + "\n";
        if (!m_mod.binaryEntries.empty()) {
            bodyText += "Binaries: ";
            for (size_t i = 0; i < m_mod.binaryEntries.size(); ++i) {
                if (i > 0) bodyText += ", ";
                bodyText += m_mod.binaryEntries[i];
            }
            bodyText += "\n";
        }
        for (auto const& w : m_mod.platformWarnings) {
            bodyText += "Warning: " + w + "\n";
        }
        if (!bodyText.empty()) bodyText += "\n";
    }
    std::string mainDesc = !m_mod.aboutMd.empty() ? m_mod.aboutMd : m_mod.description;
    if (mainDesc.empty()) mainDesc = loc.getString("modly.no_description");
    bodyText += mainDesc;

    auto text = SimpleTextArea::create(bodyText, "chatFont.fnt", 0.52f, innerW);
    text->setAnchorPoint({0.f, 0.f});
    text->setColor({255, 255, 255, mainDesc.empty() ? GLubyte{150} : GLubyte{225}});

    float textH = text->getContentSize().height;
    float totalH = std::max(y + textH + 12.f, kScrollH);

    content->setContentSize({kScrollW, totalH});
    content->setPositionY(kScrollH - totalH);

    text->setPosition({8.f, totalH - textH - 6.f});
    content->addChild(text);

    if (previews) {
        previews->setPosition({8.f, totalH - textH - 16.f - previews->getContentSize().height});
        content->addChild(previews);
    }

    scroll->moveToTop();

    if (auto* bar = Scrollbar::create(scroll)) {
        bar->setContentSize({8.f, kScrollH - 8.f});
        bar->setPosition({kWidth / 2.f + kScrollW / 2.f + 9.f, 68.f + kScrollH / 2.f});
        m_mainLayer->addChild(bar, 3);
    }
}

CCNode* ModlyModPopup::buildPreviewStrip(float width) {
    if (m_mod.previewCount <= 0) return nullptr;

    auto strip = CCNode::create();
    auto menu = CCMenu::create();
    menu->setPosition(CCPointZero);

    float x = 0.f;
    int shown = 0;
    for (int i = 1; i <= m_mod.previewCount; ++i) {
        if (x + kPreviewW > width) break;

        auto slot = createImageSlot(ModlyRepo::get().previewUrl(m_mod, i),
                                    kPreviewW, kPreviewH, 5.f, {18, 20, 30, 255});
        auto btn = CCMenuItemSpriteExtra::create(slot, this, menu_selector(ModlyModPopup::onPreview));
        btn->setTag(i);
        btn->setPosition({x + kPreviewW / 2.f, kPreviewH / 2.f});
        menu->addChild(btn);

        x += kPreviewW + 6.f;
        ++shown;
    }

    menu->setContentSize({x, kPreviewH});
    strip->addChild(menu);

    // tells the reader there are more shots than the row can hold.
    if (shown < m_mod.previewCount) {
        auto more = CCLabelBMFont::create(fmt::format("+{}", m_mod.previewCount - shown).c_str(), "bigFont.fnt");
        more->setScale(0.32f);
        more->setAnchorPoint({0.f, 0.5f});
        more->setOpacity(170);
        more->setPosition({x + 2.f, kPreviewH / 2.f});
        strip->addChild(more);
    }

    strip->setContentSize({width, kPreviewH});
    return strip;
}

void ModlyModPopup::buildButtons() {
    auto& loc = Localization::get();

    auto menu = CCMenu::create();
    menu->setPosition({kWidth / 2.f, 38.f});
    m_mainLayer->addChild(menu, 4);

    std::vector<CCNode*> buttons;

    auto downloadSpr = ButtonSprite::create(
        loc.getString("modly.download").c_str(), "goldFont.fnt", "GJ_button_01.png", 0.7f);
    buttons.push_back(CCMenuItemSpriteExtra::create(downloadSpr, this, menu_selector(ModlyModPopup::onDownload)));

    if (!m_mod.repo.empty()) {
        auto spr = ButtonSprite::create("GitHub", "bigFont.fnt", "GJ_button_04.png", 0.6f);
        buttons.push_back(CCMenuItemSpriteExtra::create(spr, this, menu_selector(ModlyModPopup::onRepo)));
    }
    if (!m_mod.discord.empty()) {
        auto spr = ButtonSprite::create("Discord", "bigFont.fnt", "GJ_button_04.png", 0.6f);
        buttons.push_back(CCMenuItemSpriteExtra::create(spr, this, menu_selector(ModlyModPopup::onDiscord)));
    }
    if (!m_mod.kofi.empty()) {
        auto spr = ButtonSprite::create("Ko-fi", "bigFont.fnt", "GJ_button_05.png", 0.6f);
        buttons.push_back(CCMenuItemSpriteExtra::create(spr, this, menu_selector(ModlyModPopup::onKofi)));
    }

    if (m_reviewMode) {
        auto* acceptBtn = paimon::ui::makeButton(
            loc.getString("compat.pending.accept").c_str(),
            [this]() { submitReview("approve"); },
            paimon::ui::Btn::Green, 0.f, 0.65f, "goldFont.fnt");
        auto* rejectBtn = paimon::ui::makeButton(
            loc.getString("compat.pending.reject").c_str(),
            [this]() { submitReview("reject"); },
            paimon::ui::Btn::Red, 0.f, 0.65f, "goldFont.fnt");
        buttons.push_back(acceptBtn);
        buttons.push_back(rejectBtn);
    } else {
        auto* commentsBtn = paimon::ui::makeButton(
            loc.getString("modly.comments").c_str(),
            [this]() { onComments(nullptr); },
            paimon::ui::Btn::Blue, 0.f, 0.6f, "bigFont.fnt");
        buttons.push_back(commentsBtn);
    }

    float gap = 8.f;
    float total = 0.f;
    for (auto* btn : buttons) total += btn->getContentSize().width;
    total += gap * static_cast<float>(buttons.size() - 1);

    float x = -total / 2.f;
    for (auto* btn : buttons) {
        float w = btn->getContentSize().width;
        btn->setPosition({x + w / 2.f, 0.f});
        menu->addChild(btn);
        x += w + gap;
    }
}

void ModlyModPopup::onPreview(CCObject* sender) {
    auto* btn = typeinfo_cast<CCMenuItemSpriteExtra*>(sender);
    if (!btn) return;
    auto* gallery = paimon::mod_previews::ModPreviewGalleryPopup::create(
        btn->getTag(), m_mod.previewCount, ModlyRepo::get().previewUrlBase(m_mod));
    if (gallery) gallery->show();
}

void ModlyModPopup::onAuthor(CCObject*) {
    auto const* author = ModlyRepo::get().user(m_mod.authorUid);
    if (!author) return;
    if (auto* popup = ModlyProfilePopup::create(*author)) popup->show();
}

void ModlyModPopup::onComments(CCObject*) {
    if (auto* popup = ModlyCommentsPopup::create(m_mod)) popup->show();
}

void ModlyModPopup::onDownload(CCObject*) {
    auto url = ModlyRepo::get().downloadUrl(m_mod);
    if (!url.empty()) web::openLinkInBrowser(url);
}

void ModlyModPopup::submitReview(std::string const& action) {
    WeakRef<ModlyModPopup> self = this;
    ModlyRepo::get().reviewMod(m_mod.id, action, "", [self, action](bool ok, std::string const& msg) {
        auto popup = self.lock();
        if (!popup) return;
        auto& loc = Localization::get();
        if (!ok) {
            PaimonNotify::show(
                (msg.empty() ? loc.getString("compat.pending.action_error") : msg).c_str(),
                NotificationIcon::Error);
            return;
        }
        PaimonNotify::show(
            loc.getString(action == "approve" ? "compat.pending.accepted_ok" : "compat.pending.rejected_ok").c_str(),
            NotificationIcon::Success);
        if (popup->m_onReviewed) popup->m_onReviewed();
        popup->onClose(nullptr);
    });
}

void ModlyModPopup::onRepo(CCObject*) {
    if (!m_mod.repo.empty()) web::openLinkInBrowser(m_mod.repo);
}

void ModlyModPopup::onDiscord(CCObject*) {
    if (!m_mod.discord.empty()) web::openLinkInBrowser(m_mod.discord);
}

void ModlyModPopup::onKofi(CCObject*) {
    if (!m_mod.kofi.empty()) web::openLinkInBrowser(m_mod.kofi);
}

ModlyModPopup* ModlyModPopup::create(ModlyMod const& mod) {
    auto ret = new ModlyModPopup();
    if (ret->init(mod, false, {})) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

ModlyModPopup* ModlyModPopup::createForReview(ModlyMod const& mod, geode::CopyableFunction<void()> onReviewed) {
    auto ret = new ModlyModPopup();
    if (ret->init(mod, true, std::move(onReviewed))) {
        ret->autorelease();
        return ret;
    }
    delete ret;
    return nullptr;
}

} // namespace paimon::compat_mods
