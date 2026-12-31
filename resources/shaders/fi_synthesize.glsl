varying vec2 v_texCoord;

uniform sampler2D u_prevFrame;
uniform sampler2D u_currFrame;
uniform sampler2D u_flow;
uniform vec2 u_texel;
uniform float u_t;
uniform float u_useHdr;
uniform float u_hudProtect;
uniform float u_sharpness;

void main() {
    vec2 uv = v_texCoord;
    if (u_t >= 0.999) {
        gl_FragColor = texture2D(u_currFrame, uv);
        return;
    }
    if (u_t <= 0.001) {
        gl_FragColor = texture2D(u_prevFrame, uv);
        return;
    }

    float maxTexel = max(u_texel.x, u_texel.y);
    vec2 border = u_texel * 0.5;

    vec2 vFwd0, vBwd0;
    decodeFlow(texture2D(u_flow, uv), u_useHdr, vFwd0, vBwd0);

    vec3 prev0 = texture2D(u_prevFrame, uv).rgb;
    vec3 curr0 = texture2D(u_currFrame, uv).rgb;

    // Static / HUD protection: zero-motion regions stay razor sharp without warping.
    if (u_hudProtect > 0.5
        && length(vFwd0) < 0.75 * maxTexel
        && length(vBwd0) < 0.75 * maxTexel
        && distance(prev0, curr0) < 0.06) {
        gl_FragColor = vec4(mix(prev0, curr0, u_t), 1.0);
        return;
    }

    // Iterative midpoint bidirectional flow lookup.
    vec2 vMid = 0.5 * (vFwd0 - vBwd0);
    vec2 fPrev, dummyB;
    vec2 dummyF, fCurr;
    decodeFlow(texture2D(u_flow, clamp(uv - vMid * u_t, border, vec2(1.0) - border)), u_useHdr, fPrev, dummyB);
    decodeFlow(texture2D(u_flow, clamp(uv + vMid * (1.0 - u_t), border, vec2(1.0) - border)), u_useHdr, dummyF, fCurr);

    // Light blend with center flow when consistent to avoid micro-tearing.
    if (length(fPrev - vFwd0) < 3.0 * maxTexel) {
        fPrev = mix(vFwd0, fPrev, 0.65);
    }
    if (length(fCurr - vBwd0) < 3.0 * maxTexel) {
        fCurr = mix(vBwd0, fCurr, 0.65);
    }

    vec2 uvPrev = uv - fPrev * u_t;
    vec2 uvCurr = uv - fCurr * (1.0 - u_t);

    bool inPrev = (uvPrev.x >= 0.0 && uvPrev.x <= 1.0 && uvPrev.y >= 0.0 && uvPrev.y <= 1.0);
    bool inCurr = (uvCurr.x >= 0.0 && uvCurr.x <= 1.0 && uvCurr.y >= 0.0 && uvCurr.y <= 1.0);

    vec3 colPrev = texture2D(u_prevFrame, clamp(uvPrev, border, vec2(1.0) - border)).rgb;
    vec3 colCurr = texture2D(u_currFrame, clamp(uvCurr, border, vec2(1.0) - border)).rgb;

    float wCurr = u_t;
    if (!inPrev && inCurr) {
        wCurr = 1.0;
    } else if (inPrev && !inCurr) {
        wCurr = 0.0;
    } else {
        float fbErr = length(fPrev + fCurr) / max(maxTexel, 1e-6);
        float colErr = distance(colPrev, colCurr);
        float occ = max(
            smoothstep(1.5, 4.5, fbErr),
            smoothstep(0.25, 0.70, colErr)
        );
        float nearest = smoothstep(0.35, 0.65, u_t);
        wCurr = mix(u_t, nearest, occ);
    }

    vec3 blended = mix(colPrev, colCurr, wCurr);

    // Contrast-adaptive sharpening peaking at t = 0.5 and zero at real frames.
    float midWeight = 4.0 * u_t * (1.0 - u_t);
    float sharp = clamp(u_sharpness, 0.0, 1.0) * midWeight;
    if (sharp > 0.001) {
        vec2 ox = vec2(u_texel.x, 0.0);
        vec2 oy = vec2(0.0, u_texel.y);
        vec3 nL, nR, nD, nU;
        if (wCurr <= 0.005) {
            nL = texture2D(u_prevFrame, clamp(uvPrev - ox, border, vec2(1.0) - border)).rgb;
            nR = texture2D(u_prevFrame, clamp(uvPrev + ox, border, vec2(1.0) - border)).rgb;
            nD = texture2D(u_prevFrame, clamp(uvPrev - oy, border, vec2(1.0) - border)).rgb;
            nU = texture2D(u_prevFrame, clamp(uvPrev + oy, border, vec2(1.0) - border)).rgb;
        } else if (wCurr >= 0.995) {
            nL = texture2D(u_currFrame, clamp(uvCurr - ox, border, vec2(1.0) - border)).rgb;
            nR = texture2D(u_currFrame, clamp(uvCurr + ox, border, vec2(1.0) - border)).rgb;
            nD = texture2D(u_currFrame, clamp(uvCurr - oy, border, vec2(1.0) - border)).rgb;
            nU = texture2D(u_currFrame, clamp(uvCurr + oy, border, vec2(1.0) - border)).rgb;
        } else {
            nL = mix(texture2D(u_prevFrame, clamp(uvPrev - ox, border, vec2(1.0) - border)).rgb,
                     texture2D(u_currFrame, clamp(uvCurr - ox, border, vec2(1.0) - border)).rgb, wCurr);
            nR = mix(texture2D(u_prevFrame, clamp(uvPrev + ox, border, vec2(1.0) - border)).rgb,
                     texture2D(u_currFrame, clamp(uvCurr + ox, border, vec2(1.0) - border)).rgb, wCurr);
            nD = mix(texture2D(u_prevFrame, clamp(uvPrev - oy, border, vec2(1.0) - border)).rgb,
                     texture2D(u_currFrame, clamp(uvCurr - oy, border, vec2(1.0) - border)).rgb, wCurr);
            nU = mix(texture2D(u_prevFrame, clamp(uvPrev + oy, border, vec2(1.0) - border)).rgb,
                     texture2D(u_currFrame, clamp(uvCurr + oy, border, vec2(1.0) - border)).rgb, wCurr);
        }
        vec3 avgN = (nL + nR + nD + nU) * 0.25;
        vec3 minN = min(min(nL, nR), min(nD, nU));
        vec3 maxN = max(max(nL, nR), max(nD, nU));
        vec3 minBound = min(blended, minN);
        vec3 maxBound = max(blended, maxN);
        blended = clamp(blended + (blended - avgN) * (sharp * 1.25), minBound, maxBound);
    }

    gl_FragColor = vec4(blended, 1.0);
}
