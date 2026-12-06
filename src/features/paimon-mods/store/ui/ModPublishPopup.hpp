#pragma once

#include "../../kernel/PaiAst.hpp"
#include "../../../../ui/PaimonPopup.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace paimon::mods {

// Publish form: metadata, category, tags, cover image and up to 3 screenshots.
class ModPublishPopup : public PaimonPopup {
public:
    static ModPublishPopup* create(PmodDocument doc, std::function<void()> onPublished = nullptr);
protected:
    bool init(PmodDocument doc, std::function<void()> onPublished);
private:
    struct ImageSlot {
        std::vector<uint8_t> bytes;  // encoded image ready to upload
        std::string mime = "image/webp";
        int width = 0;
        int height = 0;
        geode::Ref<cocos2d::CCTexture2D> preview;
    };

    PmodDocument m_doc;
    std::function<void()> m_onPublished;
    geode::TextInput* m_titleInput = nullptr;
    geode::TextInput* m_taglineInput = nullptr;
    geode::TextInput* m_descInput = nullptr;
    geode::TextInput* m_changelogInput = nullptr;
    geode::TextInput* m_tagsInput = nullptr;
    cocos2d::CCMenu* m_slotMenu = nullptr;
    cocos2d::CCMenu* m_chipMenu = nullptr;
    cocos2d::CCLabelBMFont* m_statusLabel = nullptr;
    std::array<ImageSlot, 4> m_images;
    std::string m_category = "visual";
    bool m_allowRemix = true;
    bool m_submitting = false;
    bool m_es = true;

    void rebuildSlots();
    void rebuildTagChips();
    void rebuildCategory();
    void pickImage(int slot);
    std::vector<std::string> currentTags() const;
    void onSubmit();
};

} // namespace paimon::mods
