/* vr-gl: shaders, buffers, matrices (vr-gl.h). */
#include "vr-gl.h"

#include <gio/gio.h>
#include <math.h>
#include <string.h>

VrMat4
vr_mat4_identity (void)
{
    VrMat4 r = { { 0 } };
    r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0f;
    return r;
}

VrMat4
vr_mat4_mul (VrMat4 a, VrMat4 b)
{
    VrMat4 r;
    for (int c = 0; c < 4; c++)
        for (int row = 0; row < 4; row++) {
            float s = 0.0f;
            for (int k = 0; k < 4; k++)
                s += a.m[k * 4 + row] * b.m[c * 4 + k];
            r.m[c * 4 + row] = s;
        }
    return r;
}

VrMat4
vr_mat4_perspective (float fovy, float aspect, float near, float far)
{
    VrMat4 r = { { 0 } };
    float f = 1.0f / tanf (fovy * 0.5f);
    r.m[0] = f / aspect;
    r.m[5] = f;
    r.m[10] = (far + near) / (near - far);
    r.m[11] = -1.0f;
    r.m[14] = 2.0f * far * near / (near - far);
    return r;
}

static void
normalize3 (float v[3])
{
    float l = sqrtf (v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (l > 0.0f)
        for (int i = 0; i < 3; i++)
            v[i] /= l;
}

VrMat4
vr_mat4_look_at (const float eye[3], const float at[3], const float up[3])
{
    float f[3] = { at[0] - eye[0], at[1] - eye[1], at[2] - eye[2] };
    normalize3 (f);
    float s[3] = { f[1] * up[2] - f[2] * up[1], f[2] * up[0] - f[0] * up[2], f[0] * up[1] - f[1] * up[0] };
    normalize3 (s);
    float u[3] = { s[1] * f[2] - s[2] * f[1], s[2] * f[0] - s[0] * f[2], s[0] * f[1] - s[1] * f[0] };
    VrMat4 r = vr_mat4_identity ();
    r.m[0] = s[0];
    r.m[4] = s[1];
    r.m[8] = s[2];
    r.m[1] = u[0];
    r.m[5] = u[1];
    r.m[9] = u[2];
    r.m[2] = -f[0];
    r.m[6] = -f[1];
    r.m[10] = -f[2];
    r.m[12] = -(s[0] * eye[0] + s[1] * eye[1] + s[2] * eye[2]);
    r.m[13] = -(u[0] * eye[0] + u[1] * eye[1] + u[2] * eye[2]);
    r.m[14] = f[0] * eye[0] + f[1] * eye[1] + f[2] * eye[2];
    return r;
}

VrMat4
vr_mat4_ortho (float left, float right, float bottom, float top)
{
    VrMat4 r = vr_mat4_identity ();
    r.m[0] = 2.0f / (right - left);
    r.m[5] = 2.0f / (top - bottom);
    r.m[10] = -1.0f;
    r.m[12] = -(right + left) / (right - left);
    r.m[13] = -(top + bottom) / (top - bottom);
    return r;
}

bool
vr_mat4_project (VrMat4 m, const float p[3], float out[3])
{
    float v[4];
    for (int row = 0; row < 4; row++)
        v[row] = m.m[row] * p[0] + m.m[4 + row] * p[1] + m.m[8 + row] * p[2] + m.m[12 + row];
    if (v[3] <= 1e-4f)
        return false;
    for (int i = 0; i < 3; i++)
        out[i] = v[i] / v[3];
    return true;
}

static GLuint
compile (GLenum type, const char *path)
{
    g_autoptr (GError) error = NULL;
    g_autoptr (GBytes) bytes = g_resources_lookup_data (path, 0, &error);
    if (!bytes) {
        g_warning ("no shader %s: %s", path, error->message);
        return 0;
    }
    gsize len;
    const char *src = g_bytes_get_data (bytes, &len);
    GLint glen = (GLint) len;
    GLuint s = glCreateShader (type);
    glShaderSource (s, 1, &src, &glen);
    glCompileShader (s);
    GLint ok = 0;
    glGetShaderiv (s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetShaderInfoLog (s, sizeof log, NULL, log);
        g_warning ("shader %s: %s", path, log);
        glDeleteShader (s);
        return 0;
    }
    return s;
}

GLuint
vr_gl_program (const char *name)
{
    g_autofree char *vp = g_strdup_printf ("/vibeos/VibeRally/shaders/%s.vert", name);
    g_autofree char *fp = g_strdup_printf ("/vibeos/VibeRally/shaders/%s.frag", name);
    GLuint v = compile (GL_VERTEX_SHADER, vp), f = compile (GL_FRAGMENT_SHADER, fp);
    if (!v || !f)
        return 0;
    GLuint p = glCreateProgram ();
    glAttachShader (p, v);
    glAttachShader (p, f);
    glLinkProgram (p);
    glDeleteShader (v);
    glDeleteShader (f);
    GLint ok = 0;
    glGetProgramiv (p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetProgramInfoLog (p, sizeof log, NULL, log);
        g_warning ("program %s: %s", name, log);
        glDeleteProgram (p);
        return 0;
    }
    return p;
}

GLuint
vr_gl_buffer (GLenum target, const void *data, GLsizeiptr size, GLenum usage)
{
    GLuint b;
    glGenBuffers (1, &b);
    glBindBuffer (target, b);
    glBufferData (target, size, data, usage);
    return b;
}
