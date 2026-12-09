#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace paimon::levelinfo_scroll {

inline constexpr int kActivationThreshold = 5;
inline constexpr int kVisibleSlots = 3;
inline constexpr float kScrollSmoothSpeed = 16.f;
inline constexpr float kArrowShowSpeed = 12.f;
inline constexpr float kArrowHideSpeed = 14.f;
inline constexpr float kFadeOutsideSlots = 0.65f;
inline constexpr float kWheelTriggerThreshold = 0.45f;
inline constexpr float kWheelIdleResetSec = 0.25f;
inline constexpr float kBoundaryBounceMax = 0.16f;
inline constexpr float kArrowSlideDistance = 7.f;

struct SlotVisualState {
    float yOffset = 0.f;
    float scaleFactor = 1.f;
    uint8_t opacity = 255;
    bool visible = true;
    bool interactive = true;
};

struct ArrowVisualState {
    float visibility = 0.f;
    float scaleFactor = 0.35f;
    float slideY = 0.f;
    uint8_t opacity = 0;
    bool visible = false;
    bool enabled = false;
};

struct ScrollControllerState {
    int itemCount = 0;
    int targetIndex = 0;
    float currentOffset = 0.f;
    float boundaryBounce = 0.f;
    float wheelAccum = 0.f;
    int lastWheelSign = 0;
    float wheelIdleTimer = 0.f;
    float upVisibility = 0.f;
    float downVisibility = 0.f;
    float upKick = 0.f;
    float downKick = 0.f;
    bool initialized = false;

    bool isActive() const {
        return itemCount > kActivationThreshold;
    }

    int maxIndex() const {
        return isActive() ? (itemCount - kVisibleSlots) : 0;
    }

    bool canScrollUp() const {
        return isActive() && targetIndex > 0;
    }

    bool canScrollDown() const {
        return isActive() && targetIndex < maxIndex();
    }

    void setItemCount(int count) {
        count = std::max(0, count);
        bool const wasActive = isActive();
        itemCount = count;

        if (!isActive()) {
            targetIndex = 0;
            currentOffset = 0.f;
            boundaryBounce = 0.f;
            wheelAccum = 0.f;
            lastWheelSign = 0;
            wheelIdleTimer = 0.f;
            upVisibility = 0.f;
            downVisibility = 0.f;
            upKick = 0.f;
            downKick = 0.f;
            initialized = false;
            return;
        }

        int const maxIdx = maxIndex();
        targetIndex = std::clamp(targetIndex, 0, maxIdx);
        currentOffset = std::clamp(currentOffset, 0.f, static_cast<float>(maxIdx));

        if (!wasActive || !initialized) {
            currentOffset = static_cast<float>(targetIndex);
            upVisibility = canScrollUp() ? 1.f : 0.f;
            downVisibility = canScrollDown() ? 1.f : 0.f;
            initialized = true;
        }
    }

    bool stepBy(int delta) {
        if (!isActive() || delta == 0) return false;
        int const next = std::clamp(targetIndex + delta, 0, maxIndex());
        if (next == targetIndex) {
            boundaryBounce = (delta < 0) ? -kBoundaryBounceMax : +kBoundaryBounceMax;
            return false;
        }
        targetIndex = next;
        boundaryBounce = 0.f;
        if (delta < 0) {
            upKick = 1.f;
        } else {
            downKick = 1.f;
        }
        return true;
    }

    int consumeWheelSteps(float filteredSteps) {
        if (!isActive() || !std::isfinite(filteredSteps) || std::fabs(filteredSteps) < 1e-5f) {
            return 0;
        }

        int const stepSign = filteredSteps > 0.f ? 1 : -1;
        wheelIdleTimer = 0.f;
        if (lastWheelSign != 0 && stepSign != lastWheelSign) {
            wheelAccum = 0.f;
        }
        lastWheelSign = stepSign;
        wheelAccum += filteredSteps;

        int movedTotal = 0;
        while (wheelAccum >= kWheelTriggerThreshold) {
            wheelAccum -= 1.f;
            if (stepBy(+1)) {
                ++movedTotal;
            } else {
                wheelAccum = 0.f;
                break;
            }
        }
        while (wheelAccum <= -kWheelTriggerThreshold) {
            wheelAccum += 1.f;
            if (stepBy(-1)) {
                --movedTotal;
            } else {
                wheelAccum = 0.f;
                break;
            }
        }
        return movedTotal;
    }

