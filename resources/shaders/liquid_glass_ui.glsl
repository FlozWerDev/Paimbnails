// Liquid Glass UI material (v6). Draws one plate (panel, button, well, or
// contour-masked UI sprite button/tab/chrome) by refracting the framebuffer
// copy taken right before it (GlassCapture).
// A convex squircle bezel, h(x) = (1 - (1 - x)^4)^(1/4), bends a straight
// down ray (Snell, glass IOR 1.5, split per channel at the rim). Frost
// mixes in the blurred chain, then vibrancy, legibility, tint, volume, a
// specular rim, pointer light and a soft drop shadow. v_local is the
// plate-local position in node units.
// Output is premultiplied: blend with GL_ONE, GL_ONE_MINUS_SRC_ALPHA.
// u_state.y = 1 draws the simulated material (no copy bound).
// u_shape.w = 0 draws a rounded-box/capsule/circle glass plate.
// u_shape.w = 1 draws a recessed well (list frames, insets, inputs, grooves):
//   no copy, a shade, an inner shadow under the lit edges and a hairline on
//   the far ones.
// u_shape.w = 2 draws a contour-masked Liquid Glass UI sprite using u_spriteTex
//   (unit 2): refracts the backdrop inside the sprite's exact silhouette,
//   builds a curved bezel & specular rim along its contour, and according to
//   u_spriteOpts.w preserves baked inner icons (0), baked tab labels (1),
//   or renders pure frosted panel-matching list chrome (2).
// u_shape.w = 3 (circle) / 4 (tile) draws a geometric glass plate over a GD
//   icon button's art box and keeps only its baked icon: the body (found by
//   hue, so its shading bands go too), outline ring and baked shadow give
//   way to the glass. u_spriteOpts: x GD colours, z premultiplied, w second
//   body hue (main menu crosses) or -1.
// u_shadow.w > 0 draws a vector line icon on a button (see glyphDistance).
// u_finish and u_pointer at zero reproduce the plain v5 material.
#ifdef GL_ES
#ifdef GL_FRAGMENT_PRECISION_HIGH
precision highp float;
#define GLASS_P highp
#else
precision mediump float;
#define GLASS_P mediump
#endif
varying lowp vec4 v_fragmentColor;
#else
#define GLASS_P
varying vec4 v_fragmentColor;
#endif
varying GLASS_P vec2 v_local;

uniform sampler2D u_texture;   // sharp framebuffer copy (unit 0)
uniform sampler2D u_blurTex;   // blurred copy (unit 1)
uniform sampler2D u_spriteTex; // UI button sprite atlas/texture (unit 2, mode 2)
uniform vec2 u_size;           // plate size, node units
uniform vec4 u_shape;          // radius, bevel width, framebuffer px per unit, mode (0 glass, 1 well, 2 sprite)
uniform vec2 u_fbOrigin;       // framebuffer px of local (0, 0)
uniform vec2 u_fbAxisX;        // framebuffer px per local unit along x
uniform vec2 u_fbAxisY;        // framebuffer px per local unit along y
uniform vec4 u_sharpMap;       // xy: framebuffer px of texel 0, zw: 1 / texture size
uniform vec4 u_sharpClamp;     // uv min (xy) and max (zw) of this capture
uniform vec4 u_blurMap;        // xy: region origin, zw: framebuffer px -> uv
uniform vec4 u_blurClamp;      // uv min (xy) and max (zw) of the blurred content
uniform vec4 u_tint;           // rgb tint, amount
uniform vec4 u_material;       // frost, bezel thickness (units), dispersion, vibrancy
uniform vec4 u_light;          // light direction xy, rim glow, specular
uniform vec4 u_shadow;         // y offset (units), softness (units), strength, icon
uniform vec4 u_state;          // press lift, simulated, brightness, well shade
uniform vec4 u_finish;         // volume sheen, luminosity tint share, legibility, dither
uniform vec4 u_pointer;        // xy: pointer in plate units, z: hover light, w: press bloom
uniform vec4 u_spriteMap0;     // xy: uv origin at local (0,0), zw: uv axisX across [0,1]
uniform vec4 u_spriteMap1;     // xy: uv axisY across [0,1], zw: unused
uniform vec4 u_spriteOpts;     // x: coloredSprite (0/1), y: iconStrength, z: premultipliedAlpha (0/1), w: style (0 iconBtn, 1 tab, 2 chrome); modes 3/4 see above

const vec3 kLuma = vec3(0.299, 0.587, 0.114);

float roundedBox(vec2 p, vec2 halfSize, float radius) {
    vec2 q = abs(p) - halfSize + vec2(radius);
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radius;
}

// Outward normal of the rounded box.
vec2 boxNormal(vec2 p, vec2 halfSize, float radius) {
    vec2 q = abs(p) - halfSize + vec2(radius);
    vec2 side = vec2(p.x < 0.0 ? -1.0 : 1.0, p.y < 0.0 ? -1.0 : 1.0);
    if (q.x > 0.0 && q.y > 0.0) return normalize(q) * side;
    if (q.x > q.y) return vec2(side.x, 0.0);
    return vec2(0.0, side.y);
}

