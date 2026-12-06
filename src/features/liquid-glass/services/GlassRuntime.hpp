#pragma once

#include "GlassQuality.hpp"
#include "GlassStyle.hpp"

#include <Geode/Geode.hpp>
#include <cstdint>
#include <optional>

namespace paimon::glass {

// panel: popup windows and UI containers. Button: ButtonSprites, BasedButtonSprites
// and GD UI sprite buttons. Well: recessed frames inside a glass popup or control
// (lists, nested insets, text inputs, slider grooves); draws without a framebuffer copy.
enum class GlassKind : std::uint8_t { Panel, Button, Well };
enum class GlassScope : std::uint8_t { Popups, Buttons, Always };

// current Liquid Glass settings for every plate, hook and the config popup.
// loaded once, refreshed by reload() when the popup saves.
class GlassRuntime {
public:
    static GlassRuntime& get();

    void reload();
    GlassSettings const& settings();
    GlassTier tier();
    GlassProfile const& profile();
    bool active() { return tier() != GlassTier::Off; }
    bool allows(GlassScope scope);
    // cached once per second: plates must not query saved values per frame.
    bool reducedMotion() const { return m_reducedMotion; }
    // Paimbnails' transparent list mode: list rows stay see-through, no glass row.
    bool transparentRows() const { return m_transparentRows; }
    void refreshMotion();
    // bumped by reload(); plates recompute cached style when it changes.
    std::uint64_t revision() const { return m_revision; }

    // the topmost popup, dropdown or dialog (identity only), or null when
    // the scene itself takes input. Refreshed once per frame by watchPopups;
    // only buttons under it react to the hovering cursor.
    void const* inputRoot() const { return m_inputRoot; }
    void setInputRoot(void const* root) { m_inputRoot = root; }
    // mobile: where the latest touch began, in world points, so a pressed
    // button blooms from the finger instead of its centre.
    void noteTouch(cocos2d::CCPoint const& point) { m_lastTouch = point; }
    std::optional<cocos2d::CCPoint> const& lastTouch() const { return m_lastTouch; }

private:
    GlassRuntime() = default;
    void ensureLoaded();

    bool m_loaded = false;
    bool m_reducedMotion = false;
    bool m_transparentRows = false;
    GlassSettings m_settings;
    GlassTier m_tier = GlassTier::Off;
    GlassProfile m_profile;
    std::uint64_t m_revision = 1;
    void const* m_inputRoot = nullptr;
    std::optional<cocos2d::CCPoint> m_lastTouch;
    geode::ListenerHandle m_resizeListener;
};

} // namespace paimon::glass
