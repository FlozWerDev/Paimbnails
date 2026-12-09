#include "ModAuthFlow.hpp"
#include "UnifiedAuthFlow.hpp"

#include "../ui/PaimonPopup.hpp"
#include "../ui/PaimonUI.hpp"
#include "RuntimeLifecycle.hpp"
#include "BanPolicy.hpp"
#include "modules/ModuleRegistry.hpp"
#include "../utils/AccountVerifier.hpp"
#include "../utils/Base64.hpp"
#include "../utils/DynamicPopupRegistry.hpp"
#include "../utils/HttpClient.hpp"
#include "../utils/MainThreadDelay.hpp"
#include "../utils/PaimonNotification.hpp"
#include "../utils/SafeText.hpp"
#include "../utils/SpriteHelper.hpp"
#include "../utils/WebHelper.hpp"
#include "../features/badges/services/RoleService.hpp"
#include "../features/moderation/ui/VerificationCenterLayer.hpp"
#include "../features/transitions/services/TransitionManager.hpp"
#include "../features/twitch-requests/TwitchRequestManager.hpp"

#include <Geode/Geode.hpp>
#include <Geode/binding/ButtonSprite.hpp>
#include <Geode/binding/GJAccountManager.hpp>
#include <Geode/binding/ProfilePage.hpp>
#include <Geode/ui/General.hpp>
#include <Geode/ui/GeodeUI.hpp>
#include <Geode/ui/LoadingSpinner.hpp>
#include <Geode/utils/string.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>

using namespace geode::prelude;

