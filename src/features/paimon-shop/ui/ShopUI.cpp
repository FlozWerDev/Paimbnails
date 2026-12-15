#include "ShopUI.hpp"
#include "../../../utils/Base64.hpp"
#include "../../../utils/ImageLoadHelper.hpp"

#include <unordered_map>

using namespace geode::prelude;

namespace paimon::shop {

namespace {
std::unordered_map<std::string, geode::Ref<CCTexture2D>>& previewTextureCache() {
    static auto* cache = new std::unordered_map<std::string, geode::Ref<CCTexture2D>>();
    return *cache;
}
}
void showShopError(std::string const& error) {
    FLAlertLayer::create("Paimon Shop", error, "OK")->show();
}

CCTexture2D* loadPreviewTexture(std::string const& encoded) {
    if (encoded.empty()) return nullptr;
    auto& cache = previewTextureCache();
    if (auto cacheIt = cache.find(encoded); cacheIt != cache.end() && cacheIt->second) {
        return cacheIt->second.data();
    }
    if (encoded.size() > (kMaxPreviewBytes + 2) / 3 * 4) return nullptr;
    std::vector<uint8_t> bytes;
    if (!paimon::base64Decode(encoded, bytes) || !validatePreview(bytes)) return nullptr;
    auto image = ImageLoadHelper::loadWithSTBFromMemory(bytes.data(), bytes.size(), false);
    if (!image.success || !image.texture) return nullptr;
    CCTexture2D* texture = image.texture;
    if (cache.size() >= 64) cache.clear();
    cache[encoded] = Ref<CCTexture2D>(texture);
    image.texture->release();
    return texture;
}

CCNode* makePreview(std::string const& encoded, CCSize size) {
    auto* holder = CCNode::create();
    holder->setContentSize(size);
    holder->addChild(paimon::ui::makeInset(size, 140, {10, 17, 30}));
    if (auto* texture = loadPreviewTexture(encoded)) {
        if (auto* sprite = CCSprite::createWithTexture(texture)) {
            auto content = sprite->getContentSize();
            sprite->setScale(std::min((size.width - 4.f) / content.width, (size.height - 4.f) / content.height));
            sprite->setPosition(size / 2.f);
            holder->addChild(sprite);
            return holder;
        }
    }
    auto* placeholder = paimon::ui::makeLabel(text("Vista previa PNG", "PNG preview"), size.width - 8.f, 0.3f, paimon::ui::palette::dim);
    placeholder->setPosition(size / 2.f);
    holder->addChild(placeholder);
    return holder;
}
} // namespace paimon::shop
