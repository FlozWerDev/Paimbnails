#pragma once
#include <atomic>
#include <string>
#include <unordered_map>
#include <vector>
#include <Geode/Geode.hpp>

class Localization {
public:
    enum class Language {
        SPANISH,
        ENGLISH
    };

    static Localization& get() {
        static Localization instance;
        return instance;
    }

    static std::vector<Language> getAvailableLanguages() {
        return {
            Language::SPANISH,
            Language::ENGLISH,
        };
    }

    static std::string languageToId(Language lang) {
        switch (lang) {
            case Language::SPANISH: return "spanish";
            case Language::ENGLISH: return "english";
        }
        return "english";
    }

    static Language languageFromId(std::string const& id) {
        if (id == "spanish") return Language::SPANISH;
        return Language::ENGLISH;
    }

    static std::string languageDisplayName(Language lang) {
        switch (lang) {
            case Language::SPANISH: return "Español";
            case Language::ENGLISH: return "English";
        }
        return "English";
    }

    void setLanguage(Language lang, bool persist = true) {
        m_currentLanguage.store(lang, std::memory_order_release);
        if (!persist) return;

        auto id = languageToId(lang);
        geode::Mod::get()->setSavedValue("language", id);
        geode::Mod::get()->setSettingValue<std::string>("language", id);
    }

    Language getLanguage() const {
        return m_currentLanguage.load(std::memory_order_acquire);
    }

    std::string getCurrentLanguageId() const {
        return languageToId(getLanguage());
    }

    std::string getCurrentLanguageDisplayName() const {
        return languageDisplayName(getLanguage());
    }

    std::string getString(std::string const& key) const {
        auto const& translations = translationsFor(getLanguage());
        auto it = translations.find(key);
        if (it != translations.end()) {
            return it->second;
        }
        auto enIt = m_english.find(key);
        if (enIt != m_english.end()) {
            return enIt->second;
        }
        return key; // fallback to key if not found
    }

    void loadFromSettings() {
        std::string langStr = geode::Mod::get()->getSavedValue<std::string>("language", "");
        if (langStr.empty()) {
            langStr = geode::Mod::get()->getSettingValue<std::string>("language");
        }
        if (langStr.empty()) {
            langStr = "english";
        }

        m_currentLanguage.store(languageFromId(langStr), std::memory_order_release);
    }

private:
    Localization() {
        loadFromSettings();
        initTranslations();
    }

    std::unordered_map<std::string, std::string> const& translationsFor(Language lang) const {
        switch (lang) {
            case Language::SPANISH: return m_spanish;
            case Language::ENGLISH: return m_english;
        }
        return m_english;
    }

    void initTranslations();

    std::atomic<Language> m_currentLanguage{Language::ENGLISH};
    std::unordered_map<std::string, std::string> m_spanish;
    std::unordered_map<std::string, std::string> m_english;
};

namespace paimon::loc {
inline bool isSpanish() {
    return Localization::get().getLanguage() == Localization::Language::SPANISH;
}

inline char const* tx(char const* es, char const* en) {
    return isSpanish() ? es : en;
}

inline std::string tx(std::string const& es, std::string const& en) {
    return isSpanish() ? es : en;
}

// localized string; `fallback` wins when the key itself comes back untranslated.
inline std::string tr(char const* key, char const* fallback = "") {
    auto value = Localization::get().getString(key);
    if (value == key && fallback && fallback[0] != '\0') return fallback;
    return value;
}
} // namespace paimon::loc

