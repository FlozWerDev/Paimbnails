#pragma once

#include "../../../utils/Localization.hpp"

#include <algorithm>
#include <cctype>
#include <functional>
#include <memory>
#include <string>
#include <utility>

namespace paimon::twitch {

struct VerificationIdentity {
    int accountID = 0;
    std::string username;
};

enum class VerificationMode { Manual, Automatic };
enum class VerificationStage { Idle, Preparing, Publishing, Waiting, Checking, Cleaning, Finished };

struct VerificationChallenge {
    bool ok = false;
    VerificationIdentity identity;
    std::string code;
    std::string error;
    std::string challengeToken{};
};

struct VerificationCheck {
    bool ok = false;
    bool pending = false;
    VerificationIdentity identity;
    std::string token;
    std::string error;
};

struct VerificationActions {
    using UploadCallback = std::function<void(bool, int, std::string)>;
    using CheckCallback = std::function<void(VerificationCheck)>;
    std::function<bool()> isCurrentAccount;
    std::function<void(std::function<void(VerificationChallenge)>)> requestCode;
    std::function<void(std::string const&, UploadCallback)> publishComment;
    std::function<void(CheckCallback)> checkComment;
    std::function<void(std::string const&, CheckCallback)> checkCommentWithChallenge;
    std::function<void(int, std::function<void(bool, std::string)>)> deleteComment;
    std::function<void(std::string const&)> storeToken;
    std::function<void(int, std::string const&)> rememberComment;
    std::function<void()> reconnect;
    std::function<void(std::function<void()>)> schedule;
};

// all actions and callbacks run on the main thread. No GD credentials enter this state machine.
class RequestVerificationFlow : public std::enable_shared_from_this<RequestVerificationFlow> {
public:
    RequestVerificationFlow(VerificationIdentity identity, VerificationActions actions, int pendingComment = 0)
      : m_identity(std::move(identity)), m_actions(std::move(actions)), m_commentID(pendingComment) {
        if (pendingComment > 0) {
            m_status = paimon::loc::tx(
                "Quedo un comentario temporal. Puedes reintentar su borrado.",
                "A temporary comment was left behind. You can retry deleting it.");
        }
    }

    VerificationStage stage() const { return m_stage; }
    std::string const& status() const { return m_status; }
    std::string const& code() const { return m_code; }
    std::string const& challengeToken() const { return m_challengeToken; }
    bool verified() const { return m_verified; }
    int commentID() const { return m_commentID; }
    bool busy() const {
        return m_networkPending || m_stage == VerificationStage::Preparing || m_stage == VerificationStage::Publishing
            || m_stage == VerificationStage::Checking || m_stage == VerificationStage::Cleaning
            || (m_mode == VerificationMode::Automatic && m_stage == VerificationStage::Waiting);
    }

    static bool validCode(std::string const& code) {
        return code.size() == 10 && code.starts_with("PAI-")
            && std::all_of(code.begin() + 4, code.end(), [](unsigned char ch) {
                return (ch >= 'A' && ch <= 'Z') || (ch >= '2' && ch <= '9');
            });
    }

    static bool sameIdentity(VerificationIdentity const& lhs, VerificationIdentity const& rhs) {
        if (lhs.accountID <= 0 || lhs.accountID != rhs.accountID || lhs.username.size() != rhs.username.size()) return false;
        return std::equal(lhs.username.begin(), lhs.username.end(), rhs.username.begin(),
            [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); });
    }