float segment(vec2 p, vec2 a, vec2 b) {
    vec2 pa = p - a;
    vec2 ba = b - a;
    float h = clamp(dot(pa, ba) / dot(ba, ba), 0.0, 1.0);
    return length(pa - ba * h);
}

// Signed distance to a triangle (after Inigo Quilez).
float triangle(vec2 p, vec2 p0, vec2 p1, vec2 p2) {
    vec2 e0 = p1 - p0;
    vec2 e1 = p2 - p1;
    vec2 e2 = p0 - p2;
    vec2 v0 = p - p0;
    vec2 v1 = p - p1;
    vec2 v2 = p - p2;
    vec2 q0 = v0 - e0 * clamp(dot(v0, e0) / dot(e0, e0), 0.0, 1.0);
    vec2 q1 = v1 - e1 * clamp(dot(v1, e1) / dot(e1, e1), 0.0, 1.0);
    vec2 q2 = v2 - e2 * clamp(dot(v2, e2) / dot(e2, e2), 0.0, 1.0);
    float s = sign(e0.x * e2.y - e0.y * e2.x);
    vec2 d = min(min(vec2(dot(q0, q0), s * (v0.x * e0.y - v0.y * e0.x)),
                     vec2(dot(q1, q1), s * (v1.x * e1.y - v1.y * e1.x))),
                     vec2(dot(q2, q2), s * (v2.x * e2.y - v2.y * e2.x)));
    return -sqrt(d.x) * sign(d.y);
}

// Line icons for utility buttons, in units of the button radius:
// 1 close, 2 refresh, 3 chevron left, 4 chevron right, 5 check, 6 info,
// 7 plus, 8 minus, 9 play, 10 stop, 11 download. Strokes have round caps.
float glyphDistance(vec2 g, float icon) {
    float stroke = 0.082;
    if (icon < 1.5) {
        float a = 0.27;
        return min(segment(g, vec2(-a, -a), vec2(a, a)), segment(g, vec2(-a, a), vec2(a, -a))) - stroke;
    }
    if (icon < 2.5) {
        // Open ring with the gap at the top right and the head on its lower end.
        float r = 0.36;
        float gapCenter = 0.785398;
        float gapHalf = 0.55;
        float rel = abs(mod(atan(g.y, g.x) - gapCenter + 3.141593, 6.283185) - 3.141593);
        float ring;
        if (rel > gapHalf) {
            ring = abs(length(g) - r);
        } else {
            vec2 e0 = r * vec2(cos(gapCenter - gapHalf), sin(gapCenter - gapHalf));
            vec2 e1 = r * vec2(cos(gapCenter + gapHalf), sin(gapCenter + gapHalf));
            ring = min(length(g - e0), length(g - e1));
        }
        float end = gapCenter - gapHalf;
        vec2 radial = vec2(cos(end), sin(end));
        vec2 along = vec2(-radial.y, radial.x);
        vec2 c = radial * r;
        float head = triangle(g, c + along * 0.21, c + radial * 0.18 - along * 0.03,
                              c - radial * 0.18 - along * 0.03);
        return min(ring - stroke, head - 0.02);
    }
    if (icon < 4.5) {
        // Chevrons point left; the right one is mirrored.
        vec2 q = vec2(icon < 3.5 ? g.x : -g.x, g.y);
        vec2 apex = vec2(-0.13, 0.0);
        return min(segment(q, apex, vec2(0.13, 0.32)), segment(q, apex, vec2(0.13, -0.32))) - stroke * 1.05;
    }
    if (icon < 5.5) {
        // Checkmark.
        float a = segment(g, vec2(-0.30, 0.0), vec2(-0.08, -0.24));
        float b = segment(g, vec2(-0.08, -0.24), vec2(0.32, 0.24));
        return min(a, b) - stroke * 1.1;
    }
    if (icon < 6.5) {
        // Info "i".
        float stem = segment(g, vec2(0.0, -0.30), vec2(0.0, 0.04)) - stroke;
        float dotD = length(g - vec2(0.0, 0.27)) - stroke * 1.25;
        return min(stem, dotD);
    }
    if (icon < 7.5) {
        // Plus "+".
        float h = segment(g, vec2(-0.30, 0.0), vec2(0.30, 0.0));
        float v = segment(g, vec2(0.0, -0.30), vec2(0.0, 0.30));
        return min(h, v) - stroke;
    }
    if (icon < 8.5) {
        // Minus "-".
        return segment(g, vec2(-0.30, 0.0), vec2(0.30, 0.0)) - stroke;
    }
    if (icon < 9.5) {
        // Play triangle, nudged right to sit at its optical centre.
        return triangle(g, vec2(-0.17, -0.28), vec2(-0.17, 0.28), vec2(0.31, 0.0)) - 0.05;
    }
    if (icon < 10.5) {
        // Stop rounded square.
        return roundedBox(g, vec2(0.23, 0.23), 0.08);
    }
    // Download arrow + tray.
    float shaft = segment(g, vec2(0.0, 0.32), vec2(0.0, -0.12));
    float leftArm = segment(g, vec2(-0.20, 0.06), vec2(0.0, -0.14));
    float rightArm = segment(g, vec2(0.20, 0.06), vec2(0.0, -0.14));
    float tray = segment(g, vec2(-0.28, -0.32), vec2(0.28, -0.32));
    return min(min(shaft, min(leftArm, rightArm)), tray) - stroke * 0.92;
}

