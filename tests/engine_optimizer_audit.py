"""Static safety, zero-dead-code, GL-stall, lifecycle, and hook audit for EngineOptimizer."""

from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
ENG_DIR = ROOT / "src/features/engine-optimizer"

CPP_FILES = sorted(ENG_DIR.rglob("*.cpp")) + sorted(ENG_DIR.rglob("*.hpp"))
PURE_CORE = [
    "AtlasDiffCore.hpp",
    "AtlasDiffCore.cpp",
    "EngineOptimizerConfig.hpp",
    "EngineWorkPool.hpp",
    "EngineWorkPool.cpp",
    "SharedWorkloadBalancer.hpp",
    "SharedWorkloadBalancer.cpp",
    "TriggerEngineCore.hpp",
    "TriggerEngineCore.cpp",
]


def check_pure_core_isolation():
    for rel in PURE_CORE:
        src = (ENG_DIR / rel).read_text(encoding="utf-8")
        assert "<Geode/" not in src, f"{rel} must stay pure C++ (no Geode header)"
        assert "cocos2d" not in src, f"{rel} must stay pure C++ (no Cocos)"
        assert "glGet" not in src and "glBind" not in src, f"{rel} must not call GL"
        assert "throw " not in src, f"{rel} must not throw across DLL boundaries"
    assert not (ENG_DIR / "VisibilityBatchCore.hpp").exists(), "dead VisibilityBatchCore must be removed"
    assert not (ROOT / "resources/shaders/gd_engine_batch.glsl").exists(), "dead gd_engine_batch shader must be removed"
    print("PASS: pure-C++ core isolation & zero dead files")


def check_hook_and_memory_safety():
    for path in CPP_FILES:
        src = path.read_text(encoding="utf-8")
        rel = path.relative_to(ROOT)
        assert "CCArrayExt" not in src, f"{rel}: do not use CCArrayExt in hot engine paths"
        assert "->getID(" not in src, f"{rel}: do not call getID() on foreign nodes"
        assert "->getUserObject(" not in src, f"{rel}: do not call getUserObject() on foreign nodes"
        assert "throw " not in src, f"{rel}: avoid throw across DLL boundaries"
        assert "std::stoi(" not in src and "std::stof(" not in src, f"{rel}: avoid throwing parsers"
        assert "ccGLBindTexture2DN(" not in src, f"{rel}: do not mutate Cocos GL cache directly"
        assert "ccGLUseProgram(" not in src, f"{rel}: do not mutate Cocos GL cache directly"
        assert "ccGLInvalidateStateCache(" not in src, f"{rel}: do not invalidate Cocos GL cache"

    hsrc = (ENG_DIR / "hooks/EngineOptimizerHooks.cpp").read_text(encoding="utf-8")
    hcode = "\n".join(line.split("//", 1)[0] for line in hsrc.splitlines())
    assert not re.search(r"\bvoid\s+onExit\s*\(\s*\)", hcode), "must use NodeEvent addOnExitCallback"
    assert "addOnExitCallback" in hcode
    assert "ScopedTickGuard" in hcode
    assert "PlayLayer::updateVisibility" in hcode
    assert "PaimonEngineTextureAtlas" in hcode
    assert "streamAtlasIfOptimized" in hcode
    assert "FastBypassGuard" in hcode
    assert "CCSpriteBatchNode" not in hcode, "redundant CCSpriteBatchNode::draw hook must stay removed"
    assert "addToGroup" not in hcode, "redundant addToGroup hook must stay removed"
    assert "checkCollisions" not in hcode and "PlayerObject" not in hcode
    assert "this->getColor()" in hcode and "m_colorSprite->getColor()" in hcode

    # Verify Paimbnails GradientSpriteBatchNode and DynamicPopupHook hot-path guards.
    gbatch = (ROOT / "src/features/icon-gradients/hooks/GradientSpriteBatchNode.cpp").read_text(encoding="utf-8")
    assert gbatch.count("m_pUserObject && getUserFlag(") == 2
    dpop = (ROOT / "src/hooks/DynamicPopupHook.cpp").read_text(encoding="utf-8")
    assert "m_pUserObject &&" in dpop
    print("PASS: lean hooks, L1 color/opacity dedup, Atlas streaming, FastBypassGuard & hot-path guards")


def check_gl_and_parallel_wiring():
    fgen_cpp = (ROOT / "src/features/frame-interp/services/FrameGenRenderer.cpp").read_text(encoding="utf-8")
    assert "kSavedTextureUnits = 3" in fgen_cpp
    assert "m_needInitialErrorCheck" in fgen_cpp
    assert "cachedContextMajorVersion()" in fgen_cpp
    assert "recommendedFlowQualityCap()" in fgen_cpp
    assert "m_lastFlowQuality" in fgen_cpp

    wpool_hpp = (ENG_DIR / "EngineWorkPool.hpp").read_text(encoding="utf-8")
    assert "m_sleepingWorkers" in wpool_hpp

    flow_glsl = (ROOT / "resources/shaders/fi_flow.glsl").read_text(encoding="utf-8")
    assert "patchCostCached" in flow_glsl

    interp_cpp = (ROOT / "src/features/frame-interp/services/FrameInterpolator.cpp").read_text(encoding="utf-8")
    assert "evaluateInterpBatchParallel(" in interp_cpp

    bootstrap = (ROOT / "src/core/Bootstrap.cpp").read_text(encoding="utf-8")
    glreload = (ROOT / "src/core/GLContextReload.cpp").read_text(encoding="utf-8")
    lifecycle = (ROOT / "src/core/RuntimeLifecycle.cpp").read_text(encoding="utf-8")
    interp_cfg = (ROOT / "src/features/frame-interp/services/FrameInterpConfig.hpp").read_text(encoding="utf-8")
    fpopup_cpp = (ROOT / "src/features/frame-interp/ui/FrameInterpPopup.cpp").read_text(encoding="utf-8")
    gpopup_cpp = (ROOT / "src/features/gameplay-performance/ui/GameplayPerformancePopup.cpp").read_text(encoding="utf-8")

    assert "EngineOptimizer::get().init()" in bootstrap
    assert "EngineOptimizer::get().onGLContextReload(oldContextStillAlive)" in glreload
    assert "EngineOptimizer::get().shutdown()" in lifecycle
    assert "EngineOptimizerConfig engine" in interp_cfg
    assert '"engineOptimizer"' in interp_cpp
    assert "EngineOptimizer::get().syncConfig(" in interp_cpp
    assert "GD Engine Optimizer" in fpopup_cpp
    assert "linkWithFrameInterp" in fpopup_cpp
    assert "FrameInterpPopup::create()" in gpopup_cpp
    print("PASS: 3-unit FrameState, one-shot glGetError, parallel interp, lifecycle & UI wiring")


def main():
    check_pure_core_isolation()
    check_hook_and_memory_safety()
    check_gl_and_parallel_wiring()
    return 0


if __name__ == "__main__":
    sys.exit(main())
