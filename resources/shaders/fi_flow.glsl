varying vec2 v_texCoord;

uniform sampler2D u_pyrPrev;
uniform sampler2D u_pyrCurr;
uniform sampler2D u_priorFlow;
uniform vec2 u_texel;
uniform float u_searchStep;
uniform float u_hasPrior;
uniform float u_hasCam;
uniform float u_useHdr;
uniform float u_passMode;
uniform vec3 u_camFwdRow0;
uniform vec3 u_camFwdRow1;
uniform vec3 u_camBwdRow0;
uniform vec3 u_camBwdRow1;

float featDiff(vec4 a, vec4 b) {
    vec4 d = abs(a - b);
    return d.r + 1.5 * d.g + 1.5 * d.b + 0.8 * d.a;
}

float patchCostCached(
    sampler2D imgB,
    vec2 uv,
    vec2 disp,
    vec2 ox,
    vec2 oy,
    vec4 aC, vec4 aL, vec4 aR, vec4 aD, vec4 aU
) {
    vec2 target = uv + disp;
    if (target.x < 0.0 || target.x > 1.0 || target.y < 0.0 || target.y > 1.0) {
        return 100.0;
    }

    float cost = featDiff(aC, texture2D(imgB, target)) * 2.0;
    cost += featDiff(aL, texture2D(imgB, target - ox));
    cost += featDiff(aR, texture2D(imgB, target + ox));
    cost += featDiff(aD, texture2D(imgB, target - oy));
    cost += featDiff(aU, texture2D(imgB, target + oy));
    cost *= (1.0 / 6.0);

    // Slight zero-motion preference keeps static HUD/UI rock solid against noise.
    if (dot(disp, disp) < 1e-9) {
        cost -= 0.004;
    }
    return cost;
}

void estimateOneWay(
    sampler2D imgA,
    sampler2D imgB,
    vec2 uv,
    vec2 texel,
    float stepScale,
    vec2 vCam,
    vec2 p0, vec2 p1, vec2 p2, vec2 p3, vec2 p4,
    out vec2 bestFlow
) {
    vec2 ox = vec2(texel.x, 0.0);
    vec2 oy = vec2(0.0, texel.y);
    // Pre-fetch the 5-tap reference patch once (cuts texture reads by 50%).
    vec4 aC = texture2D(imgA, uv);
    vec4 aL = texture2D(imgA, uv - ox);
    vec4 aR = texture2D(imgA, uv + ox);
    vec4 aD = texture2D(imgA, uv - oy);
    vec4 aU = texture2D(imgA, uv + oy);

    vec2 best = vec2(0.0);
    float bestCost = patchCostCached(imgB, uv, best, ox, oy, aC, aL, aR, aD, aU);

    if (u_hasCam > 0.5) {
        vec2 cCam = fiSanitize2(vCam);
        float cCost = patchCostCached(imgB, uv, cCam, ox, oy, aC, aL, aR, aD, aU);
        if (cCost < bestCost) {
            bestCost = cCost;
            best = cCam;
        }
    }

    // Analytical camera-lock early-exit for static HUD and camera-locked geometry.
    if (bestCost < 0.004) {
        bestFlow = best;
        return;
    }

    vec2 stepUV = texel * stepScale;
    if (bestCost >= 0.012) {
        if (u_hasPrior > 0.5) {
            float c0 = patchCostCached(imgB, uv, p0, ox, oy, aC, aL, aR, aD, aU);
            if (c0 < bestCost) { bestCost = c0; best = p0; }
            float c1 = patchCostCached(imgB, uv, p1, ox, oy, aC, aL, aR, aD, aU);
            if (c1 < bestCost) { bestCost = c1; best = p1; }
            float c2 = patchCostCached(imgB, uv, p2, ox, oy, aC, aL, aR, aD, aU);
            if (c2 < bestCost) { bestCost = c2; best = p2; }
            float c3 = patchCostCached(imgB, uv, p3, ox, oy, aC, aL, aR, aD, aU);
            if (c3 < bestCost) { bestCost = c3; best = p3; }
            float c4 = patchCostCached(imgB, uv, p4, ox, oy, aC, aL, aR, aD, aU);
            if (c4 < bestCost) { bestCost = c4; best = p4; }
        }

        // 3x3 local refinement around the winning hypothesis.
        vec2 center = best;
        for (int iy = -1; iy <= 1; iy++) {
            for (int ix = -1; ix <= 1; ix++) {
                if (ix == 0 && iy == 0) continue;
                vec2 cand = fiSanitize2(center + vec2(float(ix), float(iy)) * stepUV);
                float c = patchCostCached(imgB, uv, cand, ox, oy, aC, aL, aR, aD, aU);
                if (c < bestCost) {
                    bestCost = c;
                    best = cand;
                }
            }
        }
    }

    // Half-step cross search + 1D parabolic sub-pixel fit in X and Y.
    vec2 halfStep = stepUV * 0.5;
    vec2 hCenter = best;
    float hC = bestCost;
    float hL = patchCostCached(imgB, uv, fiSanitize2(hCenter - vec2(halfStep.x, 0.0)), ox, oy, aC, aL, aR, aD, aU);
    float hR = patchCostCached(imgB, uv, fiSanitize2(hCenter + vec2(halfStep.x, 0.0)), ox, oy, aC, aL, aR, aD, aU);
    float hD = patchCostCached(imgB, uv, fiSanitize2(hCenter - vec2(0.0, halfStep.y)), ox, oy, aC, aL, aR, aD, aU);
    float hU = patchCostCached(imgB, uv, fiSanitize2(hCenter + vec2(0.0, halfStep.y)), ox, oy, aC, aL, aR, aD, aU);

    if (hL < bestCost) { bestCost = hL; best = fiSanitize2(hCenter - vec2(halfStep.x, 0.0)); }
    if (hR < bestCost) { bestCost = hR; best = fiSanitize2(hCenter + vec2(halfStep.x, 0.0)); }
    if (hD < bestCost) { bestCost = hD; best = fiSanitize2(hCenter - vec2(0.0, halfStep.y)); }
    if (hU < bestCost) { bestCost = hU; best = fiSanitize2(hCenter + vec2(0.0, halfStep.y)); }

    // Parabolic sub-pixel adjustment around hCenter when it was already optimal.
    vec2 subOffset = vec2(0.0);
    if (best.x == hCenter.x && best.y == hCenter.y) {
        float denomX = hL - 2.0 * hC + hR;
        float denomY = hD - 2.0 * hC + hU;
        if (denomX > 0.0005) {
            subOffset.x = clamp(0.5 * (hL - hR) / denomX, -0.5, 0.5) * halfStep.x;
        }
        if (denomY > 0.0005) {
            subOffset.y = clamp(0.5 * (hD - hU) / denomY, -0.5, 0.5) * halfStep.y;
        }
    }

    bestFlow = fiSanitize2(best + subOffset);
}