// Recessed well, premultiplied: a tinted shade, an inner shadow under the
// edges that face the light (the lip blocks it) and a hairline where the
// far edges catch it.
vec4 well(vec2 p, vec2 halfSize, float radius, float d, float onePx) {
    vec2 n = boxNormal(p, halfSize, radius);
    float depth = max(-d, 0.0);
    float facing = dot(n, u_light.xy);
    float lip = exp(-depth / max(u_shadow.y, onePx));
    float shade = clamp(u_shadow.z * lip * (0.35 + 0.65 * max(facing, 0.0)), 0.0, 1.0);
    float edgeLine = exp(-depth / (1.25 * onePx));
    float catchLight = pow(max(-facing, 0.0), 1.5);
    float hairline = clamp(edgeLine * (0.1 + 0.4 * catchLight) * (0.4 + 0.6 * u_light.z), 0.0, 1.0);
    float fill = clamp(u_state.w, 0.0, 1.0);
    vec3 rgb = u_tint.rgb * (0.1 * fill);
    float alpha = fill;
    rgb *= 1.0 - shade;
    alpha = shade + alpha * (1.0 - shade);
    rgb = vec3(hairline) + rgb * (1.0 - hairline);
    alpha = hairline + alpha * (1.0 - hairline);
    return vec4(rgb, alpha);
}

vec3 backdrop(vec2 local, float frost) {
    vec2 fb = u_fbOrigin + local.x * u_fbAxisX + local.y * u_fbAxisY;
    vec2 blurUv = clamp((fb - u_blurMap.xy) * u_blurMap.zw, u_blurClamp.xy, u_blurClamp.zw);
    vec3 soft = texture2D(u_blurTex, blurUv).rgb;
    if (frost >= 0.999) return soft;
    vec2 sharpUv = clamp((fb - u_sharpMap.xy) * u_sharpMap.zw, u_sharpClamp.xy, u_sharpClamp.zw);
    return mix(texture2D(u_texture, sharpUv).rgb, soft, frost);
}

// Inward shift (node units) of a vertical ray refracted by the bezel at
// fraction x (0 = outer edge, 1 = flat top). A convex surface keeps the
// sampled point inside the shape, so the copy needs no extra margin.
// Algebraic form of h * t * tan(i - asin(sin(i) / ior)) with tan(i) = slope:
// no pow/atan/asin/tan per pixel.
float lensShift(float x, float thickness, float bevel) {
    float e = 1.0 - x;
    float e2 = e * e;
    float base = max(1.0 - e2 * e2, 1.0e-4);
    float height = sqrt(sqrt(base));
    float slope = e2 * e * (height / base) * thickness / bevel;
    float sinI = slope * inversesqrt(1.0 + slope * slope);
    float sinR = sinI * (1.0 / 1.5);
    float tanR = sinR * inversesqrt(max(1.0 - sinR * sinR, 1.0e-6));
    return height * thickness * (slope - tanR) / (1.0 + slope * tanR);
}

// The refracted backdrop at `local`. Dispersion scales the green shift for
// red and blue (IOR 1.5 -/+ 0.05 bends 6.5 % less / more at every angle).
vec3 refractedBackdrop(vec2 local, vec2 n, float x, float bevel) {
    float frost = u_material.x;
    float thickness = u_material.y;
    if (x >= 1.0 || thickness <= 0.0) return backdrop(local, frost);
    float shiftG = lensShift(x, thickness, bevel);
    if (u_material.z > 0.0) {
        float split = 0.065 * u_material.z;
        return vec3(backdrop(local - n * (shiftG * (1.0 - split)), frost).r,
                    backdrop(local - n * shiftG, frost).g,
                    backdrop(local - n * (shiftG * (1.0 + split)), frost).b);
    }
    return backdrop(local - n * shiftG, frost);
}

// Vibrancy keeps colours alive through the frost; legibility then folds
// bright backdrops down so GD's white labels keep their contrast; the tint
// finally colours the glass. u_finish.y blends from a flat tint to a
// luminosity tint that keeps the backdrop's light and shade under the hue,
// so a red skin stays red over a blue menu.
vec3 grade(vec3 color, float tintBoost) {
    float luma = dot(color, kLuma);
    color = clamp(mix(vec3(luma), color, u_material.w), 0.0, 1.0);
    luma = dot(color, kLuma);
    float knee = 0.56;
    float folded = luma > knee ? knee + (luma - knee) * 0.38 : luma;
    color *= mix(1.0, folded / max(luma, 1.0e-3), u_finish.z);
    luma = dot(color, kLuma);
    float amount = clamp(u_tint.a + tintBoost, 0.0, 1.0);
    // a luminosity tint is a coloured filter: the backdrop's own hue goes
    // entirely, or blue menus would turn every red skin mauve.
    float tintLuma = dot(u_tint.rgb, kLuma);
    vec3 vivid = clamp(vec3(tintLuma) + (u_tint.rgb - vec3(tintLuma)) * (1.0 + 0.3 * u_finish.y), 0.0, 1.0);
    vec3 luminous = vivid * (0.66 + 0.58 * luma);
    vec3 target = mix(u_tint.rgb, luminous, u_finish.y);
    vec3 base = mix(color, vec3(luma), u_finish.y);
    return mix(base, target, amount);
}

