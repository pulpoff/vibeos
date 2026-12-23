#version 300 es
// The map's static meshes (terraces, beaches, water, roads, ramps) and the ink lines: a position and a colour whose
// alpha is the material: 255 land, 1 water (hatched), 2 ink (no grain), 3 a ramp's boards; in the ink pass, alpha.
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec4 a_color;
uniform mat4 u_vp;
out vec4 v_color;
out vec3 v_world;
void main ()
{
    v_color = a_color;
    v_world = a_pos;
    gl_Position = u_vp * vec4 (a_pos, 1.0);
}
