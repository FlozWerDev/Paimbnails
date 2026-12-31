"""Frame interpolation & x20 GPU Frame Generation static, contract, and math checks."""

import math
from pathlib import Path
import random
import re
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[1]
CONFIG_HPP = (ROOT / "src/features/frame-interp/services/FrameInterpConfig.hpp").read_text()
INTERP_HPP = (ROOT / "src/features/frame-interp/services/FrameInterpolator.hpp").read_text()
INTERP_CPP = (ROOT / "src/features/frame-interp/services/FrameInterpolator.cpp").read_text()
FGEN_HPP = (ROOT / "src/features/frame-interp/services/FrameGenRenderer.hpp").read_text()
FGEN_CPP = (ROOT / "src/features/frame-interp/services/FrameGenRenderer.cpp").read_text()
HOOKS_CPP = (ROOT / "src/features/frame-interp/hooks/FrameInterpHooks.cpp").read_text()
POPUP_CPP = (ROOT / "src/features/frame-interp/ui/FrameInterpPopup.cpp").read_text()
EGLVIEW_CPP = (ROOT / "src/hooks/CCEGLView.cpp").read_text()
GLRELOAD_CPP = (ROOT / "src/core/GLContextReload.cpp").read_text()
LIFECYCLE_CPP = (ROOT / "src/core/RuntimeLifecycle.cpp").read_text()

SHADERS = {
    name: (ROOT / f"resources/shaders/fi_{name}.glsl").read_text()
    for name in ("common", "pyramid", "flow", "synthesize")
}
VERT_SRC = (ROOT / "resources/shaders/fi_fullscreen.vert").read_text()


def check_shader_contracts():
    # Every uniform in each fragment shader must be 1:1 wired in FrameGenRenderer.cpp.
    for name, program in (("pyramid", "pyr"), ("flow", "flow"), ("synthesize", "synth")):
        uniforms = set(re.findall(r"uniform\s+\w+\s+(u_\w+)\s*;", SHADERS[name]))
        wired = set(re.findall(rf'glGetUniformLocation\({program}, "(u_\w+)"\)', FGEN_CPP))
        wired.update(re.findall(rf'bindSampler\({program}, "(u_\w+)", \d+\)', FGEN_CPP))
        assert uniforms == wired, (name, uniforms - wired, wired - uniforms)

    # GLSL 1.00 / GLES2 compatibility checks.
    assert "precision highp float;" in SHADERS["common"]
    assert "precision highp sampler2D;" in SHADERS["common"]
    assert "attribute vec2 aPosition;" in VERT_SRC
    assert "attribute vec2 aTexCoord;" in VERT_SRC
    assert "varying vec2 v_texCoord;" in VERT_SRC
    for name, src in (("vert", VERT_SRC), *SHADERS.items()):
        assert "#version" not in src, f"{name} must not declare #version"
        assert "layout(" not in src, f"{name} must not use GLSL 3.00 layout()"
        assert re.search(r"\btexture\s*\(", src) is None, f"{name} must use texture2D()"
        if name != "common" and name != "vert":
            assert "gl_FragColor" in src, f"{name} must write gl_FragColor"
            assert "varying vec2 v_texCoord;" in src, f"{name} missing v_texCoord"

    print("PASS: fi_* shader uniform contracts & GLES2 compatibility")