// Pointer light for buttons: a soft glow that follows the cursor while it
// hovers and a bloom that spreads from the press point, lighting the rim
// it reaches first. Screen-blended so dark glass lights up and bright glass
// never clips.
vec3 pointerLight(vec3 color, vec2 local, float unit, float edge) {
    float hover = u_pointer.z;
    float bloom = max(u_pointer.w, 0.0);
    if (hover <= 0.001 && bloom <= 0.001) return color;
    vec2 to = local - u_pointer.xy;
    float dist2 = dot(to, to);
    float hoverR = unit * 1.6;
    float hoverGlow = hover * exp(-dist2 / (hoverR * hoverR));
    float bloomR = unit * (0.9 + 1.5 * min(bloom, 1.0));
    float bloomGlow = bloom * exp(-dist2 / (bloomR * bloomR));
    vec3 hoverHue = mix(vec3(1.0), u_tint.rgb, 0.2);
    vec3 bloomHue = mix(vec3(1.0), u_tint.rgb, 0.45);
    vec3 light = hoverHue * (hoverGlow * (0.26 + 0.80 * edge)) + bloomHue * (bloomGlow * (0.26 + 0.55 * edge));
    return color + (vec3(1.0) - color) * clamp(light, 0.0, 0.85);
}

// Interleaved gradient noise: breaks 8-bit banding in the smooth blur.
float dither() {
    return fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) - 0.5;
}

vec4 sampleSprite(vec2 t) {
    if (t.x < 0.0 || t.x > 1.0 || t.y < 0.0 || t.y > 1.0) return vec4(0.0);
    vec2 uv = u_spriteMap0.xy + t.x * u_spriteMap0.zw + t.y * u_spriteMap1.xy;
    return texture2D(u_spriteTex, uv);
}

vec3 decodeSpriteRgb(vec4 sp) {
    return u_spriteOpts.z > 0.5 ? clamp(sp.rgb / max(sp.a, 0.01), 0.0, 1.0) : sp.rgb;
}

float spriteSat(vec3 c) {
    float hi = max(c.r, max(c.g, c.b));
    float lo = min(c.r, min(c.g, c.b));
    return (hi - lo) / max(hi, 1.0e-3);
}

// Hue in [0, 1) and the circular distance between two hues.
float hueOf(vec3 c) {
    float hi = max(c.r, max(c.g, c.b));
    float lo = min(c.r, min(c.g, c.b));
    float d = max(hi - lo, 1.0e-4);
    float h;
    if (hi == c.r) h = (c.g - c.b) / d;
    else if (hi == c.g) h = (c.b - c.r) / d + 2.0;
    else h = (c.r - c.g) / d + 4.0;
    return fract(h / 6.0 + 1.0);
}

float hueDistance(float a, float b) {
    float d = abs(a - b);
    return min(d, 1.0 - d);
}

// GD bakes a soft drop shadow into its button art: translucent black below
// and right of the shape. Only the solid art is glass.
float solidAlpha(vec4 s) {
    return smoothstep(0.42, 0.62, s.a);
}

// Probe an interior-perimeter point for button body fill color estimation.
// Returns vec4(rgb, valid) where valid is 1.0 for saturated/midtone body pixels
// and 0.0 for transparent, white highlight ring, or black border pixels.
vec4 probeBodySample(vec2 p) {
    vec4 s = sampleSprite(p);
    if (s.a <= 0.5) return vec4(0.0);
    vec3 rgb = decodeSpriteRgb(s);
    float luma = dot(rgb, kLuma);
    float sat = spriteSat(rgb);
    if (luma < 0.16) return vec4(0.0);
    if (luma > 0.88 && sat < 0.16) return vec4(0.0);
    return vec4(rgb, 1.0);
}

// The closest-matching pair of valid body probes, averaged.
void pickBody(vec4 a, vec4 b, inout vec3 bodyRef, inout float bestScore, inout float hasBody) {
    if (a.a > 0.5 && b.a > 0.5) {
        float d = length(a.rgb - b.rgb);
        if (d < bestScore) {
            bestScore = d;
            bodyRef = 0.5 * (a.rgb + b.rgb);
            hasBody = 1.0;
        }
    }
}

