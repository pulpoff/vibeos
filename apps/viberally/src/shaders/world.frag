#version 300 es
precision highp float;
in vec4 v_color;
in vec3 v_world;
uniform sampler2D u_grain;
uniform vec3 u_paper;           // the haze far off is the paper's colour
uniform vec3 u_eye;
uniform vec2 u_haze;            // from, to (units)
uniform float u_ink;            // 1: the ink pass, alpha is alpha
out vec4 o_color;
void main ()
{
    vec3 c = v_color.rgb;
    float a = 1.0;
    float material = floor (v_color.a * 255.0 + 0.5);
    if (u_ink > 0.5) {
        a = v_color.a;
    } else if (material == 1.0) {
        // water: hatching on the diagonal, as engravers drew the sea
        float h = fract ((v_world.x + v_world.z) * 0.42);
        float line = smoothstep (0.0, 0.07, h) * (1.0 - smoothstep (0.13, 0.2, h));
        c = mix (c, c * 0.84, line);
    } else if (material == 3.0) {
        // a ramp's boards: lines across the slope
        float h = fract (v_world.y * 3.2);
        c *= 1.0 - 0.08 * step (0.82, h);
    }
    if (material != 2.0 || u_ink > 0.5) {
        float fibre = texture (u_grain, v_world.xz * 0.043).r;
        float speck = texture (u_grain, gl_FragCoord.xy * (1.0 / 197.0)).g;
        c *= 0.955 + 0.07 * fibre + 0.035 * (speck - 0.5);
    }
    float d = distance (u_eye, v_world);
    c = mix (c, u_paper, smoothstep (u_haze.x, u_haze.y, d) * 0.55);
    o_color = vec4 (c * a, a);
}
