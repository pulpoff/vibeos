/* vr-gl: the little the renderer needs around OpenGL ES 3.0: shaders from the app's resources, buffers, and 4×4
 * matrices (column-major, as GL takes them). Everything here runs with the GtkGLArea's context current. */
#pragma once

#include <GLES3/gl3.h>
#include <stdbool.h>

typedef struct {
    float m[16];
} VrMat4;

VrMat4 vr_mat4_identity    (void);
VrMat4 vr_mat4_mul         (VrMat4 a, VrMat4 b);
VrMat4 vr_mat4_perspective (float fovy, float aspect, float near, float far);
VrMat4 vr_mat4_look_at     (const float eye[3], const float at[3], const float up[3]);
VrMat4 vr_mat4_ortho       (float left, float right, float bottom, float top);
/* p (x, y, z, 1) through m, then the perspective divide; false behind the eye */
bool   vr_mat4_project     (VrMat4 m, const float p[3], float out[3]);

/* a program from two shaders in the app's resources (/vibeos/VibeRally/shaders/NAME.vert and .frag); 0 on error,
 * which is logged */
GLuint vr_gl_program       (const char *name);
GLuint vr_gl_buffer        (GLenum target, const void *data, GLsizeiptr size, GLenum usage);