// Contour-masked Liquid Glass for baked GD UI sprite buttons, tabs, and list chrome.
// Refracts the live backdrop inside the sprite's silhouette, builds a smooth
// glass bezel & specular rim along its contour, and keeps baked icons or
// baked tab labels crisp and legible.
vec4 renderSpriteGlass(float onePx) {
    vec2 invSize = 1.0 / max(u_size, vec2(1.0));
    vec2 t = v_local * invSize;
    vec4 sp = sampleSprite(t);
    float solid = solidAlpha(sp);

    // Soft drop shadow cast just below the sprite silhouette, plus the art's
    // own baked shadow, kept as a shadow.
    vec2 shOff = vec2(0.0, u_shadow.x * invSize.y);
    float shR = max(u_shadow.y * 0.45, onePx);
    vec2 shStep = vec2(shR) * invSize;
    float shA = solidAlpha(sampleSprite(t + shOff)) * 0.4
              + solidAlpha(sampleSprite(t + shOff + vec2(shStep.x, 0.0))) * 0.15
              + solidAlpha(sampleSprite(t + shOff - vec2(shStep.x, 0.0))) * 0.15
              + solidAlpha(sampleSprite(t + shOff + vec2(0.0, shStep.y))) * 0.15
              + solidAlpha(sampleSprite(t + shOff - vec2(0.0, shStep.y))) * 0.15;
    float shadow = max(u_shadow.z * shA, sp.a * (1.0 - solid) * 0.55);
    if (solid <= 0.02) {
        if (shadow <= 0.003) discard;
        return vec4(0.0, 0.0, 0.0, shadow) * v_fragmentColor.a;
    }

    float bevel = max(u_shape.y, 2.0 * onePx);
    vec2 rEdge = vec2(max(1.75 * onePx, 0.025 * min(u_size.x, u_size.y))) * invSize;
    vec2 rBevel = vec2(bevel * 0.65) * invSize;

    // 8-direction samples of the solid art for a smooth contour normal and bezel profile.
    float aE  = solidAlpha(sampleSprite(t + vec2( rEdge.x, 0.0)));
    float aW  = solidAlpha(sampleSprite(t + vec2(-rEdge.x, 0.0)));
    float aN  = solidAlpha(sampleSprite(t + vec2(0.0,  rEdge.y)));
    float aS  = solidAlpha(sampleSprite(t + vec2(0.0, -rEdge.y)));
    float aNE = solidAlpha(sampleSprite(t + vec2( rBevel.x,  rBevel.y) * 0.7071));
    float aNW = solidAlpha(sampleSprite(t + vec2(-rBevel.x,  rBevel.y) * 0.7071));
    float aSE = solidAlpha(sampleSprite(t + vec2( rBevel.x, -rBevel.y) * 0.7071));
    float aSW = solidAlpha(sampleSprite(t + vec2(-rBevel.x, -rBevel.y) * 0.7071));

    vec2 grad = vec2((aW - aE) + 0.55 * (aNW + aSW - aNE - aSE),
                     (aS - aN) + 0.55 * (aSW + aSE - aNW - aNE));
    float gLen = length(grad);
    vec2 fallbackN = normalize(t - vec2(0.5) + vec2(1.0e-4, 0.0));
    vec2 n = gLen > 0.02 ? (grad / gLen) : fallbackN;

    float rimOuter = clamp(1.0 - 0.25 * (aE + aW + aN + aS), 0.0, 1.0);
    float rimBezel = clamp(1.0 - 0.125 * (aE + aW + aN + aS + aNE + aNW + aSE + aSW), 0.0, 1.0);
    float x = clamp(1.0 - rimBezel, 0.0, 1.0);

    vec3 srgb = decodeSpriteRgb(sp);
    float sLuma = dot(srgb, kLuma);
    float sSat = spriteSat(srgb);

    vec3 glass;
    if (u_state.y > 0.5) {
        float shade = clamp(t.y, 0.0, 1.0);
        vec3 baseTint = u_spriteOpts.x > 0.5 ? mix(u_tint.rgb, srgb, 0.45) : u_tint.rgb;
        glass = mix(baseTint * 0.34, baseTint * 0.68, shade);
    } else {
        glass = refractedBackdrop(v_local, n, x, bevel);
        float luma = dot(glass, kLuma);
        glass = clamp(mix(vec3(luma), glass, u_material.w), 0.0, 1.0);
        float tintShare = u_spriteOpts.w > 1.5
            ? u_tint.a
            : (u_spriteOpts.w > 0.5 ? u_tint.a * 0.88 : u_tint.a * (u_spriteOpts.x > 0.5 ? 0.38 : 0.88));
        glass = mix(glass, u_tint.rgb, tintShare);
    }

    vec3 artColor = srgb;
    float artMix = 0.0;

    if (u_spriteOpts.w <= 1.5) {
        // Both icon buttons and tabs keep outer border clean and free of thick black outlines.
        float interior = 1.0 - smoothstep(0.22, 0.56, rimBezel);
        float whiteGlyph = smoothstep(0.56, 0.84, sLuma) * (1.0 - smoothstep(0.24, 0.58, sSat));
        float darkLine = 1.0 - smoothstep(0.08, 0.25, sLuma);

        if (u_spriteOpts.w > 0.5) {
            // Mode Tab: suppress brown/flat tab fill completely; keep crisp white label & inner outline.
            float whiteText = whiteGlyph * interior;
            float darkInk = darkLine * interior;
            artColor = mix(vec3(0.06, 0.08, 0.14), srgb, smoothstep(0.22, 0.60, sLuma));
            artMix = clamp(max(whiteText * 0.94, darkInk * 0.62) * u_spriteOpts.y, 0.0, 0.95);
        } else {
            // Mode IconButton: estimate body fill from perimeter ring so inner colored or white
            // icons stand out clearly while body fill & outer rings yield to Liquid Glass.
            vec4 b0 = probeBodySample(vec2(0.15, 0.50));
            vec4 b1 = probeBodySample(vec2(0.85, 0.50));
            vec4 b2 = probeBodySample(vec2(0.50, 0.15));
            vec4 b3 = probeBodySample(vec2(0.50, 0.85));

            vec3 bodyRef = vec3(0.0);
            float bestScore = 1.0e6;
            float hasBody = 0.0;
            pickBody(b0, b1, bodyRef, bestScore, hasBody);
            pickBody(b0, b2, bodyRef, bestScore, hasBody);
            pickBody(b0, b3, bodyRef, bestScore, hasBody);
            pickBody(b1, b2, bodyRef, bestScore, hasBody);
            pickBody(b1, b3, bodyRef, bestScore, hasBody);
            pickBody(b2, b3, bodyRef, bestScore, hasBody);
            if (hasBody < 0.5) {
                if (b0.a > 0.5) { bodyRef = b0.rgb; hasBody = 1.0; }
                else if (b1.a > 0.5) { bodyRef = b1.rgb; hasBody = 1.0; }
                else if (b2.a > 0.5) { bodyRef = b2.rgb; hasBody = 1.0; }
                else if (b3.a > 0.5) { bodyRef = b3.rgb; hasBody = 1.0; }
            }

            float diffMask = 0.0;
            if (hasBody > 0.5) {
                float refLuma = dot(bodyRef, kLuma);
                vec3 chromaS = srgb - vec3(sLuma);
                vec3 chromaR = bodyRef - vec3(refLuma);
                float bodyDist = length(chromaS - chromaR) * 1.65 + 0.45 * abs(sLuma - refLuma);
                diffMask = smoothstep(0.16, 0.36, bodyDist);
                // lighter and darker bands of the body's own hue are body too.
                float sameHue = 1.0 - smoothstep(0.045, 0.08, hueDistance(hueOf(srgb), hueOf(bodyRef)));
                diffMask *= 1.0 - sameHue * smoothstep(0.22, 0.38, sSat) * smoothstep(0.22, 0.38, spriteSat(bodyRef));
            }

            // Exclude outer cartoon rings/borders so the glass specular rim draws cleanly.
            float innerZone = 1.0 - smoothstep(0.14, 0.42, rimBezel);
            float outerRing = smoothstep(0.10, 0.42, rimBezel);
            float iconMask = max(innerZone * diffMask, interior * max(whiteGlyph, darkLine * 0.85));

            float bodyShare = (u_spriteOpts.x > 0.5 ? 0.24 : 0.0) * (1.0 - outerRing * 0.90) * (1.0 - darkLine * 0.70);
            artMix = clamp(max(bodyShare, iconMask * 0.93) * u_spriteOpts.y, 0.0, 0.94);
        }
    }

    vec3 color = mix(glass, artColor, artMix);
    color *= u_state.z;
    color += vec3(0.10) * u_state.x;
    color += vec3(0.07) * rimBezel * rimBezel * u_light.z;

    float facing = dot(n, u_light.xy);
    float lit = pow(max(facing, 0.0), 1.5) + 0.6 * pow(max(-facing, 0.0), 1.5);
    float edgeGlow = rimBezel * rimBezel;
    color += vec3((rimOuter * 0.82 + edgeGlow * 0.24) * lit * u_light.w + rimOuter * 0.12 * u_light.z);
    color = clamp(color, 0.0, 1.0);
    color = pointerLight(color, v_local, 0.5 * min(u_size.x, u_size.y), rimOuter);
    color += u_finish.w * dither();

    float body = u_state.y > 0.5 ? 0.88 : 1.0;
    float alpha = solid * body;
    return vec4(color * alpha, alpha + shadow * (1.0 - alpha)) * v_fragmentColor.a;
}

