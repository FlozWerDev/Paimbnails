#ifdef GL_ES
precision mediump float;
#endif
varying vec4 v_fragmentColor;
varying vec2 v_texCoord;
uniform sampler2D u_texture;
uniform sampler2D u_roleMask;
uniform vec3 u_color1;
uniform vec3 u_color2;
uniform vec3 u_detailColor;
uniform vec3 u_glowColor;
uniform float u_brightness;
uniform float u_saturation;
uniform float u_contrast;
uniform float u_darkThreshold;
uniform float u_glowReplace;
uniform float u_applyDetail;

// gpu mirror of packgen::tintpixelfast; export bake stays on the cpu kernel.
float rec601(vec3 c) {
    return 0.30 * c.r + 0.59 * c.g + 0.11 * c.b;
}

// mirrors lightFactors/tintByLum in live_slot.glsl: below the brightness
// pivot the tint scales with luminance, above it rolls off toward white.
vec3 tintByLum(vec3 src, vec3 tint) {
    float lum = rec601(src);
    float b = max(u_brightness, 1.0);
    vec3 f;
    if (lum <= b) {
        f = tint * (lum / b);
    } else {
        float t = clamp((lum - b) / max(255.0 - b, 1.0), 0.0, 1.0);
        t = t * t * (3.0 - 2.0 * t);
        f = tint + (255.0 - tint) * t;
    }
    f = clamp(f, 0.0, 255.0);
    if (u_saturation != 1.0) {
        float luma = rec601(f);
        f = luma + (f - luma) * u_saturation;
    }
    if (u_contrast != 0.0) {
        f = (f - 127.5) * (1.0 + u_contrast) + 127.5;
    }
    return clamp(floor(f + 0.5), 0.0, 255.0);
}

void main() {
    vec4 tex = texture2D(u_texture, v_texCoord);
    vec4 m = texture2D(u_roleMask, v_texCoord);
    vec3 src = tex.rgb * 255.0;
    float srcA = floor(tex.a * 255.0 + 0.5);
    float wC1 = floor(m.r * 255.0 + 0.5);
    float wC2 = floor(m.g * 255.0 + 0.5);
    float wDet = u_applyDetail > 0.5 ? floor(m.b * 255.0 + 0.5) : 0.0;
    float wGlow = floor(m.a * 255.0 + 0.5);

    bool gated = srcA < 0.5 ||
        (u_darkThreshold > 0.5 && rec601(src) < u_darkThreshold);
    vec3 base = src;
    if (!gated) {
        // weighted partition like live_slot.glsl: role tints average by mask
        // weight, then mix over the source by total coverage. alpha untouched.
        vec3 tintedSum = vec3(0.0);
        float total = 0.0;
        if (wC1 > 0.5) { tintedSum += tintByLum(src, u_color1) * (wC1 / 255.0); total += wC1 / 255.0; }
        if (wC2 > 0.5) { tintedSum += tintByLum(src, u_color2) * (wC2 / 255.0); total += wC2 / 255.0; }
        if (wDet > 0.5) { tintedSum += tintByLum(src, u_detailColor) * (wDet / 255.0); total += wDet / 255.0; }
        if (wGlow > 0.5) {
            float gw = u_glowReplace > 0.5 ? 1.0 : wGlow / 255.0;
            tintedSum += tintByLum(src, u_glowColor) * gw;
            total += gw;
        }
        if (total > 0.0) {
            vec3 painted = tintedSum / max(total, 1.0 / 255.0);
            float cov = clamp(total, 0.0, 1.0);
            base = floor(src * (1.0 - cov) + painted * cov + 0.5);
        }
    }

    gl_FragColor = vec4(base / 255.0, srcA / 255.0) * v_fragmentColor;
}
