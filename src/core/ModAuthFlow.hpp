#pragma once

#include "UnifiedAuthFlow.hpp"
#include <functional>
#include <string>
#include <string_view>

class FLAlertLayer;

namespace paimon::modauth {

using SessionRoles = paimon::auth::SessionRoles;

void startOrComplete();
void showPanel();
FLAlertLayer* createUnifiedPanel();

void clearVerifiedSession();
void setVerifiedSession(std::string const& username, int accountID, bool moderator, bool admin);
void setVerifiedSession(std::string const& username, int accountID, bool moderator, bool admin, bool vip);
void setVerifiedSession(std::string const& username, int accountID, SessionRoles const& roles);

// Volatile server-verified role & permission queries (never trust persisted disk flags).
bool isAuthenticated();
bool isVerified(bool admin = false);
bool isVerifiedDev();
bool canReviewCompatMods();
bool isVerifiedVip();
bool isVerifiedHelper();
bool isVerifiedIdea();
SessionRoles currentRoles();
bool hasPermission(std::string_view permission);

// Live refresh from GET /api/auth/session and server-side revocation via POST /api/auth/logout.
void refreshSession(std::function<void(SessionRoles const&)> callback = {});
void logout(std::function<void(bool)> callback = {});

enum class StartupAccountStatus {
    Unchecked,
    Checking,
    Verified,
    NoGDAccount,
    NotRegisteredInPaimbnails,
    NetworkError,
};

// Startup check: verifies GD account integrity and whether the player has an active
// registered Paimbnails session, helping prevent bot spam and spoofing/injection.
StartupAccountStatus startupAccountStatus();
std::string startupAccountMessage();
void verifyStartupAccount(bool notifyIfUnregistered = true, std::function<void(StartupAccountStatus)> callback = {});
bool hasVerifiedVoteEligibility(std::string* outReason = nullptr);

// Empty/zero unless the volatile moderator session is still verified. Callers
// must never use GD fields as moderation identity.
std::string verifiedUsername();
int verifiedAccountID();
std::string webLinkCode();

} // namespace paimon::modauth