namespace paimon::modauth {
namespace {

using paimon::auth::AuthIdentity;
using paimon::auth::LoginActions;
using paimon::auth::LoginChallenge;
using paimon::auth::LoginCompletion;
using paimon::auth::LoginMode;
using paimon::auth::LoginStage;
using paimon::auth::UnifiedAuthFlow;

constexpr auto kSessionTTL = std::chrono::hours(12);

std::string s_verifiedUser;
std::string s_verifiedCredential;
int s_verifiedAccount = 0;
SessionRoles s_verifiedRoles;
std::chrono::steady_clock::time_point s_verifiedAt;

StartupAccountStatus s_startupStatus = StartupAccountStatus::Unchecked;
std::string s_startupMessage;
int s_startupCheckedAccountID = 0;
std::string s_startupCheckedUsername;
int s_startupNotifiedAccountID = -1;

bool matchesAccount(std::string const& username, int accountID) {
    auto* account = GJAccountManager::get();
    auto* game = GameManager::get();
    if (!account || !game || accountID <= 0 || account->m_accountID != accountID) return false;

    std::string const accountName = account->m_username;
    std::string const playerName = game->m_playerName;
    if (!paimon::text::isSafeAccountName(accountName) ||
        !paimon::text::isSafeAccountName(playerName) ||
        !paimon::ban::sameAccountName(accountName, playerName)) {
        return false;
    }

    return !username.empty() && paimon::text::isSafeAccountName(username) &&
        paimon::ban::sameAccountName(username, playerName);
}

std::string activeCredential() {
    auto& http = HttpClient::get();
    if (auto token = http.getSessionToken(); !token.empty()) return token;
    return http.getModCode();
}

AuthIdentity currentIdentity() {
    auto account = AccountVerifier::get().verify();
    if (!account.loggedIn()) return {};
    return {account.accountID, std::move(account.username)};
}

bool isCurrentIdentity(AuthIdentity const& identity) {
    return !paimon::isRuntimeShuttingDown()
        && UnifiedAuthFlow::sameIdentity(identity, currentIdentity());
}

std::optional<matjson::Value> parseJsonPayload(std::string const& response) {
    auto jsonStart = response.find('{');
    if (jsonStart == std::string::npos) return std::nullopt;
    auto parsed = matjson::parse(response.substr(jsonStart));
    if (!parsed.isOk() || !parsed.unwrap().isObject()) return std::nullopt;
    return parsed.unwrap();
}

std::string stringField(matjson::Value const& value, char const* key) {
    if (!value.contains(key)) return {};
    return value[key].asString().unwrapOr("");
}

AuthIdentity responseIdentity(matjson::Value const& value) {
    auto id = value["accountID"].asInt().unwrapOr(0);
    return {
        id > 0 && id <= std::numeric_limits<int>::max() ? static_cast<int>(id) : 0,
        stringField(value, "username")
    };
}

SessionRoles parseRoles(matjson::Value const& json, bool authenticated) {
    SessionRoles roles;
    roles.authenticated = authenticated;
    if (!authenticated) return roles;

    if (json.contains("roles") && json["roles"].isObject()) {
        auto const& r = json["roles"];
        roles.isAdmin = r["admin"].asBool().unwrapOr(false);
        roles.isModerator = roles.isAdmin || r["moderator"].asBool().unwrapOr(false);
        roles.isVip = roles.isModerator || r["vip"].asBool().unwrapOr(false);
        roles.isHelper = r["helper"].asBool().unwrapOr(false);
        roles.isIdea = r["idea"].asBool().unwrapOr(false);
    } else {
        roles.isAdmin = json["isAdmin"].asBool().unwrapOr(false);
        roles.isModerator = roles.isAdmin || json["isModerator"].asBool().unwrapOr(false);
        roles.isVip = roles.isModerator || json["isVip"].asBool().unwrapOr(false);
        roles.isHelper = json["isHelper"].asBool().unwrapOr(false);
        roles.isIdea = json["isIdea"].asBool().unwrapOr(false);
    }
    roles.primaryRole = stringField(json, "primaryRole");
    if (roles.primaryRole.empty()) {
        roles.primaryRole = roles.isAdmin ? "admin"
            : roles.isModerator ? "moderator"
            : roles.isVip ? "vip"
            : roles.isHelper ? "helper"
            : roles.isIdea ? "idea" : "user";
    }
    if (json.contains("permissions") && json["permissions"].isArray()) {
        if (auto arr = json["permissions"].asArray(); arr.isOk()) {
            for (auto const& item : arr.unwrap()) {
                if (auto p = item.asString(); p.isOk() && !p.unwrap().empty()) {
                    roles.permissions.push_back(p.unwrap());
                }
            }
        }
    }
    return roles;
}

std::string formatRolesSummary(SessionRoles const& roles) {
    if (!roles.authenticated) return "Sin sesion activa";
    std::vector<std::string> badges;
    if (roles.isAdmin) badges.push_back("Admin");
    else if (roles.isModerator) badges.push_back("Moderador");
    if (roles.isVip && !roles.isAdmin && !roles.isModerator) badges.push_back("VIP");
    if (roles.isHelper) badges.push_back("Helper");
    if (roles.isIdea) badges.push_back("Idea");
    if (badges.empty()) return "Conectado (Usuario verificado)";
    std::string out = "Conectado: ";
    for (size_t i = 0; i < badges.size(); ++i) {
        if (i > 0) out += " + ";
        out += badges[i];
    }
    return out;
}

std::string commentKey(int accountID) {
    return fmt::format("auth-v3-temp-comment-{}", accountID);
}

int positiveCommentID(std::string response) {
    auto first = response.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return 0;
    auto last = response.find_last_not_of(" \t\r\n");
    int id = 0;
    auto parsed = std::from_chars(response.data() + first, response.data() + last + 1, id);
    return parsed.ec == std::errc{} && parsed.ptr == response.data() + last + 1 && id > 0 ? id : 0;
}

void postOfficialGD(AuthIdentity const& identity, std::string endpoint,
    std::string fields, std::function<void(bool, std::string)> callback) {
    auto* account = GJAccountManager::get();
    if (!isCurrentIdentity(identity)) {
        callback(false, {});
        return;
    }
    if (!account || account->m_GJP2.empty()) {
        callback(false, "NO_GJP2");
        return;
    }
    // GD credentials NEVER leave this fixed official Boomlings origin, even on HTTP redirect.
    std::string body = fmt::format("accountID={}&gjp2={}&secret=Wmfd2893gb7&{}",
        identity.accountID, HttpClient::encodeQueryParamForm(std::string(account->m_GJP2)), fields);
    web::WebRequest request;
    request.header("Content-Type", "application/x-www-form-urlencoded")
        .userAgent("")
        .followRedirects(false)
        .timeout(asp::Duration::fromSecs(15))
        .bodyString(std::move(body));
    WebHelper::dispatch(std::move(request), "POST", "https://www.boomlings.com/database/" + endpoint,
        [callback = std::move(callback)](web::WebResponse response) {
            callback(response.ok(), response.string().unwrapOr(""));
        });
}

std::string mapAuthError(std::string const& code, bool completing) {
    if (code == "BANNED") return "Tu cuenta esta baneada en Paimbnails.";
    if (code == "AUTH_RATE_LIMITED" || code == "MOD_AUTH_RATE_LIMITED" || code == "RATE_LIMITED") {
        return "Demasiados intentos. Espera unos minutos y reintenta.";
    }
    if (code == "AUTH_CHALLENGE_INVALID" || code == "CHALLENGE_REQUIRED") {
        return "El desafio vencio. Inicia uno nuevo.";
    }
    if (code == "AUTH_CHALLENGE_USED" || code == "AUTH_STALE_CHALLENGE" || code == "AUTH_CHALLENGE_CONFLICT") {
        return "Este desafio ya fue usado o reemplazado. Genera uno nuevo.";
    }
    if (code == "ACCOUNT_MISMATCH" || code == "USERNAME_MISMATCH" || code == "ACCOUNT_NOT_FOUND") {
        return "No se pudo confirmar tu cuenta de Geometry Dash.";
    }
    if (code == "GD_COMMENTS_UNAVAILABLE" || code == "VERIFY_FAILED") {
        return "Servidores de GD ocupados. Reintenta en unos segundos.";
    }
    if (code == "AUTH_NOT_CONFIGURED" || code == "MOD_AUTH_NOT_CONFIGURED") {
        return "El servidor aun no tiene configurada la autenticacion segura.";
    }
    if (code == "AUTH_COORDINATOR_UNAVAILABLE" || code == "AUTH_STORAGE_FAILED") {
        return "Servidor de autenticacion temporalmente no disponible.";
    }
    return completing
        ? "No se pudo verificar el comentario. Reintenta o usa el modo manual."
        : "No se pudo iniciar la sesion segura. Reintenta.";
}

std::shared_ptr<UnifiedAuthFlow> createUnifiedFlow() {
    static std::weak_ptr<UnifiedAuthFlow> active;
    static AuthIdentity activeIdentity;
    auto identity = currentIdentity();
    if (identity.accountID <= 0 || identity.username.empty()) return {};
    if (auto flow = active.lock(); flow && UnifiedAuthFlow::sameIdentity(identity, activeIdentity)) {
        return flow;
    }

    LoginActions actions;
    actions.isCurrentAccount = [identity] { return isCurrentIdentity(identity); };
    actions.startChallenge = [identity](auto callback) {
        HttpClient::get().startUnifiedAuth(identity.username, identity.accountID,
            [callback = std::move(callback)](bool ok, std::string const& body) {
                auto parsed = parseJsonPayload(body);
                if (!ok || !parsed) {
                    auto code = parsed ? stringField(*parsed, "code") : std::string();
                    callback({false, {}, {}, {}, mapAuthError(code, false)});
                    return;
                }
                auto const& json = *parsed;
                auto profileCode = stringField(json, "profileCode");
                if (profileCode.empty()) profileCode = stringField(json, "code");
                callback({
                    json["success"].asBool().unwrapOr(false),
                    responseIdentity(json),
                    stringField(json, "challengeToken"),
                    std::move(profileCode),
                    {}
                });
            });
    };
    actions.publishComment = [identity](std::string const& code, auto callback) {
        if (!UnifiedAuthFlow::validProfileCode(code)) {
            callback(false, 0, "Codigo de verificacion invalido.");
            return;
        }
        std::vector<uint8_t> bytes(code.begin(), code.end());
        auto encoded = paimon::base64Encode(bytes);
        std::replace(encoded.begin(), encoded.end(), '+', '-');
        std::replace(encoded.begin(), encoded.end(), '/', '_');
        auto fields = "comment=" + HttpClient::encodeQueryParamForm(encoded)
            + "&cType=1&userName=" + HttpClient::encodeQueryParamForm(identity.username);
        postOfficialGD(identity, "uploadGJAccComment20.php", std::move(fields),
            [callback = std::move(callback)](bool ok, std::string body) {
                if (!ok && body == "NO_GJP2") {
                    callback(false, 0, "GD no expone tu sesion (GJP2) para publicar automatico. Usa el modo Manual.");
                    return;
                }
                auto id = ok ? positiveCommentID(std::move(body)) : 0;
                callback(id > 0, id, id > 0 ? "" : "GD no confirmo el comentario. Puedes usar el modo manual.");
            });
    };
    actions.completeChallenge = [](std::string const& challengeToken, auto callback) {
        HttpClient::get().completeUnifiedAuth(challengeToken,
            [callback = std::move(callback)](bool ok, std::string const& response) {
                auto parsed = parseJsonPayload(response);
                if (!parsed) {
                    callback({false, false, {}, {}, 0, {}, "Respuesta invalida del servidor. Reintenta.", true});
                    return;
                }
                auto const& json = *parsed;
                auto errCode = stringField(json, "code");
                bool const pending = errCode == "PROFILE_CODE_NOT_FOUND";
                bool const retryable = pending
                    || json["retryable"].asBool().unwrapOr(false)
                    || errCode == "GD_COMMENTS_UNAVAILABLE"
                    || errCode == "VERIFY_FAILED"
                    || errCode == "AUTH_COORDINATOR_UNAVAILABLE"
                    || errCode == "AUTH_STORAGE_FAILED"
                    || errCode.empty();
                if (!ok || !json["success"].asBool().unwrapOr(false)) {
                    callback({
                        false,
                        pending,
                        {},
                        {},
                        0,
                        {},
                        pending
                            ? "El comentario aun no aparece en tu perfil de GD."
                            : mapAuthError(errCode, true),
                        retryable
                    });
                    return;
                }
                auto sessionToken = stringField(json, "sessionToken");
                if (sessionToken.empty()) sessionToken = stringField(json, "token");
                auto expiresAt = json["expiresAt"].asInt().unwrapOr(0);
                auto roles = parseRoles(json, true);
                callback({true, false, responseIdentity(json), std::move(sessionToken), expiresAt, std::move(roles), {}});
            });
    };
    actions.deleteComment = [identity](int id, auto callback) {
        if (id <= 0) {
            callback(false, "No hay comentario temporal identificado.");
            return;
        }
        postOfficialGD(identity, "deleteGJAccComment20.php",
            fmt::format("commentID={}&targetAccountID={}&cType=1", id, identity.accountID),
            [callback = std::move(callback)](bool ok, std::string body) {
                bool const deleted = ok && positiveCommentID(std::move(body)) == 1;
                callback(deleted, deleted ? "" : "Reintenta el borrado o elimina el comentario desde tu perfil.");
            });
    };
    actions.storeSession = [identity](std::string const& token, AuthIdentity const& verifiedId, int64_t expiresAt, SessionRoles const& roles) {
        if (!isCurrentIdentity(identity)) return;
        HttpClient::get().setSessionToken(token, verifiedId.username, verifiedId.accountID, expiresAt);
        setVerifiedSession(verifiedId.username, verifiedId.accountID, roles);
        Mod::get()->setSavedValue<bool>("is-verified-vip", isVerifiedVip());

        paimon::roles::UserRoles badgeRoles;
        badgeRoles.admin = roles.isAdmin;
        badgeRoles.mod = roles.isModerator || roles.isAdmin;
        badgeRoles.vip = roles.isVip || badgeRoles.mod;
        badgeRoles.helper = roles.isHelper;
        badgeRoles.idea = roles.isIdea;
        paimon::roles::RoleService::get().update(verifiedId.username, badgeRoles);
        paimon::requestDeferredModSave();
    };
    actions.rememberComment = [identity](int id) {
        Mod::get()->setSavedValue<int>(commentKey(identity.accountID), id);
        paimon::requestDeferredModSave();
    };
    actions.onLoggedIn = [] {
        paimon::twitch::TwitchRequestManager::get().restartWebRequests();
    };
    actions.schedule = [](std::function<void()> callback) {
        paimon::scheduleMainThreadDelay(3.f, [callback = std::move(callback)] { callback(); });
    };

    auto pending = Mod::get()->getSavedValue<int>(commentKey(identity.accountID), 0);
    auto flow = std::make_shared<UnifiedAuthFlow>(identity, std::move(actions), std::max(0, pending));
    activeIdentity = identity;
    active = flow;
    return flow;
}

void setNativeButtonEnabled(CCMenuItemSpriteExtra* item, bool enabled, paimon::ui::Btn skin) {
    if (!item) return;
    float const baseScale = item->m_baseScale;
    item->setEnabled(enabled);
    paimon::ui::setButtonSkin(item, enabled ? skin : paimon::ui::Btn::Gray);
    if (auto* sprite = typeinfo_cast<ButtonSprite*>(item->getNormalImage())) {
        if (sprite->m_label) {
            float const inner = std::max(8.f, sprite->getContentSize().width - 14.f);
            sprite->m_label->limitLabelWidth(inner, sprite->m_scale, 0.1f);
            sprite->m_label->setColor(enabled ? ccColor3B{255, 255, 255} : ccColor3B{170, 170, 170});
        }
    }
    item->updateSprite();
    item->setScale(baseScale);
    item->m_baseScale = baseScale;
}

class AccountSessionPopup final : public PaimonPopup {
    static constexpr float kPopupW   = 460.f;
    static constexpr float kPopupH   = 300.f;
    static constexpr float kListW    = 384.f;
    static constexpr float kListH    = 141.f;
    static constexpr float kListY    = 41.f;
    static constexpr float kLeftX    = (kPopupW - kListW) * 0.5f; // 38.f
    static constexpr float kSummaryH = 38.f;
    static constexpr float kSummaryY = 223.f;
    static constexpr float kToolbarY = 203.f;
    static constexpr float kFooterY  = 22.f;
    static constexpr float kRowH     = 47.f;

