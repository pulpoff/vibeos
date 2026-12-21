#version 300 es
precision mediump float;
in vec2 v_uv;
in vec4 v_color;
uniform sampler2D u_tex;
uniform int u_mode;             // 0 the colour, 1 the texture's red as coverage, 2 the texture (premultiplied)
out vec4 o_color;
void main ()
{
    vec4 c = vec4 (v_color.rgb * v_color.a, v_color.a);
    if (u_mode == 1)
        c *= texture (u_tex, v_uv).r;
    else if (u_mode == 2)
        c = texture (u_tex, v_uv) * v_color.a;
    o_color = c;
}
