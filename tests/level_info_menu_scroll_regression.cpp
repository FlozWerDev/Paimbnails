#include "../src/hooks/LevelInfoMenuScrollMath.hpp"
#include <cassert>
#include <cmath>

using namespace paimon::levelinfo_scroll;

namespace {

void stepTicks(ScrollControllerState& state, int count, float dt = 1.f / 60.f, bool reducedMotion = false) {
    for (int i = 0; i < count; ++i) {
        state.tick(dt, reducedMotion);
    }
}

void testActivationThreshold() {
    ScrollControllerState s;
    for (int count = 0; count <= 5; ++count) {
        s.setItemCount(count);
        assert(!s.isActive());
        assert(s.maxIndex() == 0);
        assert(!s.canScrollUp());
        assert(!s.canScrollDown());
    }

    s.setItemCount(6);
    assert(s.isActive());
    assert(s.maxIndex() == 3);
    assert(s.targetIndex == 0);
    assert(!s.canScrollUp());
    assert(s.canScrollDown());
}

void testTopMiddleBottomAndReturnAnimations() {
    ScrollControllerState s;
    s.setItemCount(6);

    // At top (index 0): up arrow hidden/disabled, down arrow visible/enabled.
    auto up0 = s.computeArrow(true);
    auto down0 = s.computeArrow(false);
    assert(!up0.visible && !up0.enabled && up0.opacity == 0);
    assert(down0.visible && down0.enabled && down0.opacity == 255);

    // Slots 0..2 visible & interactive, 3..5 hidden & non-interactive.
    constexpr float kStep = 44.f;
    for (int i = 0; i < 3; ++i) {
        auto slot = s.computeSlot(i, kStep);
        assert(slot.visible && slot.interactive && slot.opacity == 255);
        assert(std::fabs(slot.scaleFactor - 1.f) < 1e-4f);
        assert(std::fabs(slot.yOffset - (1.f - i) * kStep) < 1e-4f);
    }
    for (int i = 3; i < 6; ++i) {
        auto slot = s.computeSlot(i, kStep);
        assert(!slot.visible && !slot.interactive && slot.opacity == 0);
    }

    // Move to middle (index 1): up arrow animates in, both arrows visible & enabled.
    assert(s.stepBy(+1));
    assert(s.targetIndex == 1);
    assert(s.canScrollUp() && s.canScrollDown());
    stepTicks(s, 3);
    auto upMid = s.computeArrow(true);
    assert(upMid.visible);
    assert(upMid.opacity > 0 && upMid.opacity < 255);
    assert(upMid.slideY < 0.f); // slides upward from buttons into place

    stepTicks(s, 90);
    upMid = s.computeArrow(true);
    auto downMid = s.computeArrow(false);
    assert(upMid.visible && upMid.enabled && upMid.opacity == 255);
    assert(downMid.visible && downMid.enabled && downMid.opacity == 255);

    // Move to bottom (index 3): down arrow animates out monotonically without overshoot.
    assert(s.stepBy(+2));
    assert(s.targetIndex == 3);
    assert(s.canScrollUp() && !s.canScrollDown());

    float prevDownScale = s.computeArrow(false).scaleFactor;
    uint8_t prevDownOpacity = s.computeArrow(false).opacity;
    for (int tick = 0; tick < 10; ++tick) {
        s.tick(1.f / 60.f, false);
        auto av = s.computeArrow(false);
        assert(av.scaleFactor <= prevDownScale + 1e-5f);
        assert(av.opacity <= prevDownOpacity);
        prevDownScale = av.scaleFactor;
        prevDownOpacity = av.opacity;
    }

    stepTicks(s, 90);
    auto downBot = s.computeArrow(false);
    auto upBot = s.computeArrow(true);
    assert(!downBot.visible && !downBot.enabled && downBot.opacity == 0);
    assert(upBot.visible && upBot.enabled && upBot.opacity == 255);

    for (int i = 0; i < 3; ++i) {
        auto slot = s.computeSlot(i, kStep);
        assert(!slot.visible && !slot.interactive);
    }
    for (int i = 3; i < 6; ++i) {
        auto slot = s.computeSlot(i, kStep);
        assert(slot.visible && slot.interactive && slot.opacity == 255);
    }

    // Return to top (3 -> 0): up arrow disappears and down arrow reappears.
    assert(s.stepBy(-3));
    assert(s.targetIndex == 0);
    stepTicks(s, 90);
    auto upBack = s.computeArrow(true);
    auto downBack = s.computeArrow(false);
    assert(!upBack.visible && !upBack.enabled && upBack.opacity == 0);
    assert(downBack.visible && downBack.enabled && downBack.opacity == 255);
}

void testMidTransitionSlotSafety() {
    ScrollControllerState s;
    s.setItemCount(6);
    assert(s.stepBy(+1));

    // After a couple of frames, slot 0 is exiting upward (out > 0.02f) -> non-interactive, faded, scaled < 1.
    stepTicks(s, 3);
    auto slot0 = s.computeSlot(0, 44.f);
    assert(slot0.yOffset > 44.f);
    assert(slot0.scaleFactor < 1.f);
    assert(slot0.opacity < 255);
    assert(!slot0.interactive);

    // Slot 3 is entering from below -> non-interactive while outside [0, 2].
    auto slot3 = s.computeSlot(3, 44.f);
    assert(slot3.yOffset < -44.f);
    assert(slot3.scaleFactor < 1.f);
    assert(slot3.opacity < 255);
    assert(!slot3.interactive);
}

void testWheelAccumulationAndBoundaries() {
    ScrollControllerState s;
    s.setItemCount(7); // maxIndex == 4

    // Discrete single notch down/up.
    assert(s.consumeWheelSteps(+1.f) == 1);
    assert(s.targetIndex == 1);
    assert(s.consumeWheelSteps(-1.f) == -1);
    assert(s.targetIndex == 0);

    // Smooth-scroll fractional replay summing to 1.0 fires exactly once.
    int totalFired = 0;
    for (int i = 0; i < 10; ++i) {
        totalFired += s.consumeWheelSteps(0.1f);
    }
    assert(totalFired == 1);
    assert(s.targetIndex == 1);

    // Multi-notch replay.
    assert(s.consumeWheelSteps(+2.f) == 2);
    assert(s.targetIndex == 3);

    // Immediate direction reversal resets residual accumulator cleanly.
    assert(s.consumeWheelSteps(+0.3f) == 0);
    assert(s.consumeWheelSteps(-0.5f) == -1);
    assert(s.targetIndex == 2);

    // Boundary clamping drops dead overscroll debt.
    assert(s.consumeWheelSteps(+5.f) == 2); // moves 2 -> 4 (max)
    assert(s.targetIndex == 4);
    assert(s.wheelAccum == 0.f);
    assert(s.boundaryBounce > 0.f);
    assert(s.consumeWheelSteps(-0.5f) == -1);
    assert(s.targetIndex == 3);

    // Idle timeout resets partial accumulator.
    assert(s.consumeWheelSteps(+0.3f) == 0);
    assert(s.wheelAccum > 0.f);
    stepTicks(s, 20, 0.02f); // 0.40s > kWheelIdleResetSec
    assert(s.wheelAccum == 0.f);
    assert(s.lastWheelSign == 0);
}

void testDynamicCountAndReducedMotion() {
    ScrollControllerState s;
    s.setItemCount(5);
    assert(!s.isActive());

    s.setItemCount(7);
    assert(s.isActive());
    assert(s.targetIndex == 0);
    assert(s.stepBy(+4));
    assert(s.targetIndex == 4);

    // Reduced motion snaps everything immediately.
    s.tick(0.001f, true);
    assert(std::fabs(s.currentOffset - 4.f) < 1e-5f);
    assert(s.upVisibility == 1.f && s.downVisibility == 0.f);

    // Shrink 7 -> 6 while at bottom: clamps cleanly to new maxIndex (3).
    s.setItemCount(6);
    assert(s.isActive());
    assert(s.targetIndex == 3);
    assert(s.currentOffset <= 3.f);

    // Shrink 6 -> 5: deactivates and resets.
    s.setItemCount(5);
    assert(!s.isActive());
    assert(s.targetIndex == 0);
}

} // namespace

int main() {
    testActivationThreshold();
    testTopMiddleBottomAndReturnAnimations();
    testMidTransitionSlotSafety();
    testWheelAccumulationAndBoundaries();
    testDynamicCountAndReducedMotion();
    return 0;
}