// A saturated mid-tone probe of the button body: rgb and hue, or w = -1.
vec4 bodyProbe(vec2 t) {
    vec4 s = sampleSprite(t);
    if (s.a < 0.5) return vec4(0.0, 0.0, 0.0, -1.0);
    vec3 c = decodeSpriteRgb(s);
    if (spriteSat(c) < 0.3 || dot(c, kLuma) < 0.12) return vec4(0.0, 0.0, 0.0, -1.0);
    return vec4(c, hueOf(c));
}

void agreeOnBody(vec4 a, vec4 b, inout vec4 best, inout float bestDistance) {
    if (a.w < 0.0 || b.w < 0.0) return;
    float d = hueDistance(a.w, b.w);
    if (d < bestDistance) {
        bestDistance = d;
        best = vec4(0.5 * (a.rgb + b.rgb), a.w);
    }
}

// The body colour and hue: the two of four probes, inside the outline ring,
// that agree best. GD's green when the art has no clear body.
vec4 iconBody(float tile) {
    vec4 p0, p1, p2, p3;
    if (tile > 0.5) {
        p0 = bodyProbe(vec2(0.09, 0.09));
        p1 = bodyProbe(vec2(0.91, 0.09));
        p2 = bodyProbe(vec2(0.09, 0.91));
        p3 = bodyProbe(vec2(0.91, 0.91));
    } else {
        p0 = bodyProbe(vec2(0.16, 0.5));
        p1 = bodyProbe(vec2(0.84, 0.5));
        p2 = bodyProbe(vec2(0.5, 0.84));
        p3 = bodyProbe(vec2(0.5, 0.16));
    }
    vec4 best = vec4(0.55, 0.95, 0.24, 0.264);
    float bestDistance = 0.07;
    agreeOnBody(p0, p1, best, bestDistance);
    agreeOnBody(p0, p2, best, bestDistance);
    agreeOnBody(p0, p3, best, bestDistance);
    agreeOnBody(p1, p2, best, bestDistance);
    agreeOnBody(p1, p3, best, bestDistance);
    agreeOnBody(p2, p3, best, bestDistance);
    return best;
}

