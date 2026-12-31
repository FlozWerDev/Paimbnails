#ifdef GL_ES
#ifdef GL_FRAGMENT_PRECISION_HIGH
precision highp float;
precision highp sampler2D;
#else
precision mediump float;
precision mediump sampler2D;
#endif
#endif

const float kMaxFlowUV = 0.25;

float fiLuma(vec3 c) {
    return dot(c, vec3(0.2126, 0.7152, 0.0722));
}

float fiSanitize(float x) {
    if (!(x == x)) return 0.0;
    return clamp(x, -kMaxFlowUV, kMaxFlowUV);
}

vec2 fiSanitize2(vec2 v) {
    return vec2(fiSanitize(v.x), fiSanitize(v.y));
}

vec4 encodeFlow(vec2 fwd, vec2 bwd, float useHdr) {
    vec2 f = fiSanitize2(fwd);
    vec2 b = fiSanitize2(bwd);
    if (useHdr > 0.5) {
        return vec4(f, b);
    }
    return vec4(
        0.5 + 0.5 * clamp(f / kMaxFlowUV, vec2(-1.0), vec2(1.0)),
        0.5 + 0.5 * clamp(b / kMaxFlowUV, vec2(-1.0), vec2(1.0))
    );
}

void decodeFlow(vec4 raw, float useHdr, out vec2 fwd, out vec2 bwd) {
    if (useHdr > 0.5) {
        fwd = fiSanitize2(raw.rg);
        bwd = fiSanitize2(raw.ba);
    } else {
        fwd = fiSanitize2((raw.rg * 2.0 - vec2(1.0)) * kMaxFlowUV);
        bwd = fiSanitize2((raw.ba * 2.0 - vec2(1.0)) * kMaxFlowUV);
    }
}

vec2 applyAffine(vec3 row0, vec3 row1, vec2 uv) {
    return vec2(dot(row0, vec3(uv, 1.0)), dot(row1, vec3(uv, 1.0)));
}