    std::shared_ptr<UnifiedAuthFlow> m_flow;
    CCLabelBMFont* m_roleBadge = nullptr;
    CCLabelBMFont* m_status = nullptr;
    CCLabelBMFont* m_code = nullptr;
    CCLabelBMFont* m_codeCaption = nullptr;
    CCLabelBMFont* m_codePlaceholder = nullptr;
    CCLabelBMFont* m_footerLabel = nullptr;
    geode::LoadingSpinner* m_spinner = nullptr;
    CCMenuItemSpriteExtra* m_automatic = nullptr;
    CCMenuItemSpriteExtra* m_manual = nullptr;
    CCMenuItemSpriteExtra* m_copy = nullptr;
    CCMenuItemSpriteExtra* m_confirm = nullptr;
    CCMenuItemSpriteExtra* m_cleanup = nullptr;
    CCMenuItemSpriteExtra* m_forget = nullptr;
    CCMenuItemSpriteExtra* m_cancelBtn = nullptr;
    CCMenuItemSpriteExtra* m_refresh = nullptr;
    CCMenuItemSpriteExtra* m_modCenter = nullptr;
    CCMenuItemSpriteExtra* m_logout = nullptr;
    bool m_refreshing = false;
    bool m_loggingOut = false;
    bool m_lastFooterCanMod = false;
    bool m_footerLayoutInit = false;
    bool m_lastFooterAuth = false;
    float m_summaryLeftMaxW = 240.f;
    std::string m_lastStatus;
    std::string m_lastCode;
    std::string m_lastRole;

