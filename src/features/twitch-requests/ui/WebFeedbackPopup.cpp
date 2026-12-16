#include "WebFeedbackPopup.hpp"

#include "../../../core/RuntimeLifecycle.hpp"
#include "../../../ui/PaimonUI.hpp"
#include "../../../utils/Base64.hpp"
#include "../../../utils/GeodeTextInputSafe.hpp"
#include "../../../utils/ImageConverter.hpp"
#include "../../../utils/Localization.hpp"
#include "../../../utils/PaimonNotification.hpp"
#include "../../../utils/ThreadTracker.hpp"
#include "../../../utils/SafeNodeHandle.hpp"
#include "../../../utils/UnicodeLabel.hpp"

#include <Geode/binding/ButtonSprite.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <functional>

using namespace geode::prelude;
namespace ui = paimon::ui;

namespace paimon::twitch {

namespace {

using paimon::loc::tx;

constexpr ccColor4F kInk[] = {
    {1.f, .16f, .16f, 1.f}, {1.f, .86f, .15f, 1.f}, {.12f, .92f, 1.f, 1.f}
};
constexpr uint8_t kRgb[][3] = {
    {255, 41, 41}, {255, 219, 38}, {31, 235, 255}
};

char const* colorLabel(int index) {
    switch (index) {
        case 1: return tx("Color: Amarillo", "Color: Yellow");
        case 2: return tx("Color: Cian", "Color: Cyan");
        default: return tx("Color: Rojo", "Color: Red");
    }
}

int childTouchPrio() {
    return CCDirector::get()->getTouchDispatcher()->getTargetPrio() - 2;
}

void writeDisk(std::vector<uint8_t>& rgba, int w, int h, int x, int y,
    int radius, int color) {
    for (int dy = -radius; dy <= radius; ++dy) {
        int py = y + dy;
        if (py < 0 || py >= h) continue;
        for (int dx = -radius; dx <= radius; ++dx) {
            int px = x + dx;
            if (px < 0 || px >= w || dx * dx + dy * dy > radius * radius) continue;
            size_t at = (static_cast<size_t>(py) * w + px) * 4;
            rgba[at] = kRgb[color][0];
            rgba[at + 1] = kRgb[color][1];
            rgba[at + 2] = kRgb[color][2];
            rgba[at + 3] = 255;
        }
    }
}

void writeLine(std::vector<uint8_t>& rgba, int w, int h,
    CCPoint a, CCPoint b, int color) {
    float x0 = a.x * (w - 1), y0 = (1.f - a.y) * (h - 1);
    float x1 = b.x * (w - 1), y1 = (1.f - b.y) * (h - 1);
    int steps = std::max(1, static_cast<int>(std::ceil(std::hypot(x1 - x0, y1 - y0))));
    int radius = std::max(2, w / 250);
    for (int i = 0; i <= steps; ++i) {
        float t = static_cast<float>(i) / steps;
        writeDisk(rgba, w, h,
            static_cast<int>(std::round(x0 + (x1 - x0) * t)),
            static_cast<int>(std::round(y0 + (y1 - y0) * t)), radius, color);
    }
}

} // namespace

WebFeedbackPopup* WebFeedbackPopup::create(LevelRequest request,
    CCTexture2D* texture, std::shared_ptr<uint8_t> rgba, int width, int height) {
    auto* popup = new WebFeedbackPopup();
    if (popup->init(std::move(request), texture, std::move(rgba), width, height)) {
        popup->autorelease();
        return popup;
    }
    delete popup;
    return nullptr;
}

WebFeedbackPopup::~WebFeedbackPopup() {
    ui::detachGeodeTextInputsRecursive(this);
}

bool WebFeedbackPopup::init(LevelRequest request, CCTexture2D* texture,
    std::shared_ptr<uint8_t> rgba, int width, int height) {
    if (!texture || !rgba || width <= 0 || height <= 0 || !PaimonPopup::init(510.f, 315.f)) {
        return false;
    }
    m_request = std::move(request);
    m_rgba = std::move(rgba);
    m_width = width;
    m_height = height;
    setTitle(tx("Feedback del nivel", "Level Feedback"));
    addCorners();
    addInfoButton(tx("Feedback del nivel", "Level Feedback"),
        tx("Marca la captura y manda tu veredicto a quien lo pidio desde la web.\n\n"
        "<cy>Pluma</c> y <cj>Circulo</c> dibujan sobre la imagen; <co>Color</c> cambia de "
        "tinta y <cy>Deshacer</c> quita la ultima marca.\n\n"
        "<cj>Feedback</c> solo guarda nota y porcentaje; <cg>Aceptar</c> y <cr>Rechazar</c> "
        "cierran el pedido. El rechazo necesita un motivo.",
        "Mark up the screenshot and send your verdict to the web requester.\n\n"
        "<cy>Pen</c> and <cj>Circle</c> draw on the image; <co>Color</c> switches ink, "
        "and <cy>Undo</c> removes the last mark.\n\n"
        "<cj>Feedback</c> only saves note and percentage; <cg>Accept</c> and <cr>Reject</c> "
        "close the request. Rejecting requires a reason."));

    if (auto* frame = ui::makeInset({302.f, 174.f}, 125)) {
        frame->setPosition({12.f, 92.f});
        m_mainLayer->addChild(frame, 1);
    }

    float const drawW = std::min(294.f, 166.f * width / height);
    float const drawH = drawW * height / width;
    m_image = CCNode::create();
    m_image->setContentSize({drawW, drawH});
    m_image->setPosition({16.f + (294.f - drawW) / 2.f, 96.f + (166.f - drawH) / 2.f});
    m_mainLayer->addChild(m_image, 2);

    auto* preview = CCSprite::createWithTexture(texture);
    if (!preview) return false;
    preview->setAnchorPoint({0.f, 0.f});
    preview->setScaleX(drawW / std::max(preview->getContentSize().width, 1.f));
    preview->setScaleY(drawH / std::max(preview->getContentSize().height, 1.f));
    m_image->addChild(preview);

    m_marksNode = CCDrawNode::create();
    m_image->addChild(m_marksNode, 2);

    if (auto* fields = ui::makeInset({182.f, 174.f}, 125)) {
        fields->setPosition({320.f, 92.f});
        m_mainLayer->addChild(fields, 1);
    }

    m_menu = ui::makeZeroMenu("web-feedback-menu");
    m_menu->setTouchPriority(childTouchPrio());
    m_mainLayer->addChild(m_menu, 5);

    std::vector<CCMenuItem*> drawTools;
    m_penBtn = ui::makeButton(tx("Pluma", "Pen"), [this] { m_tool = Tool::Pen; refreshToolUI(); },
        ui::Btn::Green, 62.f, 0.52f);
    m_circleBtn = ui::makeButton(tx("Circulo", "Circle"), [this] { m_tool = Tool::Circle; refreshToolUI(); },
        ui::Btn::Gray, 64.f, 0.52f);
    m_colorBtn = ui::makeButton(colorLabel(m_color), [this] {
        m_color = (m_color + 1) % 3;
        refreshToolUI();
    }, ui::Btn::Cyan, 92.f, 0.48f);
    auto* undoBtn = ui::makeButton(tx("Deshacer", "Undo"), [this] {
        if (!m_marks.empty()) m_marks.pop_back();
        redraw();
    }, ui::Btn::Gray, 70.f, 0.48f);

    for (auto* b : {m_penBtn, m_circleBtn, m_colorBtn, undoBtn}) {
        if (b) {
            m_menu->addChild(b);
            drawTools.push_back(b);
        }
    }
    ui::layoutButtonRow(drawTools, 12.f, 314.f, 70.f, 4.f, ui::RowAlign::Center);

    std::vector<CCMenuItem*> quickChips;
    for (char const* chip : {"GG", tx("Buen deco", "Good deco"), tx("Divertido", "Fun")}) {
        if (auto* b = ui::makeButton(chip, [this, chip] { appendChip(chip); },
                ui::Btn::Pink, 0.f, 0.46f)) {
            m_menu->addChild(b);
            quickChips.push_back(b);
        }
    }
    ui::layoutButtonRow(quickChips, 320.f, 502.f, 70.f, 4.f, ui::RowAlign::Center);

    auto addLabel = [this](char const* text, float y) {
        auto* label = ui::makeLabel(text, 166.f, 0.34f);
        label->setAnchorPoint({0.f, 0.5f});
        label->setPosition({328.f, y});
        m_mainLayer->addChild(label, 3);
    };

    addLabel("Feedback", 254.f);
    m_note = TextInput::create(166.f, tx("Comentario...", "Comment..."), "chatFont.fnt");
    if (!m_note) return false;
    ui::enableUnicodeTextInput(m_note, CommonFilter::Text);
    m_note->setMaxCharCount(255);
    m_note->setPosition({411.f, 232.f});
    m_mainLayer->addChild(m_note, 3);

    addLabel(tx("Motivo (para rechazar)", "Reason (to reject)"), 204.f);
    m_reason = TextInput::create(166.f, tx("Opcional", "Optional"), "chatFont.fnt");
    if (!m_reason) return false;
    ui::enableUnicodeTextInput(m_reason, CommonFilter::Text);
    m_reason->setMaxCharCount(120);
    m_reason->setPosition({411.f, 182.f});
    m_mainLayer->addChild(m_reason, 3);

    addLabel(tx("Porcentaje", "Percentage"), 154.f);
    m_percent = TextInput::create(166.f, "0-100", "chatFont.fnt");
    if (!m_percent) return false;
    m_percent->setFilter("0123456789");
    m_percent->setMaxCharCount(3);
    m_percent->setString(std::to_string(m_request.percent));
    m_percent->setPosition({411.f, 132.f});
    m_mainLayer->addChild(m_percent, 3);

    std::vector<CCMenuItem*> verdicts;
    auto* fbBtn = ui::makeButton("Feedback", [this] { send("feedback"); }, ui::Btn::Cyan, 140.f, 0.68f);
    auto* accBtn = ui::makeButton(tx("Aceptar", "Accept"), [this] { send("accepted"); }, ui::Btn::Green, 140.f, 0.68f);
    auto* rejBtn = ui::makeButton(tx("Rechazar", "Reject"), [this] { send("rejected"); }, ui::Btn::Red, 140.f, 0.68f);
    for (auto* b : {fbBtn, accBtn, rejBtn}) {
        if (b) {
            m_menu->addChild(b);
            verdicts.push_back(b);
        }
    }
    ui::layoutButtonRow(verdicts, 16.f, 494.f, 30.f, 12.f, ui::RowAlign::Center);

    refreshToolUI();
    return true;
}

void WebFeedbackPopup::refreshToolUI() {
    ui::setButtonSkin(m_penBtn, m_tool == Tool::Pen ? ui::Btn::Green : ui::Btn::Gray);
    ui::setButtonSkin(m_circleBtn, m_tool == Tool::Circle ? ui::Btn::Green : ui::Btn::Gray);
    if (m_colorBtn) {
        if (auto* sprite = typeinfo_cast<ButtonSprite*>(m_colorBtn->getNormalImage())) {
            sprite->setString(colorLabel(m_color));
        }
        constexpr ui::Btn colorSkins[] = {ui::Btn::Red, ui::Btn::Cyan, ui::Btn::Blue};
        ui::setButtonSkin(m_colorBtn, colorSkins[m_color]);
    }
}

void WebFeedbackPopup::setSending(bool sending) {
    m_sending = sending;
    if (m_menu) m_menu->setEnabled(!sending);
    if (m_note) m_note->setEnabled(!sending);
    if (m_reason) m_reason->setEnabled(!sending);
    if (m_percent) m_percent->setEnabled(!sending);
}

void WebFeedbackPopup::appendChip(char const* text) {
    if (!m_note || !text) return;
    std::string current(m_note->getString());
    if (!current.empty() && current.back() != ' ') current += ' ';
    current += text;
    m_note->setString(current);
}

bool WebFeedbackPopup::pointOnImage(CCPoint world, CCPoint& normalized) const {
    if (!m_image) return false;
    auto point = m_image->convertToNodeSpace(world);
    auto size = m_image->getContentSize();
    if (point.x < 0 || point.y < 0 || point.x > size.width || point.y > size.height) return false;
    normalized = ccp(point.x / size.width, point.y / size.height);
    return true;
}

bool WebFeedbackPopup::ccTouchBegan(CCTouch* touch, CCEvent* event) {
    if (!PaimonPopup::ccTouchBegan(touch, event)) return false;
    CCPoint point;
    if (!m_sending && pointOnImage(touch->getLocation(), point)) {
        m_marks.push_back({m_tool, m_color, {point, point}});
        m_drawing = true;
        redraw();
    }
    return true;
}

void WebFeedbackPopup::ccTouchMoved(CCTouch* touch, CCEvent* event) {
    if (!m_drawing || m_marks.empty()) {
        PaimonPopup::ccTouchMoved(touch, event);
        return;
    }
    auto local = m_image->convertToNodeSpace(touch->getLocation());
    auto size = m_image->getContentSize();
    CCPoint point{std::clamp(local.x / size.width, 0.f, 1.f),
        std::clamp(local.y / size.height, 0.f, 1.f)};
    auto& mark = m_marks.back();
    if (mark.tool == Tool::Circle) mark.points.back() = point;
    else mark.points.push_back(point);
    redraw();
}

void WebFeedbackPopup::ccTouchEnded(CCTouch* touch, CCEvent* event) {
    m_drawing = false;
    PaimonPopup::ccTouchEnded(touch, event);
}

void WebFeedbackPopup::ccTouchCancelled(CCTouch* touch, CCEvent* event) {
    m_drawing = false;
    PaimonPopup::ccTouchCancelled(touch, event);
}

void WebFeedbackPopup::redraw() {
    if (!m_marksNode || !m_image) return;
    m_marksNode->clear();
    auto size = m_image->getContentSize();
    for (auto const& mark : m_marks) {
        auto toView = [size](CCPoint p) { return ccp(p.x * size.width, p.y * size.height); };
        if (mark.tool == Tool::Pen) {
            for (size_t i = 1; i < mark.points.size(); ++i)
                m_marksNode->drawSegment(toView(mark.points[i - 1]), toView(mark.points[i]), 1.4f, kInk[mark.color]);
        } else if (mark.points.size() >= 2) {
            auto a = mark.points.front(), b = mark.points.back();
            CCPoint center{(a.x + b.x) * .5f, (a.y + b.y) * .5f};
            float rx = std::abs(a.x - b.x) * .5f, ry = std::abs(a.y - b.y) * .5f;
            for (int i = 0; i < 72; ++i) {
                float t0 = static_cast<float>(i) * 2.f * 3.14159265f / 72.f;
                float t1 = static_cast<float>(i + 1) * 2.f * 3.14159265f / 72.f;
                m_marksNode->drawSegment(toView({center.x + rx * std::cos(t0), center.y + ry * std::sin(t0)}),
                    toView({center.x + rx * std::cos(t1), center.y + ry * std::sin(t1)}), 1.4f, kInk[mark.color]);
            }
        }
    }
}

void WebFeedbackPopup::send(std::string decision) {
    if (m_sending) return;
    std::string note = m_note ? std::string(m_note->getString()) : std::string{};
    std::string reason = m_reason ? std::string(m_reason->getString()) : std::string{};
    if (decision == "rejected" && reason.empty()) {
        PaimonNotify::show(tx("Escribe el motivo del rechazo", "Enter a reason for rejecting"), NotificationIcon::Warning);
        return;
    }
    int percent = 0;
    std::string value = m_percent ? std::string(m_percent->getString()) : std::string{};
    if (!value.empty()) {
        auto [ptr, error] = std::from_chars(value.data(), value.data() + value.size(), percent);
        if (error != std::errc{} || ptr != value.data() + value.size() || percent > 100) {
            PaimonNotify::show(tx("El porcentaje debe estar entre 0 y 100", "Percentage must be between 0 and 100"), NotificationIcon::Warning);
            return;
        }
    }
    setSending(true);
    PaimonNotify::show(tx("Preparando feedback...", "Preparing feedback..."), NotificationIcon::Info);
    auto marks = m_marks;
    auto rgba = m_rgba;
    int srcW = m_width, srcH = m_height;
    LevelRequest request = m_request;
    paimon::SafeNodeHandle<WebFeedbackPopup> weak(this);
    paimon::ThreadTracker::get().spawn([marks = std::move(marks), rgba, srcW, srcH,
        request, decision = std::move(decision), percent, note = std::move(note),
        reason = std::move(reason), weak]() mutable {
        geode::utils::thread::setName("PaimonWebFeedback");
        float scale = std::min(1.f, std::sqrt(220000.f / (static_cast<float>(srcW) * srcH)));
        int w = std::max(1, static_cast<int>(srcW * scale));
        int h = std::max(1, static_cast<int>(srcH * scale));
        std::vector<uint8_t> pixels(static_cast<size_t>(w) * h * 4);
        for (int y = 0; y < h; ++y) {
            int srcY = std::min(srcH - 1, y * srcH / h);
            for (int x = 0; x < w; ++x) {
                int srcX = std::min(srcW - 1, x * srcW / w);
                size_t src = (static_cast<size_t>(srcY) * srcW + srcX) * 4;
                size_t dst = (static_cast<size_t>(y) * w + x) * 4;
                std::copy_n(rgba.get() + src, 4, pixels.data() + dst);
            }
        }
        for (auto const& mark : marks) {
            if (mark.points.size() < 2) continue;
            if (mark.tool == Tool::Pen) {
                for (size_t i = 1; i < mark.points.size(); ++i)
                    writeLine(pixels, w, h, mark.points[i - 1], mark.points[i], mark.color);
            } else {
                auto a = mark.points.front(), b = mark.points.back();
                CCPoint center{(a.x + b.x) * .5f, (a.y + b.y) * .5f};
                float rx = std::abs(a.x - b.x) * .5f, ry = std::abs(a.y - b.y) * .5f;
                CCPoint previous{center.x + rx, center.y};
                for (int i = 1; i <= 72; ++i) {
                    float t = static_cast<float>(i) * 2.f * 3.14159265f / 72.f;
                    CCPoint next{center.x + rx * std::cos(t), center.y + ry * std::sin(t)};
                    writeLine(pixels, w, h, previous, next, mark.color);
                    previous = next;
                }
            }
        }
        std::vector<uint8_t> png;
        bool encoded = ImageConverter::rgbaToPngBuffer(pixels.data(), w, h, png)
            && png.size() <= 1048576;
        std::string image = encoded ? paimon::base64Encode(png) : "";
        Loader::get()->queueInMainThread([weak, request, decision = std::move(decision), percent,
            note = std::move(note), reason = std::move(reason), image = std::move(image), encoded]() mutable {
            if (paimon::isRuntimeShuttingDown()) return;
            auto popup = weak.lock();
            if (!popup || !popup->getParent()) return;
            if (!encoded) {
                popup->setSending(false);
                PaimonNotify::show(tx("No se pudo preparar la captura", "Could not prepare screenshot"), NotificationIcon::Error);
                return;
            }
            bool started = TwitchRequestManager::get().sendWebFeedback(request, decision, percent,
                std::move(note), std::move(reason), std::move(image),
                [weak, request, decision, percent](bool success, std::string error) {
                    auto popup = weak.lock();
                    if (popup && !popup->getParent()) popup = nullptr;
                    if (!success) {
                        if (popup) popup->setSending(false);
                        PaimonNotify::show(error.c_str(), NotificationIcon::Error);
                        return;
                    }
                    auto& manager = TwitchRequestManager::get();
                    if (auto idx = manager.indexForEntry(request.entryID)) {
                        if (decision == "feedback") manager.setPercent(*idx, percent);
                        else manager.markPlayed(*idx, percent);
                    }
                    PaimonNotify::show(tx("Feedback enviado", "Feedback sent"), NotificationIcon::Success);
                    if (popup) popup->onClose(nullptr);
                });
            if (!started) {
                popup->setSending(false);
                PaimonNotify::show(tx("Conecta tu pagina de requests", "Connect your requests page"), NotificationIcon::Error);
            }
        });
    });
}

} // namespace paimon::twitch