def check_lifecycle_and_hooks():
    # Config supports up to x20.
    assert "kMaxMultiplier = 20;" in CONFIG_HPP
    assert "GenMode" in CONFIG_HPP and "Adaptive" in CONFIG_HPP
    assert "InterpCurve" in CONFIG_HPP and "Cubic" in CONFIG_HPP

    # Layer 1 safety: no CCArrayExt and no SafeNodeHandle on ObjectSlot.
    sync_obj = INTERP_CPP.split("void FrameInterpolator::syncObjects(", 1)[1]
    sync_obj = sync_obj.split("void FrameInterpolator::applyNode(", 1)[0]
    assert "CCArrayExt" not in sync_obj, "syncObjects must iterate raw m_objectsToMove->data->arr"
    assert "moving->data->arr" in sync_obj
    obj_slot = INTERP_HPP.split("struct ObjectSlot {", 1)[1].split("};", 1)[0]
    assert "SafeNodeHandle" not in obj_slot, "ObjectSlot must not mutate GameObject metadata"

    # Layer 2 GL state hygiene & capture ordering.
    post = FGEN_CPP.split("void FrameGenRenderer::onRealFramePostRTX() {", 1)[1]
    idx_state = post.index("FrameState const state(")
    idx_prog = post.index("ensurePrograms()")
    idx_targets = post.index("ensureTargets(")
    idx_restore = post.index("glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(state.fbo))")
    idx_copy = post.index("glCopyTexSubImage2D(")
    assert idx_state < idx_prog < idx_targets < idx_restore < idx_copy
    assert "ccGLBindTexture2DN(" not in FGEN_CPP
    assert "ccGLUseProgram(" not in FGEN_CPP
    assert "ccGLInvalidateStateCache(" not in FGEN_CPP
    assert "GL_HALF_FLOAT_OES" in FGEN_CPP and "GL_HALF_FLOAT" in FGEN_CPP
    assert "GL_RGB, srcW, srcH, 0, GL_RGB, GL_UNSIGNED_BYTE" in FGEN_CPP
    assert "m_dAnimationInterval" in FGEN_CPP
    assert "OverlayManager::get()" in FGEN_CPP

    # Hooks & lifecycle wiring.
    assert 'setHookPriorityPre("cocos2d::CCDirector::drawScene", geode::Priority::First)' in HOOKS_CPP
    assert "tryPresentSyntheticFrame(this)" in HOOKS_CPP
    assert "onRealFrameBegin(this)" in HOOKS_CPP
    assert "destroyPlayer(" in HOOKS_CPP
    assert "notifyDiscontinuity()" in HOOKS_CPP

    assert "isInSyntheticPresent()" in EGLVIEW_CPP
    assert "onRealFramePostRTX()" in EGLVIEW_CPP
    assert EGLVIEW_CPP.index("RTXRenderer::get().renderFrame();") < EGLVIEW_CPP.index("onRealFramePostRTX()")
    assert EGLVIEW_CPP.index("onRealFramePostRTX()") < EGLVIEW_CPP.index("ObsManager::get().onPreSwapBeforeCursor()")

    assert "FrameGenRenderer::get().onGLContextReload(oldContextStillAlive)" in GLRELOAD_CPP
    assert "FrameGenRenderer::get().shutdown()" in LIFECYCLE_CPP

    # Popup exposes x20 controls.
    assert "kMaxMultiplier" in POPUP_CPP
    assert "targetFps" in POPUP_CPP
    assert "showFpsOverlay" in POPUP_CPP
    assert "hudProtection" in POPUP_CPP
    assert "unlockFpsCap" in POPUP_CPP

    print("PASS: GL hygiene, capture order, hooks, lifecycle, and popup wiring")


def wrap_angle_delta(a, b):
    d = math.fmod(b - a, 360.0)
    if d > 180.0:
        d -= 360.0
    elif d <= -180.0:
        d += 360.0
    return d


def hermite_scalar(p0, p1, p2, span_prev, span_cur, t):
    h0 = span_prev if span_prev > 1e-6 else 1.0 / 240.0
    h1 = span_cur if span_cur > 1e-6 else 1.0 / 240.0
    d1 = p2 - p1
    if t < 0.0 or t > 1.0:
        return p1 + d1 * max(-0.5, min(1.5, t))
    d0 = p1 - p0
    v0 = d0 / h0
    v1 = d1 / h1
    m1 = 0.0
    if v0 * v1 > 0.0:
        w0 = 2.0 * h1 + h0
        w1 = h1 + 2.0 * h0
        m1 = (w0 + w1) / (w0 / v0 + w1 / v1)
        max_slope = 3.0 * min(abs(v0), abs(v1))
        m1 = max(-max_slope, min(max_slope, m1))
    m2 = v1
    t2 = t * t
    t3 = t2 * t
    return ((2 * t3 - 3 * t2 + 1) * p1
            + (t3 - 2 * t2 + t) * (h1 * m1)
            + (-2 * t3 + 3 * t2) * p2
            + (t3 - t2) * (h1 * m2))