// How much a sprite texel belongs to the body: its hue, at any shade.
float bodyShare(vec4 s, float hue) {
    vec3 c = decodeSpriteRgb(s);
    float sat = spriteSat(c);
    float h = hueOf(c);
    float near = 1.0 - smoothstep(0.045, 0.08, hueDistance(h, hue));
    if (u_spriteOpts.w >= 0.0) near = max(near, 1.0 - smoothstep(0.045, 0.08, hueDistance(h, u_spriteOpts.w)));
    return near * smoothstep(0.22, 0.38, sat) * smoothstep(0.05, 0.12, dot(c, kLuma)) * step(0.5, s.a);
}

// The baked icon of a GD icon button: rgb (straight) and coverage.
vec4 iconLayer(vec2 t, float tile, float hue) {
    vec4 s = sampleSprite(t);
    if (s.a < 0.02) return vec4(0.0);
    vec3 c = decodeSpriteRgb(s);
    // the outline and white ring belong to the glass rim.
    vec2 q = abs(t - vec2(0.5));
    float edge = tile > 0.5 ? max(q.x, q.y) - 0.445 : length(t - vec2(0.5)) - 0.40;
    float inner = 1.0 - smoothstep(-0.02, 0.0, edge);
    if (inner <= 0.0) return vec4(0.0);
    float body = bodyShare(s, hue);
    // dark lines that only separate body blocks (the crosses) have body on
    // both sides and go with it; an icon's own outline borders the icon on
    // one side and stays.
    float dark = 1.0 - smoothstep(0.10, 0.22, dot(c, kLuma));
    if (dark > 0.01) {
        float r = 0.035;
        float across = bodyShare(sampleSprite(t + vec2(r, 0.0)), hue) *
                       bodyShare(sampleSprite(t - vec2(r, 0.0)), hue);
        float along = bodyShare(sampleSprite(t + vec2(0.0, r)), hue) *
                      bodyShare(sampleSprite(t - vec2(0.0, r)), hue);
        // junctions where two separators meet only see body diagonally.
        float d = r * 0.8;
        float rising = bodyShare(sampleSprite(t + vec2(d, d)), hue) *
                       bodyShare(sampleSprite(t - vec2(d, d)), hue);
        float falling = bodyShare(sampleSprite(t + vec2(d, -d)), hue) *
                        bodyShare(sampleSprite(t - vec2(d, -d)), hue);
        float split = max(max(across, along), max(rising, falling));
        body = max(body, dark * smoothstep(0.35, 0.75, split));
    }
    return vec4(c, (1.0 - body) * inner * smoothstep(0.02, 0.5, s.a));
}