void main() {
    vec2 uv = v_texCoord;

    if (u_passMode >= 0.5) {
        // Edge-preserving bilateral flow smoothing (3x3 neighborhood).
        vec4 featPrevC = texture2D(u_pyrPrev, uv);
        vec4 featCurrC = texture2D(u_pyrCurr, uv);
        vec2 sumFwd = vec2(0.0);
        vec2 sumBwd = vec2(0.0);
        float wFwd = 0.0;
        float wBwd = 0.0;

        for (int iy = -1; iy <= 1; iy++) {
            for (int ix = -1; ix <= 1; ix++) {
                vec2 suv = clamp(uv + vec2(float(ix), float(iy)) * u_texel,
                                 u_texel * 0.5, vec2(1.0) - u_texel * 0.5);
                vec2 fS, bS;
                decodeFlow(texture2D(u_priorFlow, suv), u_useHdr, fS, bS);
                float spatialW = (ix == 0 && iy == 0) ? 1.5 : ((ix == 0 || iy == 0) ? 1.0 : 0.7);
                float dPrev = distance(featPrevC, texture2D(u_pyrPrev, suv));
                float dCurr = distance(featCurrC, texture2D(u_pyrCurr, suv));
                float wf = spatialW * exp(-dPrev * 14.0);
                float wb = spatialW * exp(-dCurr * 14.0);
                sumFwd += fS * wf;
                wFwd += wf;
                sumBwd += bS * wb;
                wBwd += wb;
            }
        }
        vec2 outFwd = wFwd > 1e-6 ? sumFwd / wFwd : vec2(0.0);
        vec2 outBwd = wBwd > 1e-6 ? sumBwd / wBwd : vec2(0.0);
        gl_FragColor = encodeFlow(outFwd, outBwd, u_useHdr);
        return;
    }

    vec2 vCamFwd = vec2(0.0);
    vec2 vCamBwd = vec2(0.0);
    if (u_hasCam > 0.5) {
        vCamFwd = fiSanitize2(applyAffine(u_camFwdRow0, u_camFwdRow1, uv) - uv);
        vCamBwd = fiSanitize2(applyAffine(u_camBwdRow0, u_camBwdRow1, uv) - uv);
    }

    vec2 f0 = vec2(0.0), b0 = vec2(0.0);
    vec2 f1 = vec2(0.0), b1 = vec2(0.0);
    vec2 f2 = vec2(0.0), b2 = vec2(0.0);
    vec2 f3 = vec2(0.0), b3 = vec2(0.0);
    vec2 f4 = vec2(0.0), b4 = vec2(0.0);

    if (u_hasPrior > 0.5) {
        vec2 pStep = u_texel * 2.0;
        vec2 border = u_texel * 0.5;
        decodeFlow(texture2D(u_priorFlow, uv), u_useHdr, f0, b0);
        decodeFlow(texture2D(u_priorFlow, clamp(uv - vec2(pStep.x, 0.0), border, vec2(1.0) - border)), u_useHdr, f1, b1);
        decodeFlow(texture2D(u_priorFlow, clamp(uv + vec2(pStep.x, 0.0), border, vec2(1.0) - border)), u_useHdr, f2, b2);
        decodeFlow(texture2D(u_priorFlow, clamp(uv - vec2(0.0, pStep.y), border, vec2(1.0) - border)), u_useHdr, f3, b3);
        decodeFlow(texture2D(u_priorFlow, clamp(uv + vec2(0.0, pStep.y), border, vec2(1.0) - border)), u_useHdr, f4, b4);
    }

    vec2 bestFwd = vec2(0.0);
    vec2 bestBwd = vec2(0.0);
    estimateOneWay(u_pyrPrev, u_pyrCurr, uv, u_texel, u_searchStep, vCamFwd, f0, f1, f2, f3, f4, bestFwd);
    estimateOneWay(u_pyrCurr, u_pyrPrev, uv, u_texel, u_searchStep, vCamBwd, b0, b1, b2, b3, b4, bestBwd);

    gl_FragColor = encodeFlow(bestFwd, bestBwd, u_useHdr);
}
