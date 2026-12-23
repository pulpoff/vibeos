#version 300 es
precision mediump float;
in vec2 v_corner;
in float v_alpha;
uniform vec3 u_ink_color;
out vec4 o_color;
void main ()
{
    float a = v_alpha * (1.0 - smoothstep (0.55, 1.0, length (v_corner)));
    o_color = vec4 (u_ink_color * a, a);
}