void main() {
    vec2 halfSize = u_size * 0.5;
    vec2 p = v_local - halfSize;
    float onePx = 1.0 / max(u_shape.z, 1.0e-3);

    if (u_shape.w > 1.5 && u_shape.w < 2.5) {
        gl_FragColor = renderSpriteGlass(onePx);
        return;
    }

    float radius = min(u_shape.x, min(halfSize.x, halfSize.y));
    float d = roundedBox(p, halfSize, radius);
    float cover = clamp(0.5 - d / onePx, 0.0, 1.0);

    if (u_shape.w > 0.5 && u_shape.w < 1.5) {
        if (cover <= 0.0) discard;
        gl_FragColor = well(p, halfSize, radius, d, onePx) * cover * v_fragmentColor.a;
        return;
    }

    // Soft drop shadow, slightly below the plate. A pressed button rises
    // towards the light, so its shadow spreads and deepens a little.
    float lift = clamp(u_pointer.w, 0.0, 1.0);
    float shadowSoft = max(u_shadow.y * (1.0 + 0.35 * lift), onePx);
    float shadowD = roundedBox(p + vec2(0.0, u_shadow.x * (1.0 + 0.5 * lift)), halfSize, radius);
    float fall = clamp(shadowD / shadowSoft, 0.0, 1.0);
    float shadow = u_shadow.z * (1.0 + 0.3 * lift) * (1.0 - fall) * (1.0 - fall);
    if (cover <= 0.0) {
        if (shadow <= 0.003) discard;
        gl_FragColor = vec4(0.0, 0.0, 0.0, shadow) * v_fragmentColor.a;
        return;
    }

    vec2 n = boxNormal(p, halfSize, radius);

    float depth = max(-d, 0.0);
    float bevel = max(u_shape.y, onePx);
    float x = clamp(depth / bevel, 0.0, 1.0);
    float rimBand = 1.0 - x;
    float unit = max(min(halfSize.x, halfSize.y), onePx);

    vec3 color;
    if (u_state.y > 0.5) {
        float shade = clamp(v_local.y / max(u_size.y, 1.0), 0.0, 1.0);
        color = mix(u_tint.rgb * 0.34, u_tint.rgb * 0.68, shade);
    } else {
        color = grade(refractedBackdrop(v_local, n, x, bevel), 0.12 * lift);
    }

    color *= u_state.z;
    color += vec3(0.10) * u_state.x;

    // Volume: a thick lens gathers light under its top face and lets the
    // bottom fall into a gentle shade.
    if (u_finish.x > 0.0) {
        float vy = clamp(v_local.y / max(u_size.y, 1.0), 0.0, 1.0);
        color *= 1.0 - u_finish.x * 0.10 * (1.0 - vy) * (1.0 - vy);
        color += (vec3(1.0) - color) * (u_finish.x * 0.16 * vy * vy * vy);
    }

    // Light scattered inside the bezel brightens the rim a little.
    color += vec3(0.07) * rimBand * rimBand * rimBand * u_light.z;

    // Specular rim: a hairline all around, a tight glint where the edge
    // faces the light and a weaker caustic on the opposite side, as on
    // real glass.
    float facing = dot(n, u_light.xy);
    float towards = max(facing, 0.0);
    float away = max(-facing, 0.0);
    float towards2 = towards * towards;
    float glint = towards2 * towards2 * towards2;
    float lit = towards * sqrt(towards) + 0.6 * away * sqrt(away) + u_finish.x * (0.9 * glint);
    float edgeLine = exp(-depth / (1.25 * onePx));
    float edgeGlow = rimBand * rimBand * rimBand;
    color += vec3((edgeLine * 0.85 + edgeGlow * 0.25) * lit * u_light.w + edgeLine * 0.10 * u_light.z);
    color = clamp(color, 0.0, 1.0);

    color = pointerLight(color, v_local, unit, max(edgeLine, edgeGlow * 0.6));

    // Icon plate: the GD button's own icon sits on the glass, crisp; with
    // GD colours the glass keeps a light wash of the body's colour.
    if (u_shape.w > 2.5) {
        float tile = u_shape.w > 3.5 ? 1.0 : 0.0;
        vec4 body = iconBody(tile);
        if (u_spriteOpts.x > 0.5 && u_state.y < 0.5) {
            float l = dot(color, kLuma);
            color = mix(color, body.rgb * (0.45 + 0.7 * l), 0.18);
        }
        vec4 icon = iconLayer(v_local / max(u_size, vec2(1.0)), tile, body.w);
        color = mix(color, icon.rgb * min(u_state.z, 1.0), icon.a * 0.98);
    }

    // Line icon of a utility button: white ink over a soft shadow that
    // falls below it, so it reads as etched into the glass on light and
    // dark backdrops alike.
    if (u_shadow.w > 0.5) {
        float gd = glyphDistance(p / unit, u_shadow.w) * unit;
        float ink = clamp(0.5 - gd / onePx, 0.0, 1.0);
        float halo = (1.0 - ink) * exp(-max(gd, 0.0) / (2.0 * onePx + 0.05 * unit));
        float sd = glyphDistance((p + vec2(0.0, 0.07 * unit)) / unit, u_shadow.w) * unit;
        float drop = (1.0 - ink) * clamp(1.0 - max(sd, 0.0) / (1.5 * onePx + 0.06 * unit), 0.0, 1.0);
        color = mix(color, color * 0.5, max(halo * 0.5, drop * 0.55));
        color = mix(color, vec3(min(u_state.z, 1.0)), ink * 0.96);
    }
    color = clamp(color, 0.0, 1.0);
    color += u_finish.w * dither();

    float body = u_state.y > 0.5 ? 0.86 : 1.0;
    float alpha = cover * body;
    gl_FragColor = vec4(color * alpha, alpha + shadow * (1.0 - alpha)) * v_fragmentColor.a;
}