    ~AccountSessionPopup() override {
        if (m_flow) m_flow->cancel();
    }

    bool init() override {
        m_flow = createUnifiedFlow();
        namespace ui = paimon::ui;
        constexpr float cx = kPopupW * 0.5f;
        if (!m_flow || !PaimonPopup::init(kPopupW, kPopupH)) return false;

        paimon::markDynamicPopup(this);
        setID("account-session-popup"_spr);
        setTitle("Cuenta Paimbnails", "goldFont.fnt", 0.7f, 20.f);
        addInfoButton("Inicio de sesion unificado",
            "Una sola sesion segura para <cg>todo Paimbnails</c> (Paimon Base, chat, peticiones, perfil y moderacion).\n\n"
            "<cg>Automatico (1 clic):</c> publica un codigo temporal en tu perfil de GD, el servidor comprueba que la cuenta es tuya, "
            "asigna tus <cy>permisos reales</c> (Usuario, VIP, Helper, Idea, Moderador o Admin) y borra solo ese comentario.\n\n"
            "Tu credencial de GD <cy>solo se envia a Geometry Dash</c>; nunca sale hacia Paimbnails.\n\n"
            "<cj>Manual:</c> copias el codigo, lo publicas en tu perfil y pulsas Confirmar.",
            Anchor::TopRight, {-18.f, -18.f});

        auto* menu = CCMenu::create();
        menu->setPosition({0.f, 0.f});
        menu->setTouchPriority(CCDirector::get()->getTouchDispatcher()->getTargetPrio() - 2);
        m_mainLayer->addChild(menu, 6);

        // Zone 1: Top Summary Inset (384 x 38 at {38, 223})
        auto account = AccountVerifier::get().verify();
        auto* headInset = ui::makeInset({kListW, kSummaryH}, 80);
        headInset->setPosition({kLeftX, kSummaryY});
        m_mainLayer->addChild(headInset, 1);

        if (auto* profSpr = paimon::SpriteHelper::safeCreateWithFrameName("GJ_profileButton_001.png")) {
            float const dim = std::max(profSpr->getContentWidth(), profSpr->getContentHeight());
            if (dim > 0.f) profSpr->setScale(22.f / dim);
            profSpr->setPosition({kLeftX + 20.f, kSummaryY + kSummaryH * 0.5f});
            m_mainLayer->addChild(profSpr, 2);
        }

        constexpr float kProfileBtnW = 78.f;
        float const profileBtnX = kLeftX + kListW - 10.f - kProfileBtnW * 0.5f;
        auto* profileBtn = ui::makeButton(
            "Mi perfil",
            [accountID = account.accountID] {
                if (auto* profile = ProfilePage::create(accountID, true)) profile->show();
            },
            ui::Btn::Gray, kProfileBtnW, 0.60f, "goldFont.fnt"
        );
        profileBtn->setPosition({profileBtnX, kSummaryY + kSummaryH * 0.5f});
        menu->addChild(profileBtn);

        constexpr float kTextLeftX = kLeftX + 38.f;
        float const profileLeftX = profileBtnX - kProfileBtnW * 0.5f;
        m_summaryLeftMaxW = std::max(40.f, profileLeftX - kTextLeftX - 10.f);

        auto* idLbl = CCLabelBMFont::create(fmt::format(" #{}", account.accountID).c_str(), "goldFont.fnt");
        idLbl->setScale(0.38f);
        idLbl->setAnchorPoint({0.f, 0.5f});

        auto* nameLbl = CCLabelBMFont::create(account.username.c_str(), "bigFont.fnt");
        nameLbl->setAnchorPoint({0.f, 0.5f});
        float const idW = idLbl->getScaledContentSize().width;
        nameLbl->limitLabelWidth(std::max(40.f, m_summaryLeftMaxW - idW), 0.46f, 0.16f);
        nameLbl->setPosition({kTextLeftX, kSummaryY + 25.f});
        m_mainLayer->addChild(nameLbl, 2);

        idLbl->setPosition({kTextLeftX + nameLbl->getScaledContentSize().width, kSummaryY + 25.f});
        m_mainLayer->addChild(idLbl, 2);

        m_roleBadge = CCLabelBMFont::create("Comprobando sesion...", "bigFont.fnt");
        m_roleBadge->setAnchorPoint({0.f, 0.5f});
        m_roleBadge->limitLabelWidth(m_summaryLeftMaxW, 0.32f, 0.16f);
        m_roleBadge->setPosition({kTextLeftX, kSummaryY + 11.f});
        m_roleBadge->setID("moderation-session-status"_spr);
        m_mainLayer->addChild(m_roleBadge, 2);

        // Zone 2: Flush Method Bar spanning [kLeftX, kLeftX + kListW] (189 + 6 + 189 = 384)
        constexpr float kMethodBtnW = 189.f;
        m_automatic = ui::makeButton(
            "Automatico (1 clic)", [this] { onAutomatic(); },
            ui::Btn::Green, kMethodBtnW, 0.66f, "goldFont.fnt"
        );
        m_automatic->setPosition({kLeftX + kMethodBtnW * 0.5f, kToolbarY});
        menu->addChild(m_automatic);

        m_manual = ui::makeButton(
            "Modo manual",
            [this] {
                m_flow->start(LoginMode::Manual);
                refreshUI();
            },
            ui::Btn::Cyan, kMethodBtnW, 0.66f, "goldFont.fnt"
        );
        m_manual->setPosition({kLeftX + kMethodBtnW + 6.f + kMethodBtnW * 0.5f, kToolbarY});
        menu->addChild(m_manual);

        // Zone 3: Main Content Well (384 x 141 at {38, 41}) with 3 alternating GD brown stripes
        constexpr ccColor4B kListColor{191, 114, 62, 255};
        constexpr ccColor4B kRowDark  {161, 88, 44, 255};
        constexpr ccColor4B kRowLight {194, 114, 62, 255};
        constexpr ccColor4B kRowLine  {0, 0, 0, 55};

        auto* wellBg = CCLayerColor::create(kListColor, kListW, kListH);
        wellBg->setPosition({kLeftX, kListY});
        m_mainLayer->addChild(wellBg, 2);

        for (int row = 0; row < 3; ++row) {
            float const rowY = kListY + kListH - (row + 1) * kRowH;
            auto* stripe = CCLayerColor::create(row % 2 == 0 ? kRowDark : kRowLight, kListW, kRowH);
            stripe->setPosition({kLeftX, rowY});
            m_mainLayer->addChild(stripe, 3);

            if (row < 2) {
                auto* sep = CCLayerColor::create(kRowLine, kListW, 1.f);
                sep->setPosition({kLeftX, rowY});
                m_mainLayer->addChild(sep, 4);
            }
        }

        if (auto* borders = geode::ListBorders::create()) {
            borders->setContentSize({kListW, kListH});
            borders->setPosition({cx, kListY + kListH * 0.5f});
            m_mainLayer->addChild(borders, 5);
        }

        // Row 1 (top, y = 135..182): live status + spinner
        float const row1MidY = kListY + kRowH * 2.5f; // 158.5f
        m_spinner = geode::LoadingSpinner::create(18.f);
        if (m_spinner) {
            m_spinner->setPosition({kLeftX + 18.f, row1MidY});
            m_spinner->setVisible(false);
            m_mainLayer->addChild(m_spinner, 4);
        }

        m_status = CCLabelBMFont::create("", "chatFont.fnt", 332.f / 0.56f, kCCTextAlignmentCenter);
        m_status->setScale(0.56f);
        m_status->setColor({255, 245, 230});
        m_status->setPosition({cx, row1MidY});
        m_mainLayer->addChild(m_status, 4);

        // Row 2 (middle, y = 88..135): challenge code or placeholder prompt
        float const row2MidY = kListY + kRowH * 1.5f; // 111.5f
        m_codeCaption = CCLabelBMFont::create("CODIGO DE VERIFICACION", "goldFont.fnt");
        m_codeCaption->setScale(0.32f);
        m_codeCaption->setPosition({cx, row2MidY + 12.5f});
        m_codeCaption->setVisible(false);
        m_mainLayer->addChild(m_codeCaption, 4);

        m_codePlaceholder = CCLabelBMFont::create(
            "Pulsa Automatico (1 clic) o Modo manual para iniciar.", "chatFont.fnt"
        );
        m_codePlaceholder->setScale(0.52f);
        m_codePlaceholder->setColor({255, 235, 210});
        paimon::ui::shrinkLabelToFit(m_codePlaceholder, kListW - 24.f);
        m_codePlaceholder->setPosition({cx, row2MidY});
        m_mainLayer->addChild(m_codePlaceholder, 4);

        m_code = CCLabelBMFont::create("", "bigFont.fnt");
        m_code->setScale(0.50f);
        m_code->setColor({255, 225, 100});
        m_code->setPosition({cx, row2MidY - 7.5f});
        m_mainLayer->addChild(m_code, 4);

        // Row 3 (bottom, y = 41..88): challenge actions
        float const row3MidY = kListY + kRowH * 0.5f; // 64.5f
        m_copy = ui::makeButton(
            "Copiar codigo",
            [this] {
                PlatformToolbox::copyToClipboard(m_flow->code());
                PaimonNotify::show("Codigo copiado. Publicalo en tu perfil de GD.", NotificationIcon::Info);
            },
            ui::Btn::Gray, 146.f, 0.62f, "goldFont.fnt"
        );
        m_copy->setPosition({cx - 78.f, row3MidY});
        menu->addChild(m_copy);

        m_confirm = ui::makeButton(
            "Confirmar",
            [this] {
                m_flow->confirm();
                refreshUI();
            },
            ui::Btn::Green, 146.f, 0.62f, "goldFont.fnt"
        );
        m_confirm->setPosition({cx + 78.f, row3MidY});
        menu->addChild(m_confirm);

        m_cleanup = ui::makeButton(
            "Borrar temporal",
            [this] {
                m_flow->retryCleanup();
                refreshUI();
            },
            ui::Btn::Cyan, 152.f, 0.62f, "goldFont.fnt"
        );
        m_cleanup->setPosition({cx - 80.f, row3MidY});
        menu->addChild(m_cleanup);

        m_forget = ui::makeButton(
            "Ya lo borre",
            [this] { onForgetComment(); },
            ui::Btn::Gray, 140.f, 0.62f, "goldFont.fnt"
        );
        m_forget->setPosition({cx + 80.f, row3MidY});
        menu->addChild(m_forget);

        m_cancelBtn = ui::makeButton(
            "Cancelar",
            [this] {
                if (m_flow) m_flow->cancel();
                refreshUI();
            },
            ui::Btn::Red, 146.f, 0.62f, "goldFont.fnt"
        );
        m_cancelBtn->setPosition({cx, row3MidY});
        m_cancelBtn->setVisible(false);
        menu->addChild(m_cancelBtn);

        // Zone 4: Footer (y = 22.f)
        m_footerLabel = CCLabelBMFont::create("Sesion unificada v3", "goldFont.fnt");
        m_footerLabel->setScale(0.42f);
        m_footerLabel->setAnchorPoint({0.f, 0.5f});
        m_footerLabel->setPosition({kLeftX + 4.f, kFooterY});
        m_mainLayer->addChild(m_footerLabel, 4);

        m_modCenter = ui::makeButton(
            "Moderacion", [this] { onOpenModCenter(); },
            ui::Btn::Green, 94.f, 0.60f, "goldFont.fnt"
        );
        menu->addChild(m_modCenter);

        m_refresh = ui::makeButton(
            "Permisos", [this] { onRefreshSession(); },
            ui::Btn::Cyan, 84.f, 0.60f, "goldFont.fnt"
        );
        menu->addChild(m_refresh);

        m_logout = ui::makeButton(
            "Cerrar sesion", [this] { onLogout(); },
            ui::Btn::Red, 102.f, 0.60f, "goldFont.fnt"
        );
        menu->addChild(m_logout);

        layoutFooter(false);
        refreshUI();
        if (!activeCredential().empty()) {
            onRefreshSession(!isAuthenticated());
        }
        scheduleUpdate();
        return true;
    }