def check_math():
    # 1. Angle wrapping across +-180/360 boundaries.
    assert abs(wrap_angle_delta(359.0, 1.0) - 2.0) < 1e-6
    assert abs(wrap_angle_delta(1.0, 359.0) - (-2.0)) < 1e-6
    assert abs(wrap_angle_delta(170.0, -170.0) - 20.0) < 1e-6
    assert abs(wrap_angle_delta(-170.0, 170.0) - (-20.0)) < 1e-6

    # 2. Fritsch-Carlson cubic Hermite: zero overshoot on bounce/reversal & exact endpoints.
    p0, p1, p2 = 10.0, 50.0, 20.0  # reversal at p1
    h = 1.0 / 240.0
    assert abs(hermite_scalar(p0, p1, p2, h, h, 0.0) - p1) < 1e-6
    assert abs(hermite_scalar(p0, p1, p2, h, h, 1.0) - p2) < 1e-6
    for i in range(1, 20):
        val = hermite_scalar(p0, p1, p2, h, h, i / 20.0)
        assert p2 - 1e-6 <= val <= p1 + 1e-6, f"overshoot on reversal: {val}"

    # 3. Monotonic increase stays strictly within [p1, p2].
    q0, q1, q2 = 0.0, 10.0, 80.0
    prev_val = q1
    for i in range(1, 21):
        val = hermite_scalar(q0, q1, q2, h, h * 0.7, i / 20.0)
        assert val >= prev_val - 1e-6 and q1 - 1e-6 <= val <= q2 + 1e-6
        prev_val = val

    # 4. Bidirectional optical flow UV warp sign check for all t in [0, 1].
    x_prev, dx = 0.30, 0.08
    x_curr = x_prev + dx
    f_prev = +dx
    f_curr = -dx
    for mult in range(2, 21):
        for k in range(1, mult + 1):
            t = k / mult
            x_t = x_prev + dx * t
            uv_prev = x_t - f_prev * t
            uv_curr = x_t - f_curr * (1.0 - t)
            assert abs(uv_prev - x_prev) < 1e-9
            assert abs(uv_curr - x_curr) < 1e-9
            assert abs(f_prev + f_curr) < 1e-9

    # 5. Affine forward/backward camera matrix inversion check (200 random transforms).
    rng = random.Random(2026)
    for _ in range(200):
        txs = []
        for _ in range(2):
            ang = rng.uniform(-math.pi, math.pi)
            sx = rng.uniform(0.5, 2.5)
            sy = rng.uniform(0.5, 2.5)
            txs.append(SimpleNamespace(
                a=math.cos(ang) * sx, b=math.sin(ang) * sx,
                c=-math.sin(ang) * sy, d=math.cos(ang) * sy,
                tx=rng.uniform(-0.2, 0.2), ty=rng.uniform(-0.2, 0.2),
            ))
        n, p = txs
        det_n = n.a * n.d - n.b * n.c
        det_p = p.a * p.d - p.b * p.c
        ba = (p.a * n.d - p.c * n.b) / det_n
        bc = (p.c * n.a - p.a * n.c) / det_n
        bb = (p.b * n.d - p.d * n.b) / det_n
        bd = (p.d * n.a - p.b * n.c) / det_n
        btx = p.tx - ba * n.tx - bc * n.ty
        bty = p.ty - bb * n.tx - bd * n.ty

        fa = (n.a * p.d - n.c * p.b) / det_p
        fc = (n.c * p.a - n.a * p.c) / det_p
        fb = (n.b * p.d - n.d * p.b) / det_p
        fd = (n.d * p.a - n.b * p.c) / det_p
        ftx = n.tx - fa * p.tx - fc * p.ty
        fty = n.ty - fb * p.tx - fd * p.ty

        uv = (rng.uniform(0.0, 1.0), rng.uniform(0.0, 1.0))
        fwd_uv = (fa * uv[0] + fc * uv[1] + ftx, fb * uv[0] + fd * uv[1] + fty)
        rt_uv = (ba * fwd_uv[0] + bc * fwd_uv[1] + btx, bb * fwd_uv[0] + bd * fwd_uv[1] + bty)
        assert abs(rt_uv[0] - uv[0]) < 1e-9 and abs(rt_uv[1] - uv[1]) < 1e-9

    # 6. Cycle state machine for M = 2..20 produces exact k = 1..M subframes.
    for m in range(2, 21):
        ts = [1.0 / m]  # subframe k = 1 drawn on real frame
        synth_next = 2
        while synth_next <= m:
            k = synth_next
            synth_next += 1
            ts.append(k / m)
        assert len(ts) == m
        assert abs(ts[-1] - 1.0) < 1e-9
        assert all(ts[i] < ts[i + 1] for i in range(len(ts) - 1))

    print("PASS: angle wrapping, cubic Hermite monotonicity, optical flow sign, affine inversion, and x2..x20 cycle")


if __name__ == "__main__":
    check_shader_contracts()
    check_lifecycle_and_hooks()
    check_math()