    void start(VerificationMode mode) {
        if (busy() || m_commentID > 0) return;
        if (!m_actions.isCurrentAccount()) { fail(paimon::loc::tx("La cuenta de GD cambio. Abre otra vez la verificacion.", "The GD account changed. Reopen verification.")); return; }
        m_mode = mode;
        m_cancelled = false;
        m_verified = false;
        m_attempts = 0;
        ++m_generation;
        m_error.clear();
        m_code.clear();
        m_challengeToken.clear();
        m_stage = VerificationStage::Preparing;
        m_status = paimon::loc::tx("Generando codigo para tu cuenta...", "Generating code for your account...");
        m_networkPending = true;
        m_actions.requestCode([self = shared_from_this()](VerificationChallenge challenge) {
            self->m_networkPending = false;
            if (self->m_cancelled) { self->finish(); return; }
            if (!self->m_actions.isCurrentAccount()) { self->fail(paimon::loc::tx("La cuenta de GD cambio.", "The GD account changed.")); return; }
            if (!challenge.ok || !sameIdentity(self->m_identity, challenge.identity) || !validCode(challenge.code)
                || (self->m_actions.checkCommentWithChallenge && challenge.challengeToken.empty())) {
                self->fail(challenge.error.empty()
                    ? std::string(paimon::loc::tx("El servidor no devolvio un codigo valido para esta cuenta.", "The server did not return a valid code for this account."))
                    : challenge.error);
                return;
            }
            self->m_code = std::move(challenge.code);
            self->m_challengeToken = std::move(challenge.challengeToken);
            if (self->m_mode == VerificationMode::Manual) {
                self->m_stage = VerificationStage::Waiting;
                self->m_status = paimon::loc::tx("Copia el codigo, publicalo en tu perfil de GD y pulsa Comprobar.", "Copy the code, post it on your GD profile, and press Check.");
                return;
            }
            self->m_stage = VerificationStage::Publishing;
            self->m_status = paimon::loc::tx("Publicando el comentario temporal en tu perfil de GD...", "Posting temporary comment on your GD profile...");
            self->m_networkPending = true;
            self->m_actions.publishComment(self->m_code, [self](bool ok, int id, std::string error) {
                self->m_networkPending = false;
                if (!ok || id <= 0) {
                    self->fail(error.empty()
                        ? std::string(paimon::loc::tx("GD no confirmo la publicacion. Revisa tu perfil antes de reintentar.", "GD did not confirm the post. Check your profile before retrying."))
                        : error);
                    return;
                }
                self->m_commentID = id;
                self->m_actions.rememberComment(id, self->m_code);
                if (self->m_cancelled) { self->retryCleanup(); return; }
                self->m_stage = VerificationStage::Waiting;
                self->check();
            });
        });
    }

    void check() {
        if (m_stage != VerificationStage::Waiting || m_cancelled) return;
        if (!m_actions.isCurrentAccount()) { fail(paimon::loc::tx("La cuenta de GD cambio. No se guardo otra sesion.", "The GD account changed. No other session was saved.")); return; }
        if (m_actions.checkCommentWithChallenge && m_challengeToken.empty()) {
            fail(paimon::loc::tx("Falta el desafio de verificacion. Genera un codigo nuevo.", "Verification challenge missing. Generate a new code."));
            return;
        }
        m_stage = VerificationStage::Checking;
        m_status = paimon::loc::tx("El servidor esta comprobando el comentario publico...", "Server is checking the public comment...");
        ++m_attempts;
        m_networkPending = true;
        auto onResult = [self = shared_from_this()](VerificationCheck result) {
            self->m_networkPending = false;
            if (self->m_cancelled) { self->retryCleanup(); return; }
            if (!self->m_actions.isCurrentAccount()) { self->fail(paimon::loc::tx("La cuenta de GD cambio. No se guardo otra sesion.", "The GD account changed. No other session was saved.")); return; }
            if (result.ok) {
                if (!sameIdentity(self->m_identity, result.identity) || result.token.empty()) {
                    self->fail(paimon::loc::tx("La respuesta de verificacion no corresponde a tu cuenta.", "Verification response does not match your account.")); return;
                }
                self->m_actions.storeToken(result.token);
                self->m_verified = true;
                self->m_actions.reconnect();
                if (self->m_commentID > 0) self->retryCleanup();
                else self->finish();
                return;
            }
            if (result.pending) {
                self->m_stage = VerificationStage::Waiting;
                self->m_status = paimon::loc::tx("El comentario aun no aparece. Esperando a los servidores de GD...", "The comment is not visible yet. Waiting for GD servers...");
                if (self->m_mode == VerificationMode::Manual) return;
                if (self->m_attempts < 24) {
                    self->m_actions.schedule([self, generation = self->m_generation] {
                        if (!self->m_cancelled && self->m_generation == generation) self->check();
                    });
                    return;
                }
            }
            self->fail(result.error.empty()
                ? std::string(paimon::loc::tx("No se pudo verificar. Puedes probar el modo manual.", "Could not verify. You can try manual mode."))
                : result.error);
        };
        if (m_actions.checkCommentWithChallenge) {
            m_actions.checkCommentWithChallenge(m_challengeToken, std::move(onResult));
        } else {
            m_actions.checkComment(std::move(onResult));
        }
    }