    void layoutFooter(bool canMod) {
        std::vector<CCMenuItem*> items;
        if (canMod && m_modCenter) items.push_back(m_modCenter);
        if (m_refresh) items.push_back(m_refresh);
        if (m_logout) items.push_back(m_logout);
        paimon::ui::layoutButtonRow(items, kLeftX, kLeftX + kListW, kFooterY, 6.f, paimon::ui::RowAlign::Right);

        float rightEdge = kLeftX + kListW;
        for (auto* item : items) {
            if (!item) continue;
            float const halfW = item->getContentSize().width * std::abs(item->getScaleX()) * 0.5f;
            rightEdge = std::min(rightEdge, item->getPositionX() - halfW);
        }
        if (m_footerLabel) {
            m_footerLabel->setScale(0.42f);
            float const maxW = std::max(40.f, rightEdge - (kLeftX + 4.f) - 8.f);
            paimon::ui::shrinkLabelToFit(m_footerLabel, maxW);
        }
    }

    void onAutomatic() {
        if (m_flow->busy() || m_flow->commentID() > 0) return;
        WeakRef<AccountSessionPopup> self = this;
        createQuickPopup("Inicio de sesion automatico",
            "Al pulsar <cg>Autorizar</c>, el mod publicara un codigo temporal en <cy>tu perfil de GD</c>, "
            "iniciara sesion segura con tus permisos reales y borrara solo ese comentario.\n\n"
            "Tu credencial de GD <cy>nunca</c> se envia a Paimbnails.",
            "Cancelar", "Autorizar", [self](auto*, bool confirmed) {
                if (auto popup = self.lock(); popup && popup->getParent() && confirmed) {
                    popup->m_flow->start(LoginMode::Automatic);
                    popup->refreshUI();
                }
            });
    }

