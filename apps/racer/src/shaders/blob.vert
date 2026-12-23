#version 300 es
// Soft round shadows under cars, trees and houses: a quad on the ground per instance.
layout(location = 0) in vec2 a_corner;          // -1 .. 1
layout(location = 1) in vec3 i_center;
layout(location = 2) in vec3 i_size;            // half x, half z, alpha
out vec2 v_corner;
out float v_alpha;
uniform mat4 u_vp;
void main ()
{
    v_corner = a_corner;
    v_alpha = i_size.z;
    gl_Position = u_vp * vec4 (i_center + vec3 (a_corner.x * i_size.x, 0.0, a_corner.y * i_size.y), 1.0);
}