    void retryCleanup() {
        if (m_cleanupBusy) return;
        if (m_commentID <= 0) { finish(); return; }
        if (!m_actions.isCurrentAccount()) {
            m_stage = VerificationStage::Finished;
            m_status = paimon::loc::tx("Vuelve a la cuenta original para borrar su comentario temporal.", "Switch back to the original account to delete its temporary comment.");
            return;
        }
        m_cleanupBusy = true;
        m_stage = VerificationStage::Cleaning;
        m_status = paimon::loc::tx("Borrando solo el comentario temporal de esta verificacion...", "Deleting only the temporary comment from this verification...");
        m_actions.deleteComment(m_commentID, [self = shared_from_this()](bool ok, std::string error) {
            self->m_cleanupBusy = false;
            if (ok) {
                self->m_commentID = 0;
                self->m_actions.rememberComment(0, {});
                self->finish();
            } else {
                self->m_stage = VerificationStage::Finished;
                self->m_status = std::string(self->m_verified ? paimon::loc::tx("Cuenta verificada. ", "Account verified. ") : "")
                    + (error.empty()
                        ? std::string(paimon::loc::tx("No se pudo borrar el comentario; reintenta o borralo desde tu perfil.", "Could not delete the comment; retry or delete it from your profile."))
                        : error);
            }
        });
    }

    void cancel() {
        m_cancelled = true;
        // an upload already in flight still needs its callback to learn the exact new comment ID.
        if (m_stage == VerificationStage::Publishing || m_cleanupBusy) return;
        if (m_commentID > 0) retryCleanup();
        else finish();
    }

    void acknowledgeManualCleanup() {
        if (busy()) return;
        m_commentID = 0;
        m_actions.rememberComment(0, {});
        finish();
    }

private:
    void fail(std::string error) {
        m_error = std::move(error);
        if (m_commentID > 0 && m_mode == VerificationMode::Automatic) retryCleanup();
        else finish();
    }
    void finish() {
        m_stage = VerificationStage::Finished;
        m_status = m_verified ? (m_mode == VerificationMode::Manual
                ? paimon::loc::tx("Cuenta verificada. Ya puedes borrar el codigo de tu perfil; la pagina se reconecta.", "Account verified. You can now delete the code from your profile; your page is reconnecting.")
                : paimon::loc::tx("Cuenta verificada. Tu pagina se reconecta automaticamente.", "Account verified. Your page is reconnecting automatically."))
            : m_cancelled ? paimon::loc::tx("Verificacion cancelada.", "Verification cancelled.")
            : m_error.empty() ? paimon::loc::tx("Comentario temporal eliminado.", "Temporary comment deleted.") : m_error;
    }

    VerificationIdentity m_identity;
    VerificationActions m_actions;
    VerificationMode m_mode = VerificationMode::Manual;
    VerificationStage m_stage = VerificationStage::Idle;
    std::string m_status = paimon::loc::tx("Elige verificacion automatica o manual.", "Choose automatic or manual verification.");
    std::string m_code;
    std::string m_challengeToken;
    std::string m_error;
    int m_commentID = 0;
    int m_attempts = 0;
    unsigned m_generation = 0;
    bool m_networkPending = false;
    bool m_verified = false;
    bool m_cancelled = false;
    bool m_cleanupBusy = false;
};

} // namespace paimon::twitch