    void tick(float dt, bool reducedMotion) {
        dt = std::isfinite(dt) ? std::clamp(dt, 0.f, 0.05f) : 0.f;

        if (wheelAccum != 0.f || lastWheelSign != 0) {
            wheelIdleTimer += dt;
            if (wheelIdleTimer >= kWheelIdleResetSec) {
                wheelAccum = 0.f;
                lastWheelSign = 0;
                wheelIdleTimer = 0.f;
            }
        }

        if (!isActive()) return;

        float const upTarget = canScrollUp() ? 1.f : 0.f;
        float const downTarget = canScrollDown() ? 1.f : 0.f;

        if (reducedMotion) {
            currentOffset = static_cast<float>(targetIndex);
            boundaryBounce = 0.f;
            upKick = 0.f;
            downKick = 0.f;
            upVisibility = upTarget;
            downVisibility = downTarget;
            return;
        }

        float const targetOffset = static_cast<float>(targetIndex);
        float const diff = targetOffset - currentOffset;
        if (std::fabs(diff) < 0.002f) {
            currentOffset = targetOffset;
        } else {
            float const alpha = 1.f - std::exp(-kScrollSmoothSpeed * dt);
            currentOffset += diff * alpha;
            if (std::fabs(targetOffset - currentOffset) < 0.002f) {
                currentOffset = targetOffset;
            }
        }

        auto decayZero = [dt](float& val) {
            if (val == 0.f) return;
            val *= std::exp(-16.f * dt);
            if (std::fabs(val) < 0.002f) val = 0.f;
        };
        decayZero(boundaryBounce);
        decayZero(upKick);
        decayZero(downKick);

        auto advanceVis = [dt](float& vis, float target) {
            float const diffVis = target - vis;
            if (std::fabs(diffVis) < 0.004f) {
                vis = target;
                return;
            }
            float const speed = (diffVis > 0.f) ? kArrowShowSpeed : kArrowHideSpeed;
            float const alpha = 1.f - std::exp(-speed * dt);
            vis = std::clamp(vis + diffVis * alpha, 0.f, 1.f);
            if (std::fabs(target - vis) < 0.004f) {
                vis = target;
            }
        };
        advanceVis(upVisibility, upTarget);
        advanceVis(downVisibility, downTarget);
    }

    SlotVisualState computeSlot(int index, float slotStep) const {
        SlotVisualState outState;
        float const effectiveOffset = currentOffset + boundaryBounce;
        float const rel = static_cast<float>(index) - effectiveOffset;

        if (rel >= 0.f && rel <= 2.f) {
            outState.yOffset = (1.f - rel) * slotStep;
            outState.scaleFactor = 1.f;
            outState.opacity = 255;
            outState.visible = true;
            outState.interactive = true;
            return outState;
        }

        bool const above = rel < 0.f;
        float const out = above ? -rel : (rel - 2.f);
        if (out >= kFadeOutsideSlots) {
            outState.yOffset = (above ? 1.f : -1.f) * (slotStep + kFadeOutsideSlots * slotStep * 0.55f);
            outState.scaleFactor = 0.58f;
            outState.opacity = 0;
            outState.visible = false;
            outState.interactive = false;
            return outState;
        }

        float const t = out / kFadeOutsideSlots;
        float const smooth = t * t * (3.f - 2.f * t);
        float const edgeY = above ? slotStep : -slotStep;
        outState.yOffset = edgeY + (above ? 1.f : -1.f) * (out * slotStep * 0.55f);
        outState.scaleFactor = 1.f - 0.42f * smooth;
        outState.opacity = static_cast<uint8_t>(std::lround(255.f * (1.f - smooth)));
        outState.visible = outState.opacity > 2;
        outState.interactive = (out <= 0.02f);
        return outState;
    }

    ArrowVisualState computeArrow(bool isUp) const {
        ArrowVisualState out;
        bool const showing = isUp ? canScrollUp() : canScrollDown();
        float const v = std::clamp(isUp ? upVisibility : downVisibility, 0.f, 1.f);
        float const smooth = v * v * (3.f - 2.f * v);
        float const easeOut = 1.f - (1.f - v) * (1.f - v);

        out.visibility = v;
        if (showing) {
            constexpr float s = 1.35f;
            float const u = v - 1.f;
            float const backOut = 1.f + u * u * ((s + 1.f) * u + s);
            out.scaleFactor = 0.35f + 0.65f * backOut;
        } else {
            out.scaleFactor = 0.35f + 0.65f * smooth;
        }

        out.slideY = (isUp ? -1.f : +1.f) * kArrowSlideDistance * (1.f - easeOut);
        out.opacity = static_cast<uint8_t>(std::lround(255.f * smooth));
        out.visible = (v > 0.01f);
        out.enabled = (showing && v > 0.25f);
        return out;
    }
};

} // namespace paimon::levelinfo_scroll