    void onForgetComment() {
        WeakRef<AccountSessionPopup> self = this;
        createQuickPopup("Comentario eliminado manualmente",
            "Confirma que ya borraste el comentario temporal desde tu perfil de GD.",
            "Cancelar", "Confirmar", [self](auto*, bool confirmed) {
                if (auto popup = self.lock(); popup && popup->getParent() && confirmed) {
                    popup->m_flow->acknowledgeManualCleanup();
                    popup->refreshUI();
                }
            });
    }

    void onRefreshSession(bool notifyOnSuccess = true) {
        if (m_refreshing || m_loggingOut) return;
        m_refreshing = true;
        refreshUI();
        WeakRef<AccountSessionPopup> self = this;
        refreshSession([self, notifyOnSuccess](SessionRoles const& roles) {
            auto popup = self.lock();
            if (!popup) return;
            popup->m_refreshing = false;
            popup->refreshUI();
            if (roles.authenticated) {
                if (notifyOnSuccess) {
                    PaimonNotify::show(formatRolesSummary(roles), NotificationIcon::Success);
                }
            } else if (!activeCredential().empty()) {
                PaimonNotify::show("No se pudo confirmar la sesion en el servidor.", NotificationIcon::Warning);
            }
        });
    }

    void onOpenModCenter() {
        if (!isVerified()) {
            onRefreshSession();
            return;
        }
        auto scene = VerificationCenterLayer::scene();
        if (!scene) return;
        onClose(nullptr);
        TransitionManager::get().pushScene(scene);
    }

    void onLogout() {
        if (m_loggingOut) return;
        m_loggingOut = true;
        if (m_flow) m_flow->cancel();
        refreshUI();
        WeakRef<AccountSessionPopup> self = this;
        logout([self](bool ok) {
            auto popup = self.lock();
            if (!popup) return;
            popup->m_loggingOut = false;
            popup->refreshUI();
            if (ok) {
                PaimonNotify::show("Sesion cerrada y revocada.", NotificationIcon::Info);
            } else {
                PaimonNotify::show("Sesion cerrada localmente (no se pudo confirmar con el servidor).", NotificationIcon::Warning);
            }
        });
    }

    void refreshUI() {
        auto roles = currentRoles();
        bool const hasCred = !activeCredential().empty();
        std::string roleText = m_loggingOut ? "Cerrando sesion..."
            : m_refreshing ? "Consultando permisos en el servidor..."
            : roles.authenticated ? formatRolesSummary(roles)
            : hasCred ? "Sesion guardada (pulsa Permisos para verificar)"
            : "Sin iniciar sesion";
        if (m_lastRole != roleText) {
            m_lastRole = roleText;
            m_roleBadge->setString(roleText.c_str());
            m_roleBadge->limitLabelWidth(m_summaryLeftMaxW, 0.32f, 0.16f);
            m_roleBadge->setColor(roles.authenticated
                ? (roles.isAdmin ? ccc3(255, 130, 130)
                    : roles.isModerator ? ccc3(110, 240, 150)
                    : roles.isVip ? ccc3(255, 215, 100)
                    : ccc3(120, 225, 255))
                : ccc3(255, 195, 110));
        }

        if (m_lastStatus != m_flow->status()) {
            m_lastStatus = m_flow->status();
            m_status->setString(m_lastStatus.c_str());
        }
        if (m_lastCode != m_flow->code()) {
            m_lastCode = m_flow->code();
            bool const hasCode = !m_lastCode.empty();
            m_code->setString(m_lastCode.c_str());
            m_code->setScale(0.50f);
            paimon::ui::shrinkLabelToFit(m_code, kListW - 28.f);
            m_code->setVisible(hasCode);
            if (m_codeCaption) m_codeCaption->setVisible(hasCode);
            if (m_codePlaceholder) m_codePlaceholder->setVisible(!hasCode);
        }

        bool const pendingCleanup = m_flow->commentID() > 0;
        bool const busy = m_flow->busy() || m_loggingOut;
        bool const canCancelFlow = m_flow->busy() && !m_loggingOut && m_flow->stage() != LoginStage::Cleaning;
        bool const showCleanupActions = pendingCleanup && !busy;
        bool const showStandardActions = !showCleanupActions && !canCancelFlow;
        if (m_spinner) {
            m_spinner->setVisible(busy || m_refreshing);
        }
        setNativeButtonEnabled(m_automatic, !busy && !pendingCleanup, paimon::ui::Btn::Green);
        setNativeButtonEnabled(m_manual, !busy && !pendingCleanup, paimon::ui::Btn::Cyan);
        if (m_copy) {
            m_copy->setVisible(showStandardActions);
            setNativeButtonEnabled(m_copy, !m_flow->code().empty(), paimon::ui::Btn::Gray);
        }
        if (m_confirm) {
            m_confirm->setVisible(showStandardActions);
            setNativeButtonEnabled(m_confirm, m_flow->stage() == LoginStage::Waiting && !busy, paimon::ui::Btn::Green);
        }
        if (m_cleanup) {
            m_cleanup->setVisible(showCleanupActions);
            setNativeButtonEnabled(m_cleanup, !busy, paimon::ui::Btn::Cyan);
        }
        if (m_forget) {
            m_forget->setVisible(showCleanupActions);
            setNativeButtonEnabled(m_forget, !busy, paimon::ui::Btn::Gray);
        }
        if (m_cancelBtn) {
            m_cancelBtn->setVisible(canCancelFlow);
            setNativeButtonEnabled(m_cancelBtn, canCancelFlow, paimon::ui::Btn::Red);
        }
        setNativeButtonEnabled(m_refresh, !m_refreshing && !m_loggingOut, paimon::ui::Btn::Cyan);
        bool const canMod = roles.hasModAccess();
        if (m_modCenter) {
            m_modCenter->setVisible(canMod);
            setNativeButtonEnabled(m_modCenter, canMod && !m_loggingOut, paimon::ui::Btn::Green);
        }
        setNativeButtonEnabled(m_logout, hasCred && !m_loggingOut, paimon::ui::Btn::Red);

        if (!m_footerLayoutInit || m_lastFooterCanMod != canMod || m_lastFooterAuth != roles.authenticated) {
            m_footerLayoutInit = true;
            m_lastFooterCanMod = canMod;
            m_lastFooterAuth = roles.authenticated;
            if (m_footerLabel) {
                m_footerLabel->setString(roles.authenticated ? "Sesion activa" : "Sesion unificada v3");
            }
            layoutFooter(canMod);
        }
    }

