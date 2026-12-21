#version 300 es
// Trees, houses, pins and cars: a mesh drawn once per instance. A vertex's part says where its colour comes from:
// 0 its own, 1 the instance's first colour, 2 its second, 3 the first a shade darker, 4 the first unshaded, 5 the first a
// shade lighter. With u_outline > 0 the mesh is pushed out along its corner directions by that many units and drawn
// back faces only, in ink: the inked outline. With u_sway > 0 its upper part sways in the wind (trees, grass).
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec3 a_normal;
layout(location = 2) in vec3 a_ext;
layout(location = 3) in vec4 a_color;
layout(location = 4) in float a_part;
layout(location = 5) in vec3 i_offset;
layout(location = 6) in vec3 i_rot;     // yaw (about y), pitch, roll
layout(location = 7) in vec3 i_scale;
layout(location = 8) in vec4 i_col_a;
layout(location = 9) in vec4 i_col_b;
uniform mat4 u_vp;
uniform float u_outline;
uniform vec3 u_light;
uniform vec3 u_ink_color;
uniform float u_time;
uniform float u_sway;
out vec3 v_color;
out vec3 v_world;

mat3 rotation (vec3 r)
{
    float cy = cos (r.x), sy = sin (r.x), cp = cos (r.y), sp = sin (r.y), cr = cos (r.z), sr = sin (r.z);
    // yaw: the heading (cos, sin) in x, z is the mesh's +x
    mat3 yaw = mat3 (cy, 0.0, sy, 0.0, 1.0, 0.0, -sy, 0.0, cy);
    mat3 pitch = mat3 (cp, sp, 0.0, -sp, cp, 0.0, 0.0, 0.0, 1.0);   // about z: the nose up
    mat3 roll = mat3 (1.0, 0.0, 0.0, 0.0, cr, sr, 0.0, -sr, cr);    // about x: a side down
    return yaw * pitch * roll;
}

void main ()
{
    mat3 r = rotation (i_rot);
    vec3 p = a_pos * i_scale;
    if (u_outline > 0.0)
        p += a_ext * u_outline;
    vec3 world = i_offset + r * p;
    if (u_sway > 0.0) {
        // the higher, the further: two slow waves, each thing in its own phase; gusts roll across the map
        float above = max (world.y - i_offset.y - 0.35 * i_scale.y, 0.0);
        float ph = i_offset.x * 0.37 + i_offset.z * 0.29;
        float gust = 0.6 + 0.4 * sin (u_time * 0.7 - (i_offset.x + i_offset.z) * 0.045);
        float s = sin (u_time * 1.7 + ph) + 0.45 * sin (u_time * 3.1 + ph * 1.9);
        world.xz += vec2 (0.82, 0.57) * (s * gust * above * u_sway);
    }
    v_world = world;
    gl_Position = u_vp * vec4 (world, 1.0);
    if (u_outline > 0.0) {
        v_color = u_ink_color;
        return;
    }
    vec3 base = a_part < 0.5 ? a_color.rgb : a_part < 1.5 ? i_col_a.rgb : a_part < 2.5 ? i_col_b.rgb
              : a_part < 3.5 ? i_col_a.rgb * 0.8 : a_part < 4.5 ? i_col_a.rgb : min (i_col_a.rgb * 1.13, vec3 (1.0));
    vec3 n = normalize (r * (a_normal / max (i_scale, vec3 (0.001))));
    float ndl = dot (n, u_light);
    // two tones, flat: lit, or in the shade; faces turned down a little darker still
    float tone = a_part > 3.5 && a_part < 4.5 ? 1.0 : ndl > 0.25 ? 1.0 : (n.y < -0.5 ? 0.66 : 0.8);
    v_color = base * tone;
}
