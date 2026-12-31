varying vec2 v_texCoord;

uniform sampler2D u_src;
uniform vec2 u_texel;
uniform float u_mode;

void main() {
    vec2 uv = v_texCoord;
    if (u_mode < 0.5) {
        // Mode 0: extract (luma, gradX, gradY, chroma) feature map from 4 diagonal taps
        // (cuts full-res texture reads in half vs separate central-difference fetches).
        vec3 c0 = texture2D(u_src, uv + vec2(-0.5, -0.5) * u_texel).rgb;
        vec3 c1 = texture2D(u_src, uv + vec2( 0.5, -0.5) * u_texel).rgb;
        vec3 c2 = texture2D(u_src, uv + vec2(-0.5,  0.5) * u_texel).rgb;
        vec3 c3 = texture2D(u_src, uv + vec2( 0.5,  0.5) * u_texel).rgb;
        vec3 c  = (c0 + c1 + c2 + c3) * 0.25;

        float l0 = fiLuma(c0);
        float l1 = fiLuma(c1);
        float l2 = fiLuma(c2);
        float l3 = fiLuma(c3);
        float l  = (l0 + l1 + l2 + l3) * 0.25;

        float gx = 0.5 + 0.5 * clamp(((l1 + l3) - (l0 + l2)) * 2.5, -1.0, 1.0);
        float gy = 0.5 + 0.5 * clamp(((l2 + l3) - (l0 + l1)) * 2.5, -1.0, 1.0);
        float ch = 0.5 + 0.5 * clamp((c.r - c.b) * 0.5 + 0.25 * (c.g - c.b), -1.0, 1.0);

        gl_FragColor = vec4(l, gx, gy, ch);
    } else {
        // Mode 1: 4-tap bilinear downsample of feature pyramid.
        vec4 s0 = texture2D(u_src, uv + vec2(-0.5, -0.5) * u_texel);
        vec4 s1 = texture2D(u_src, uv + vec2( 0.5, -0.5) * u_texel);
        vec4 s2 = texture2D(u_src, uv + vec2(-0.5,  0.5) * u_texel);
        vec4 s3 = texture2D(u_src, uv + vec2( 0.5,  0.5) * u_texel);
        gl_FragColor = (s0 + s1 + s2 + s3) * 0.25;
    }
}