    void update(float) override { refreshUI(); }

    void onClose(CCObject* sender) override {
        if (m_flow) m_flow->cancel();
        PaimonPopup::onClose(sender);
    }

public:
    static AccountSessionPopup* create() {
        auto* ret = new AccountSessionPopup();
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }
};

void showOnTop(FLAlertLayer* popup) {
    if (!popup) return;
    int top = 105;
    if (auto* scene = CCDirector::get()->getRunningScene()) {
        for (auto* child : CCArrayExt<CCNode*>(scene->getChildren())) {
            if (child) top = std::max(top, child->getZOrder() + 1);
        }
    }
    popup->m_ZOrder = top;
    popup->show();
    if (auto* parent = popup->getParent()) parent->reorderChild(popup, top);
}

} // namespace

void startOrComplete() {
    showPanel();
}

void clearVerifiedSession() {
    s_verifiedAccount = 0;
    s_verifiedUser.clear();
    s_verifiedCredential.clear();
    s_verifiedRoles = {};
    s_verifiedAt = {};
    Mod::get()->setSavedValue("is-verified-moderator", false);
    Mod::get()->setSavedValue("is-verified-admin", false);
    Mod::get()->setSavedValue("is-verified-vip", false);
}

void setVerifiedSession(std::string const& username, int accountID, SessionRoles const& roles) {
    clearVerifiedSession();
    if (!roles.authenticated || !matchesAccount(username, accountID)) return;
    auto const cred = activeCredential();
    if (cred.empty()) return;
    s_verifiedUser = username;
    s_verifiedAccount = accountID;
    s_verifiedCredential = cred;
    s_verifiedRoles = roles;
    s_verifiedRoles.authenticated = true;
    if (s_verifiedRoles.isAdmin) s_verifiedRoles.isModerator = true;
    if (s_verifiedRoles.isModerator) s_verifiedRoles.isVip = true;
    s_verifiedAt = std::chrono::steady_clock::now();
}

void setVerifiedSession(std::string const& username, int accountID, bool moderator, bool admin, bool vip) {
    SessionRoles roles;
    roles.authenticated = (moderator || admin || vip) && !activeCredential().empty();
    roles.isAdmin = admin;
    roles.isModerator = moderator || admin;
    roles.isVip = vip || roles.isModerator;
    roles.primaryRole = admin ? "admin" : roles.isModerator ? "moderator" : roles.isVip ? "vip" : "user";
    setVerifiedSession(username, accountID, roles);
}

void setVerifiedSession(std::string const& username, int accountID, bool moderator, bool admin) {
    setVerifiedSession(username, accountID, moderator, admin, false);
}

bool isAuthenticated() {
    auto const cred = activeCredential();
    return s_verifiedRoles.authenticated
        && matchesAccount(s_verifiedUser, s_verifiedAccount)
        && !s_verifiedCredential.empty()
        && s_verifiedCredential == cred
        && std::chrono::steady_clock::now() - s_verifiedAt < kSessionTTL;
}

bool isVerified(bool admin) {
    if (!isAuthenticated()) return false;
    return admin ? s_verifiedRoles.isAdmin : (s_verifiedRoles.isModerator || s_verifiedRoles.isAdmin);
}

bool isVerifiedVip() {
    return isAuthenticated() && s_verifiedRoles.isVip;
}

bool isVerifiedHelper() {
    return isAuthenticated() && s_verifiedRoles.isHelper;
}

bool isVerifiedIdea() {
    return isAuthenticated() && s_verifiedRoles.isIdea;
}

SessionRoles currentRoles() {
    if (!isAuthenticated()) return {};
    return s_verifiedRoles;
}

bool hasPermission(std::string_view permission) {
    return isAuthenticated() && s_verifiedRoles.hasPermission(permission);
}

std::string verifiedUsername() {
    return isVerified() ? s_verifiedUser : std::string();
}

int verifiedAccountID() {
    return isVerified() ? s_verifiedAccount : 0;
}

void refreshSession(std::function<void(SessionRoles const&)> callback) {
    auto identity = currentIdentity();
    if (identity.accountID <= 0 || identity.username.empty() || activeCredential().empty()) {
        clearVerifiedSession();
        if (callback) callback({});
        return;
    }
    HttpClient::get().fetchAuthSession([identity, callback = std::move(callback)](bool ok, std::string const& response) {
        queueInMainThread([identity, callback = std::move(callback), ok, response]() mutable {
            if (paimon::isRuntimeShuttingDown()) return;
            if (!isCurrentIdentity(identity)) {
                if (callback) callback({});
                return;
            }
            auto parsed = parseJsonPayload(response);
            if (!ok || !parsed || !(*parsed)["authenticated"].asBool().unwrapOr(false)) {
                auto errCode = parsed ? stringField(*parsed, "code") : std::string();
                if (errCode == "SESSION_REVOKED" || errCode == "SESSION_EXPIRED" ||
                    errCode == "INVALID_SESSION" || errCode == "SESSION_NOT_FOUND" ||
                    errCode == "BANNED" || errCode == "IDENTITY_MISMATCH") {
                    HttpClient::get().clearAllAuthTokens();
                } else {
                    // Transient network/5xx error: keep saved token and existing in-memory session intact
                    log::warn("[ModAuth] Session refresh transient failure: {}", response);
                }
                if (callback) callback(currentRoles());
                return;
            }
            auto const& json = *parsed;
            auto respId = responseIdentity(json);
            if (!UnifiedAuthFlow::sameIdentity(identity, respId)) {
                clearVerifiedSession();
                if (callback) callback({});
                return;
            }
            auto roles = parseRoles(json, true);
            setVerifiedSession(respId.username, respId.accountID, roles);
            Mod::get()->setSavedValue<bool>("is-verified-vip", isVerifiedVip());
            paimon::roles::UserRoles badgeRoles;
            badgeRoles.admin = roles.isAdmin;
            badgeRoles.mod = roles.isModerator || roles.isAdmin;
            badgeRoles.vip = roles.isVip || badgeRoles.mod;
            badgeRoles.helper = roles.isHelper;
            badgeRoles.idea = roles.isIdea;
            paimon::roles::RoleService::get().update(respId.username, badgeRoles);
            if (callback) callback(roles);
        });
    });
}

void logout(std::function<void(bool)> callback) {
    HttpClient::get().logoutAuthSession([callback = std::move(callback)](bool ok, std::string const&) {
        queueInMainThread([callback = std::move(callback), ok]() mutable {
            if (paimon::isRuntimeShuttingDown()) return;
            HttpClient::get().cleanTasks(false);
            HttpClient::get().cleanTasks(true);
            paimon::requestDeferredModSave();
            if (callback) callback(ok);
        });
    });
}

FLAlertLayer* createUnifiedPanel() {
    if (!paimon::modules::isEnabled("paimbnails.modauth.system")) {
        PaimonNotify::show("Activa la autenticacion en Modulos.", NotificationIcon::Warning);
        return nullptr;
    }
    auto identity = currentIdentity();
    if (identity.accountID <= 0 || identity.username.empty()) {
        PaimonNotify::show("Necesitas iniciar sesion en Geometry Dash.", NotificationIcon::Warning);
        return nullptr;
    }
    return AccountSessionPopup::create();
}

void showPanel() {
    if (auto* panel = createUnifiedPanel()) {
        showOnTop(panel);
    }
}

StartupAccountStatus startupAccountStatus() {
    return s_startupStatus;
}

std::string startupAccountMessage() {
    return s_startupMessage;
}

bool hasVerifiedVoteEligibility(std::string* outReason) {
    auto identity = currentIdentity();
    if (identity.accountID <= 0 || identity.username.empty() || !matchesAccount(identity.username, identity.accountID)) {
        if (outReason) *outReason = "Necesitas iniciar sesion en Geometry Dash para votar.";
        return false;
    }
    auto const token = HttpClient::get().getSessionToken();
    if (token.empty() || !UnifiedAuthFlow::validSessionToken(token, identity.accountID)) {
        if (outReason) *outReason = "Necesitas una cuenta verificada en Paimbnails para votar.";
        return false;
    }
    if (!isAuthenticated()) {
        if (outReason) *outReason = "Verificando tu sesion de Paimbnails con el servidor...";
        return false;
    }
    return true;
}

void verifyStartupAccount(bool notifyIfUnregistered, std::function<void(StartupAccountStatus)> callback) {
    auto identity = currentIdentity();
    auto finish = [callback = std::move(callback)](StartupAccountStatus status, std::string message, int acctId, bool shouldNotify) {
        s_startupStatus = status;
        s_startupMessage = std::move(message);
        if (shouldNotify && s_startupNotifiedAccountID != acctId) {
            s_startupNotifiedAccountID = acctId;
            PaimonNotify::show(s_startupMessage, NotificationIcon::Warning);
        }
        if (callback) callback(status);
    };

    if (identity.accountID <= 0 || identity.username.empty() || !matchesAccount(identity.username, identity.accountID)) {
        clearVerifiedSession();
        s_startupCheckedAccountID = 0;
        s_startupCheckedUsername.clear();
        finish(
            StartupAccountStatus::NoGDAccount,
            "Inicia sesion en Geometry Dash para verificar tu cuenta en Paimbnails.",
            0,
            notifyIfUnregistered
        );
        return;
    }

    bool const sameCheckedAccount = (s_startupCheckedAccountID == identity.accountID)
        && paimon::ban::sameAccountName(s_startupCheckedUsername, identity.username);

    auto const token = HttpClient::get().getSessionToken();
    if (token.empty() || !UnifiedAuthFlow::validSessionToken(token, identity.accountID)) {
        clearVerifiedSession();
        s_startupCheckedAccountID = identity.accountID;
        s_startupCheckedUsername = identity.username;
        finish(
            StartupAccountStatus::NotRegisteredInPaimbnails,
            "Cuenta no verificada en Paimbnails. Verifica en Mi Cuenta para votar y evitar spam.",
            identity.accountID,
            notifyIfUnregistered
        );
        return;
    }

    if (sameCheckedAccount && isAuthenticated()) {
        finish(StartupAccountStatus::Verified, "Cuenta GD y Paimbnails verificada.", identity.accountID, false);
        return;
    }

    if (sameCheckedAccount && s_startupStatus == StartupAccountStatus::Checking) {
        return;
    }

    s_startupStatus = StartupAccountStatus::Checking;
    s_startupMessage = "Verificando cuenta registrada en Paimbnails...";
    s_startupCheckedAccountID = identity.accountID;
    s_startupCheckedUsername = identity.username;

    refreshSession([identity, notifyIfUnregistered, callback = std::move(callback)](SessionRoles const& roles) {
        if (!isCurrentIdentity(identity)) {
            if (callback) callback(StartupAccountStatus::NoGDAccount);
            return;
        }
        if (roles.authenticated && isAuthenticated()) {
            s_startupStatus = StartupAccountStatus::Verified;
            s_startupMessage = fmt::format("Cuenta verificada: {} (ID {})", identity.username, identity.accountID);
            if (callback) callback(s_startupStatus);
            return;
        }

        // If refreshSession cleared an invalid/revoked token, active token is now empty.
        if (HttpClient::get().getSessionToken().empty()) {
            s_startupStatus = StartupAccountStatus::NotRegisteredInPaimbnails;
            s_startupMessage = "Tu cuenta no tiene una sesion registrada en Paimbnails. Inicia sesion en Mi Cuenta.";
            if (notifyIfUnregistered && s_startupNotifiedAccountID != identity.accountID) {
                s_startupNotifiedAccountID = identity.accountID;
                PaimonNotify::show(s_startupMessage, NotificationIcon::Warning);
            }
        } else {
            s_startupStatus = StartupAccountStatus::NetworkError;
            s_startupMessage = "No se pudo verificar la cuenta en Paimbnails ahora mismo.";
        }
        if (callback) callback(s_startupStatus);
    });
}

} // namespace paimon::modauth
