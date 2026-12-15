#include "../../../utils/FilesystemPath.hpp"
#include "PaimonShopPopup.hpp"
#include "../../../utils/DynamicPopupRegistry.hpp"
#include "../services/PetManager.hpp"
#include "../../achievements/services/AchievementService.hpp"
#include "../../../utils/HttpClient.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../moderation/services/ModeratorUtils.hpp"
#include "../../../utils/FileDialog.hpp"
#include "../../../utils/InfoButton.hpp"
#include "../../../utils/ImageConverter.hpp"
#include "../../../utils/ImageLoadHelper.hpp"
#include "../../../utils/AtomicFileWrite.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../ui/PaimonUI.hpp"
#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/binding/GJAccountManager.hpp>
#include <fstream>

using namespace geode::prelude;
using namespace cocos2d;

namespace {
using paimon::loc::tx;
}

PaimonShopPopup* PaimonShopPopup::create() {
    auto ret = new PaimonShopPopup();
    if (ret && ret->init()) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool PaimonShopPopup::init() {
    if (!PaimonPopup::init(300.f, 240.f)) return false;

    this->setTitle(tx("Tienda de Mascotas", "Paimon Pet Shop"));

    auto content = m_mainLayer->getContentSize();
    float cx = content.width / 2.f;

    auto infoMenu = CCMenu::create();
    infoMenu->setPosition({0, 0});
    m_mainLayer->addChild(infoMenu, 15);

    auto iBtn = PaimonInfo::createInfoBtn(tx("Tienda de Mascotas", "Paimon Pet Shop"),
        tx("Explora y descarga imagenes de mascotas creadas por la comunidad!\n\n"
           "Cada mascota muestra su <cy>nombre</c>, <cy>creador</c> y <cy>tamaño</c>.\n"
           "Toca <cg>Obtener</c> para añadirla a tu Galeria de Mascota.\n\n"
           "Las mascotas son subidas por <cr>moderadores</c>.",
           "Browse and download community-made pet images!\n\n"
           "Each pet shows its <cy>name</c>, <cy>creator</c>, and <cy>file size</c>.\n"
           "Tap <cg>Get</c> to add it to your Pet Gallery.\n\n"
           "Pets are uploaded by <cr>moderators</c>."), this);
    if (iBtn) {
        iBtn->setPosition({content.width - 20.f, content.height - 20.f});
        infoMenu->addChild(iBtn);
    }

    if (PaimonUtils::isUserModerator()) {
        auto uploadSpr = paimon::ui::makeButtonSprite(tx("Subir", "Upload"), paimon::ui::Btn::Cyan, 0.f, 0.6f, "bigFont.fnt");
        auto uploadBtn = CCMenuItemSpriteExtra::create(
            uploadSpr, this, menu_selector(PaimonShopPopup::onUploadPet));
        uploadBtn->setPosition({55.f, content.height - 20.f});
        infoMenu->addChild(uploadBtn);
    }

    m_statusLabel = CCLabelBMFont::create(tx("Cargando tienda...", "Loading shop..."), "chatFont.fnt");
    m_statusLabel->setScale(0.6f);
    m_statusLabel->setColor({200, 200, 200});
    m_statusLabel->setPosition({cx, content.height / 2.f});
    m_mainLayer->addChild(m_statusLabel, 5);

    float scrollW = content.width - 16.f;
    float scrollH = content.height - 50.f;

    auto listBg = paimon::ui::makeInset({scrollW, scrollH});
    listBg->setPosition({8.f, 8.f});
    m_mainLayer->addChild(listBg, 4);

    m_scrollLayer = ScrollLayer::create({scrollW, scrollH});
    if (m_scrollLayer) m_scrollLayer->setAnchorPoint({0.f, 0.f});
    m_scrollLayer->setPosition({8.f, 8.f});
    m_scrollLayer->setVisible(false);
    m_mainLayer->addChild(m_scrollLayer, 5);

    fetchShopList();
    paimon::markDynamicPopup(this);
    return true;
}

void PaimonShopPopup::fetchShopList() {
    WeakRef<PaimonShopPopup> self = this;
    HttpClient::get().getPetShopList([self](bool success, std::string const& response) {
        auto popup = self.lock();
        if (!popup) return;

        if (!success) {
            if (popup->m_statusLabel) popup->m_statusLabel->setString(tx("Error al cargar la tienda", "Failed to load shop"));
            return;
        }

        auto res = matjson::parse(response);
        if (!res.isOk()) {
            if (popup->m_statusLabel) popup->m_statusLabel->setString(tx("Respuesta invalida", "Invalid response"));
            return;
        }
        auto json = res.unwrap();

        popup->m_items.clear();
        matjson::Value arr;
        if (json.contains("items") && json["items"].isArray()) {
            arr = json["items"];
        } else if (json.isArray()) {
            arr = json;
        } else {
            if (popup->m_statusLabel) popup->m_statusLabel->setString(tx("Aun no hay mascotas disponibles", "No pets available yet"));
            return;
        }

        auto arrRes = arr.asArray();
        if (!arrRes.isOk()) {
            if (popup->m_statusLabel) popup->m_statusLabel->setString(tx("Error al leer datos de la tienda", "Error parsing shop data"));
            return;
        }

        for (auto& item : arrRes.unwrap()) {
            PetShopItem p;
            p.id = item["id"].asString().unwrapOr("");
            p.name = item["name"].asString().unwrapOr(tx("Desconocido", "Unknown"));
            p.creator = item["creator"].asString().unwrapOr(tx("Desconocido", "Unknown"));
            p.format = item["format"].asString().unwrapOr("png");
            p.fileSize = static_cast<int>(item["fileSize"].asInt().unwrapOr(0));
            if (!p.id.empty()) popup->m_items.push_back(p);
        }

        if (popup->m_items.empty()) {
            if (popup->m_statusLabel) popup->m_statusLabel->setString(tx("Aun no hay mascotas disponibles", "No pets available yet"));
        } else {
            if (popup->m_statusLabel) popup->m_statusLabel->setVisible(false);
            popup->buildList();
        }
    });
}

void PaimonShopPopup::buildList() {
    if (!m_scrollLayer) return;

    auto content = m_mainLayer->getContentSize();
    float scrollW = content.width - 16.f;
    float rowH = 50.f;
    float totalH = std::max(rowH * (float)m_items.size() + 10.f,
                            m_scrollLayer->getContentSize().height);

    auto* sc = m_scrollLayer->m_contentLayer;
    sc->removeAllChildren();
    sc->setContentSize({scrollW, totalH});

    auto menu = CCMenu::create();
    menu->setPosition({0, 0});
    menu->setContentSize({scrollW, totalH});
    sc->addChild(menu, 10);

    float y = totalH - 30.f;

    for (auto& item : m_items) {
        auto stripe = paimon::ui::makeInset({scrollW - 4.f, rowH - 4.f}, 70);
        stripe->setPosition({2.f, y - rowH / 2.f + 2.f});
        sc->addChild(stripe);

        auto nameLbl = CCLabelBMFont::create(item.name.c_str(), "bigFont.fnt");
        nameLbl->setScale(0.3f);
        nameLbl->setAnchorPoint({0.f, 0.5f});
        nameLbl->setPosition({10.f, y + 8.f});
        sc->addChild(nameLbl);

        std::string meta = std::string(tx("por ", "by ")) + item.creator + " | " + formatFileSize(item.fileSize) + " | " + item.format;
        auto metaLbl = CCLabelBMFont::create(meta.c_str(), "chatFont.fnt");
        metaLbl->setScale(0.45f);
        metaLbl->setColor({180, 180, 180});
        metaLbl->setAnchorPoint({0.f, 0.5f});
        metaLbl->setPosition({10.f, y - 10.f});
        sc->addChild(metaLbl);

        std::string filename = item.id + "." + item.format;
        if (isAlreadyInGallery(filename)) {
            auto checkLbl = CCLabelBMFont::create(tx("Descargada", "Downloaded"), "bigFont.fnt");
            checkLbl->setScale(0.22f);
            checkLbl->setColor({100, 255, 100});
            checkLbl->setPosition({scrollW - 45.f, y});
            sc->addChild(checkLbl);
        } else {
            auto dlSpr = paimon::ui::makeButtonSprite(tx("Obtener", "Get"), paimon::ui::Btn::Green, 0.f, 0.55f, "bigFont.fnt");
            auto dlBtn = CCMenuItemSpriteExtra::create(
                dlSpr, this, menu_selector(PaimonShopPopup::onDownload));
            dlBtn->setPosition({scrollW - 45.f, y});
            auto data = CCString::createWithFormat("%s|%s|%s", item.id.c_str(), item.format.c_str(), item.name.c_str());
            dlBtn->setUserObject(data);
            menu->addChild(dlBtn);
        }

        y -= rowH;
    }

    m_scrollLayer->setVisible(true);
    m_scrollLayer->moveToTop();
}

void PaimonShopPopup::onDownload(CCObject* sender) {
    auto btn = typeinfo_cast<CCMenuItemSpriteExtra*>(sender);
    if (!btn) return;
    auto dataStr = typeinfo_cast<CCString*>(btn->getUserObject());
    if (!dataStr) return;

    std::string raw = dataStr->getCString();
    auto pos1 = raw.find('|');
    auto pos2 = raw.find('|', pos1 + 1);
    if (pos1 == std::string::npos || pos2 == std::string::npos) return;

    std::string itemId = raw.substr(0, pos1);
    std::string format = raw.substr(pos1 + 1, pos2 - pos1 - 1);
    std::string name = raw.substr(pos2 + 1);

    if (m_downloading.count(itemId)) return; // already downloading
    m_downloading.insert(itemId);

    PaimonNotify::show(fmt::format(fmt::runtime(tx("Descargando {}...", "Downloading {}...")), name), NotificationIcon::Info);

        WeakRef<PaimonShopPopup> self = this;
    HttpClient::get().downloadPetShopItem(itemId, format,
        [self, itemId, format, name](bool success, std::vector<uint8_t> const& data) {
            auto popup = self.lock();
            if (!popup) return;

            popup->m_downloading.erase(itemId);

            if (!success || data.empty()) {
                log::error("[PetShop] Download failed for '{}' (success={}, dataSize={})", name, success, data.size());
                PaimonNotify::show(fmt::format(fmt::runtime(tx("Error al descargar {}", "Failed to download {}")), name), NotificationIcon::Error);
                return;
            }

            log::info("[PetShop] Downloaded '{}': {} bytes", name, data.size());

            std::string filename = itemId + "." + format;
            auto path = PetManager::get().galleryDir() / filename;
            {
                // tmp+rename: gallery readers never see a half-written file.
                if (!paimon::file::writeAtomically(path, std::span<uint8_t const>(data.data(), data.size()))) {
                    log::error("[PetShop] Could not save gallery file: {}", paimon::paths::toUtf8(path));
                    PaimonNotify::show(fmt::format(fmt::runtime(tx("Error al guardar {}", "Failed to save {}")), name), NotificationIcon::Error);
                    return;
                }

                log::info("[PetShop] Saved '{}' to gallery: {}", name, paimon::paths::toUtf8(path));

                PaimonNotify::show(fmt::format(fmt::runtime(tx("{} añadida a la galeria!", "{} added to gallery!")), name), NotificationIcon::Success);

                if (PetManager::get().config().selectedImage.empty()) {
                    PetManager::get().setImage(filename);
                }
                paimon::achievements::AchievementService::get().claimEventAchievement(
                    "paimon_shopper", "pet_download", itemId, false
                );
            }

            // refresh list so button changes to "downloaded"
            popup->fetchShopList();
        });
}

void PaimonShopPopup::onUploadPet(CCObject*) {
    WeakRef<PaimonShopPopup> self = this;
    pt::pickImage([self](geode::Result<std::optional<std::filesystem::path>> result) {
        auto popup = self.lock();
        if (!popup) return;
        auto pathOpt = std::move(result).unwrapOr(std::nullopt);
        if (!pathOpt || pathOpt->empty()) return;

        auto const& filepath = *pathOpt;
        std::error_code ec;
        if (!std::filesystem::exists(filepath, ec)) return;

        std::string format = ImageLoadHelper::isAnimatedImage(filepath) ? "gif" : "png";

        std::vector<uint8_t> data;
        if (format == "gif") {
            std::ifstream f(filepath, std::ios::binary | std::ios::ate);
            if (!f) {
                PaimonNotify::show(tx("Error al leer el archivo", "Failed to read file"), NotificationIcon::Error);
                return;
            }
            std::streamoff const size = f.tellg();
            if (size <= 0 || size > 16ll * 1024 * 1024) {
                PaimonNotify::show(tx("Archivo vacio o demasiado grande (>16MB)", "Empty file or too large (>16MB)"), NotificationIcon::Error);
                return;
            }
            f.seekg(0, std::ios::beg);
            data.resize(static_cast<size_t>(size));
            if (!f.read(reinterpret_cast<char*>(data.data()), size)) {
                PaimonNotify::show(tx("Error al leer el archivo", "Failed to read file"), NotificationIcon::Error);
                return;
            }
        } else {
            auto loaded = ImageLoadHelper::loadStaticImage(filepath, 16);
            if (!loaded.success || !loaded.texture || !loaded.buffer || loaded.width <= 0 || loaded.height <= 0) {
                PaimonNotify::show(tx("Error al convertir la imagen a PNG", "Failed to convert image to PNG"), NotificationIcon::Error);
                return;
            }

            if (!ImageConverter::rgbaToPngBuffer(loaded.buffer.get(),
                    static_cast<uint32_t>(loaded.width),
                    static_cast<uint32_t>(loaded.height),
                    data)) {
                loaded.texture->release();
                PaimonNotify::show(tx("Error al convertir la imagen a PNG", "Failed to convert image to PNG"), NotificationIcon::Error);
                return;
            }
            loaded.texture->release();
        }

        if (data.empty()) {
            PaimonNotify::show(tx("Archivo vacio", "Empty file"), NotificationIcon::Error);
            return;
        }

        std::string defaultName = paimon::paths::toUtf8(filepath.stem());

        auto* accountManager = GJAccountManager::get();
        if (!accountManager) {
            PaimonNotify::show(tx("Gestor de cuenta no disponible", "Account manager unavailable"), NotificationIcon::Error);
            return;
        }

        std::string creator = accountManager->m_username;
        if (creator.empty()) {
            PaimonNotify::show(tx("Debes iniciar sesion para subir mascotas", "You must be logged in to upload pets"), NotificationIcon::Error);
            return;
        }

        PaimonNotify::show(fmt::format(fmt::runtime(tx("Subiendo {}...", "Uploading {}...")), defaultName), NotificationIcon::Info);

        HttpClient::get().uploadPetShopItem(defaultName, creator, data, format,
            [self, defaultName](bool success, std::string const& response) {
                auto popup = self.lock();
                if (success) {
                    PaimonNotify::show(fmt::format(fmt::runtime(tx("{} subida a la tienda!", "{} uploaded to shop!")), defaultName), NotificationIcon::Success);
                    if (popup) {
                        popup->fetchShopList();
                    }
                } else {
                    PaimonNotify::show(fmt::format(fmt::runtime(tx("Error al subir: {}", "Upload failed: {}")), response), NotificationIcon::Error);
                }
            }
        );
    });
}

bool PaimonShopPopup::isAlreadyInGallery(std::string const& filename) const {
    auto path = PetManager::get().galleryDir() / filename;
    std::error_code ec;
    return std::filesystem::exists(path, ec);
}

std::string PaimonShopPopup::formatFileSize(int bytes) const {
    if (bytes < 1024) return fmt::format("{} B", bytes);
    if (bytes < 1024 * 1024) return fmt::format("{:.1f} KB", bytes / 1024.f);
    return fmt::format("{:.1f} MB", bytes / (1024.f * 1024.f));
}
