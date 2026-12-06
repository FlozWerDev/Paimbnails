#include "EmoteButton.hpp"
#include "EmotePickerPopup.hpp"
#include "../services/EmoteService.hpp"
#include "../services/EmoteCache.hpp"
#include "../../../utils/SpriteHelper.hpp"
#include "../../../utils/AnimatedGIFSprite.hpp"
#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../core/modules/ModuleRegistry.hpp"
#include <Geode/ui/BasedButtonSprite.hpp>

using namespace geode::prelude;
using namespace cocos2d;
using namespace paimon::emotes;

EmoteButton* EmoteButton::create(EmoteInputContext context) {
    auto ret = new EmoteButton();
    if (ret && ret->init(std::move(context))) {
        ret->autorelease();
        return ret;
    }
    CC_SAFE_DELETE(ret);
    return nullptr;
}

bool EmoteButton::init(EmoteInputContext context) {
    auto fallback = CCLabelBMFont::create(":)", "chatFont.fnt");
    fallback->setScale(0.55f);

    auto circle = CircleButtonSprite::create(
        fallback,
        CircleBaseColor::DarkPurple,
        CircleBaseSize::Medium
    );
    if (!circle) return false;

    if (!CCMenuItemSpriteExtra::init(circle, nullptr, this, menu_selector(EmoteButton::onToggle))) {
        return false;
    }

    m_context = std::move(context);
    this->setID("paimon-emote-btn"_spr);

    // most callers add the button without checking for null, so when the module
    // is off keep the node alive but hidden and unclickable.
    if (!paimon::modules::isEnabled("paimbnails.emotes.social")) {
        this->setVisible(false);
        this->setEnabled(false);
        return true;
    }

    loadRandomEmote();

    return true;
}

void EmoteButton::loadRandomEmote() {
    if (!EmoteService::get().isLoaded()) return;

    auto randomEmote = EmoteService::get().getRandomEmote();
    if (!randomEmote) return;

    auto emoteCopy = *randomEmote;
    Ref<EmoteButton> self = this;
    EmoteCache::get().loadEmote(emoteCopy,
        [self](CCTexture2D* tex, bool isGif, std::vector<uint8_t> const& gifData) {
            geode::Ref<CCTexture2D> texRef = tex;
            Loader::get()->queueInMainThread([self, texRef, isGif, gifData]() {
                if (paimon::isRuntimeShuttingDown()) return;
                if (!self || !self->getParent()) return;

                auto circle = typeinfo_cast<CircleButtonSprite*>(self->getNormalImage());
                if (!circle) return;

                CCNode* sprite = nullptr;
                if (isGif && !gifData.empty()) {
                    sprite = AnimatedGIFSprite::create(gifData.data(), gifData.size());
                } else if (auto* rawTex = texRef.data()) {
                    sprite = CCSprite::createWithTexture(rawTex);
                }

                if (sprite) {
                    if (auto oldTop = circle->getTopNode()) {
                        oldTop->removeFromParent();
                    }

                    auto maxSize = circle->getMaxTopSize();
                    auto sz = sprite->getContentSize();
                    if (sz.width > 0.f && sz.height > 0.f) {
                        float scale = std::min(
                            maxSize.width / sz.width,
                            maxSize.height / sz.height
                        );
                        sprite->setScale(scale);
                    }
                    sprite->setPosition(circle->getContentSize() / 2.f);
                    circle->addChild(sprite, 10);
                }
            });
        });
}

void EmoteButton::onToggle(CCObject*) {
    if (m_activePicker && m_activePicker->getParent()) {
        m_activePicker->closeAnimated();
        m_activePicker = nullptr;
        return;
    }
    m_activePicker = nullptr;

    auto picker = EmotePickerPopup::create(
        m_context.getText,
        m_context.setText,
        m_context.charLimit,
        m_context.pickerSize
    );

    if (picker) {
        picker->show();
        if (m_context.centerPicker) {
            picker->positionCentered();
        } else {
            picker->positionNearBottom(this, 0.f);
        }
        m_activePicker = picker;
    }
}
