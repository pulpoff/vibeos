#version 300 es
precision highp float;
in vec3 v_color;
in vec3 v_world;
uniform sampler2D u_grain;
uniform float u_outline;
uniform vec3 u_paper;
uniform vec3 u_eye;
uniform vec2 u_haze;
out vec4 o_color;
void main ()
{
    vec3 c = v_color;
    if (u_outline <= 0.0) {
        float speck = texture (u_grain, gl_FragCoord.xy * (1.0 / 197.0)).g;
        c *= 0.97 + 0.05 * (speck - 0.5);
    }
    float d = distance (u_eye, v_world);
    c = mix (c, u_paper, smoothstep (u_haze.x, u_haze.y, d) * 0.55);
    o_color = vec4 (c, 1.0);
}
