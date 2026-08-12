/*
 * VRM Native Renderer v0.21 — Production Release
 * Mali EGL/GLES | glTF 2.0 + VRM | Morph Targets | HTTP Backend | Camera PiP
 *
 * 编译: gcc -O2 -std=gnu11 -o vrm_renderer vrm_renderer.c \
 *         -lEGL -lGLESv2 -lX11 -lm -lpthread -lcurl
 */
#define _POSIX_C_SOURCE 199309L
#define _DEFAULT_SOURCE
#define CGLTF_IMPLEMENTATION
#define STB_IMAGE_IMPLEMENTATION

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <unistd.h>
#include <time.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <gbm.h>
#include <fcntl.h>

#include "cgltf.h"
#include "stb_image.h"
#include "linmath.h"

/* ================================================================
 * Constants
 * ================================================================ */
#define TARGET_FPS       20
#define FRAME_US         (1000000 / TARGET_FPS)
#define MAX_MESHES       256
#define MAX_MORPH_GROUPS 32
#define HTTP_PORT        8090
#define HTTP_HOST        "127.0.0.1"
#define CAMERA_PORT      8091
#define CAMERA_HOST      "127.0.0.1"

/* Shared state between HTTP thread and render thread */
typedef struct {
    float morph_weights[MAX_MORPH_GROUPS];
    int morph_weight_count;
    char expression[64];
    char emotion[64];
    int talking;
    float eye_blink;
    pthread_mutex_t lock;
} SharedState;

static SharedState g_state;
static volatile int g_running = 1;
static int g_sw = 1860, g_sh = 2480;

/* Skeleton / skinning data */
static cgltf_data *g_data = NULL;
static int g_joint_count = 0;
static int g_joint_nodes[256];
static float g_inv_bind[256*16];
static float g_joint_mats[256*16];
static float g_joint_base[256*16];  /* cached static T-pose joint mats */
static int g_spine_joint = -1;       /* for breathing animation */
static int g_head_joint = -1;        /* for nodding animation */
static int g_blink_idx = -1;         /* morph index for eye blink */
static int g_joy_idx = -1;           /* morph index for joy/happy */
static int g_sad_idx = -1;           /* morph index for sad */
static int g_surprised_idx = -1;     /* morph index for surprised */

/* Skinned vertex shader (with joints/weights) */
static const char *g_vert_skin_src =
    "attribute vec3 a_position;\n"
    "attribute vec3 a_normal;\n"
    "attribute vec2 a_texcoord;\n"
    "attribute vec4 a_joints;\n"
    "attribute vec4 a_weights;\n"
    "attribute vec4 a_tangent;\n"
    "attribute vec3 a_morph_pos;\n"
    "attribute vec3 a_morph_norm;\n"
    "uniform mat4 u_mvp;\n"
    "uniform mat4 u_model;\n"
    "uniform mat4 u_joint_mats[256];\n"
    "uniform float u_morph_weight;\n"
    "uniform int u_has_morph;\n"
    "varying vec3 v_normal;\n"
    "varying vec2 v_texcoord;\n"
    "varying vec3 v_world_pos;\n"
    "varying vec3 v_tangent;\n"
    "varying float v_bitangent_sign;\n"
    "void main() {\n"
    "  vec3 pos = a_position;\n"
    "  vec3 norm = a_normal;\n"
    "  if (u_has_morph != 0) {\n"
    "    pos += a_morph_pos * u_morph_weight;\n"
    "    norm += a_morph_norm * u_morph_weight;\n"
    "  }\n"
    "  int j0=int(a_joints.x),j1=int(a_joints.y),j2=int(a_joints.z),j3=int(a_joints.w);\n"
    "  mat4 sm  = u_joint_mats[j0]*a_weights.x;\n"
    "       sm += u_joint_mats[j1]*a_weights.y;\n"
    "       sm += u_joint_mats[j2]*a_weights.z;\n"
    "       sm += u_joint_mats[j3]*a_weights.w;\n"
    "  pos = (sm * vec4(pos, 1.0)).xyz;\n"
    "  norm = mat3(sm) * norm;\n"
    "  vec3 tng = mat3(sm) * a_tangent.xyz;\n"
    "  vec4 wp = u_model * vec4(pos, 1.0);\n"
    "  v_world_pos = wp.xyz;\n"
    "  v_normal = normalize(mat3(u_model) * norm);\n"
    "  v_tangent = normalize(mat3(u_model) * tng);\n"
    "  v_bitangent_sign = a_tangent.w;\n"
    "  v_texcoord = a_texcoord;\n"
    "  gl_Position = u_mvp * vec4(pos, 1.0);\n"
    "}\n";

/* Unskinned vertex shader */
static const char *g_vert_src =
    "attribute vec3 a_position;\n"
    "attribute vec3 a_normal;\n"
    "attribute vec2 a_texcoord;\n"
    "attribute vec4 a_tangent;\n"
    "attribute vec3 a_morph_pos;\n"
    "attribute vec3 a_morph_norm;\n"
    "uniform mat4 u_mvp;\n"
    "uniform mat4 u_model;\n"
    "uniform float u_morph_weight;\n"
    "uniform int u_has_morph;\n"
    "varying vec3 v_normal;\n"
    "varying vec2 v_texcoord;\n"
    "varying vec3 v_world_pos;\n"
    "varying vec3 v_tangent;\n"
    "varying float v_bitangent_sign;\n"
    "void main() {\n"
    "  vec3 pos = a_position;\n"
    "  vec3 norm = a_normal;\n"
    "  if (u_has_morph != 0) {\n"
    "    pos += a_morph_pos * u_morph_weight;\n"
    "    norm += a_morph_norm * u_morph_weight;\n"
    "  }\n"
    "  vec4 wp = u_model * vec4(pos, 1.0);\n"
    "  v_world_pos = wp.xyz;\n"
    "  v_normal = normalize(mat3(u_model) * norm);\n"
    "  v_tangent = normalize(mat3(u_model) * a_tangent.xyz);\n"
    "  v_bitangent_sign = a_tangent.w;\n"
    "  v_texcoord = a_texcoord;\n"
    "  gl_Position = u_mvp * vec4(pos, 1.0);\n"
    "}\n";

static const char *g_frag_src =
    "precision highp float;\n"
    "varying vec3 v_normal;\n"
    "varying vec2 v_texcoord;\n"
    "varying vec3 v_world_pos;\n"
    "varying vec3 v_tangent;\n"
    "varying float v_bitangent_sign;\n"
    "uniform vec3 u_light_dir;\n"
    "uniform vec3 u_light_color;\n"
    "uniform vec3 u_ambient;\n"
    "uniform vec4 u_base_color;\n"
    "uniform sampler2D u_tex;\n"
    "uniform sampler2D u_normal_tex;\n"
    "uniform int u_has_tex;\n"
    "uniform int u_has_normal_map;\n"
    "uniform float u_normal_scale;\n"
    "uniform float u_alpha_cutoff;\n"
    "uniform int u_alpha_mode;\n"
    "uniform float u_roughness;\n"
    "uniform float u_metallic;\n"
    "uniform vec3 u_emissive;\n"
    "void main() {\n"
    "  vec3 T = normalize(v_tangent);\n"
    "  vec3 N_raw = normalize(v_normal);\n"
    "  T = normalize(T - N_raw * dot(T, N_raw));\n"
    "  vec3 B = cross(N_raw, T) * v_bitangent_sign;\n"
    "  vec3 N = N_raw;\n"
    "  if (u_has_normal_map != 0) {\n"
    "    vec3 tn = texture2D(u_normal_tex, v_texcoord).xyz * 2.0 - 1.0;\n"
    "    tn.xy *= u_normal_scale;\n"
    "    N = normalize(T * tn.x + B * tn.y + N_raw * tn.z);\n"
    "  }\n"
    "  vec3 L = normalize(u_light_dir);\n"
    "  vec3 V = normalize(-v_world_pos);\n"
    "  vec3 H = normalize(L + V);\n"
    "  float NdotL = max(dot(N, L), 0.0);\n"
    "  float NdotV = max(dot(N, V), 0.001);\n"
    "  float NdotH = max(dot(N, H), 0.0);\n"
    "  float VdotH = max(dot(V, H), 0.0);\n"
    "  vec4 base = u_has_tex != 0 ? texture2D(u_tex, v_texcoord) : vec4(1.0);\n"
    "  base *= u_base_color;\n"
    "  if (u_alpha_mode == 1 && base.a < u_alpha_cutoff) discard;\n"
    "  float roughness = max(u_roughness, 0.04);\n"
    "  float alpha = roughness * roughness;\n"
    "  float a2 = alpha * alpha;\n"
    "  float d = (NdotH * a2 - NdotH) * NdotH + 1.0;\n"
    "  float D = a2 / (3.14159265 * d * d);\n"
    "  float k = (roughness + 1.0) * (roughness + 1.0) / 8.0;\n"
    "  float GL = NdotL / (NdotL * (1.0 - k) + k);\n"
    "  float GV = NdotV / (NdotV * (1.0 - k) + k);\n"
    "  float G = GL * GV;\n"
    "  vec3 F0 = mix(vec3(0.04), base.rgb, u_metallic);\n"
    "  vec3 F = F0 + (1.0 - F0) * pow(1.0 - VdotH, 5.0);\n"
    "  vec3 spec = (D * G * F) / max(4.0 * NdotL * NdotV, 0.001);\n"
    "  vec3 kD = (1.0 - F) * (1.0 - u_metallic);\n"
    "  vec3 diff = kD * base.rgb / 3.14159265;\n"
    "  float hemi = N.y * 0.5 + 0.5;\n"
    "  vec3 ambient = mix(u_ambient * 0.5, u_ambient * 1.5, hemi);\n"
    "  vec3 color = ambient * base.rgb;\n"
    "  color += (diff + spec) * u_light_color * NdotL;\n"
    "  float rim = 1.0 - NdotV;\n"
    "  rim = pow(rim, 3.0) * 0.15;\n"
    "  color += u_light_color * rim * (1.0 - u_metallic);\n"
    "  color += u_emissive;\n"
    "  color = color / (color + vec3(1.0));\n"
    "  color = pow(color, vec3(1.0/2.2));\n"
    "  gl_FragColor = vec4(color, base.a);\n"
    "}\n";

/* Camera overlay shader */
static const char *g_cam_vert =
    "attribute vec2 a_pos;\n"
    "attribute vec2 a_uv;\n"
    "varying vec2 v_uv;\n"
    "void main() {\n"
    "  v_uv = a_uv;\n"
    "  gl_Position = vec4(a_pos, 0.0, 1.0);\n"
    "}\n";
static const char *g_cam_frag =
    "precision mediump float;\n"
    "varying vec2 v_uv;\n"
    "uniform sampler2D u_tex;\n"
    "void main() {\n"
    "  gl_FragColor = texture2D(u_tex, v_uv);\n"
    "}\n";

/* Star background shader */
static const char *g_star_vert =
    "attribute vec2 a_pos;\n"
    "varying vec2 v_uv;\n"
    "void main() {\n"
    "  v_uv = a_pos * 0.5 + 0.5;\n"
    "  gl_Position = vec4(a_pos, 0.999, 1.0);\n"
    "}\n";
static const char *g_star_frag =
    "precision mediump float;\n"
    "varying vec2 v_uv;\n"
    "uniform float u_time;\n"
    "void main() {\n"
    "  vec2 uv = v_uv * 2.0 - 1.0;\n"
    "  float d = length(uv);\n"
    "  float vignette = 1.0 - d * 0.6;\n"
    "  float twinkle = sin(v_uv.x * 137.0 + u_time * 1.5) * sin(v_uv.y * 251.0 + u_time * 0.7);\n"
    "  float s = fract(sin(dot(floor(v_uv * 120.0), vec2(12.9898, 78.233))) * 43758.5453);\n"
    "  float star = smoothstep(0.985, 1.0, s);\n"
    "  float brightness = star * vignette * (0.5 + 0.5 * twinkle);\n"
    "  vec3 col = mix(vec3(0.5, 0.6, 1.0), vec3(0.9, 0.85, 1.0), star);\n"
    "  gl_FragColor = vec4(col * brightness, brightness);\n"
    "}\n";

/* ================================================================
 * GL Helpers
 * ================================================================ */
static GLuint compile_shader(GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { char log[1024]; glGetShaderInfoLog(s, sizeof(log), NULL, log); fprintf(stderr, "Shader: %s\n", log); return 0; }
    return s;
}
static GLuint create_program(const char *vs, const char *fs) {
    GLuint v=compile_shader(GL_VERTEX_SHADER,vs), f=compile_shader(GL_FRAGMENT_SHADER,fs);
    if(!v||!f) return 0;
    GLuint p=glCreateProgram(); glAttachShader(p,v); glAttachShader(p,f); glLinkProgram(p); return p;
}

/* ================================================================
 * Mesh
 * ================================================================ */
typedef struct {
    int index_count;
    GLuint vbo_pos, vbo_norm, vbo_uv, vbo_idx;
    GLuint vbo_morph_pos, vbo_morph_norm;
    GLuint tex;
    int has_tex, has_morph;
    float base_color[4];
    float alpha_cutoff;
    int alpha_mode;
    int morph_group;
    int has_skin;
    GLuint vbo_joints, vbo_weights;
    GLuint vbo_tangent;
    GLuint normal_tex;
    int has_normal_map;
    float roughness, metallic;
    float emissive[3];
} Mesh;

static Mesh g_mesh[MAX_MESHES];
static int g_mesh_count = 0;

/* Morph target weight names → group index mapping */
typedef struct { char name[64]; int group; } MorphMap;
static MorphMap g_morph_map[MAX_MORPH_GROUPS];
static int g_morph_map_count = 0;

static int find_or_add_morph_group(const char *name) {
    for (int i = 0; i < g_morph_map_count; i++)
        if (strcmp(g_morph_map[i].name, name) == 0) return g_morph_map[i].group;
    if (g_morph_map_count >= MAX_MORPH_GROUPS) return -1;
    int g = g_morph_map_count;
    strncpy(g_morph_map[g].name, name, 63);
    g_morph_map[g].group = g;
    g_morph_map_count++;
    return g;
}

/* ================================================================
 * Texture loading
 * ================================================================ */
static GLuint load_texture(const unsigned char *data, size_t size) {
    int w, h, n;
    unsigned char *img = stbi_load_from_memory(data, (int)size, &w, &h, &n, 4);
    if (!img) return 0;
    GLuint tex;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, img);
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    stbi_image_free(img);
    return tex;
}

/* ================================================================
 * Tangent computation (MikkTSpace-like)
 * ================================================================ */
static void compute_tangents(float *pos, float *nrm, float *uv,
                              unsigned short *idx, int vc, int ic,
                              float *tangents_out) {
    /* Accumulate per-vertex tangents */
    float *tan1 = calloc(vc * 3, sizeof(float));
    float *tan2 = calloc(vc * 3, sizeof(float));

    for (int i = 0; i < ic; i += 3) {
        int i0 = idx[i], i1 = idx[i+1], i2 = idx[i+2];
        float *p0 = &pos[i0*3], *p1 = &pos[i1*3], *p2 = &pos[i2*3];
        float *uv0 = &uv[i0*2], *uv1 = &uv[i1*2], *uv2 = &uv[i2*2];

        float x1 = p1[0]-p0[0], y1 = p1[1]-p0[1], z1 = p1[2]-p0[2];
        float x2 = p2[0]-p0[0], y2 = p2[1]-p0[1], z2 = p2[2]-p0[2];
        float s1 = uv1[0]-uv0[0], t1 = uv1[1]-uv0[1];
        float s2 = uv2[0]-uv0[0], t2 = uv2[1]-uv0[1];

        float r = 1.0f / (s1*t2 - s2*t1 + 0.0001f);
        float tx = (t2*x1 - t1*x2) * r;
        float ty = (t2*y1 - t1*y2) * r;
        float tz = (t2*z1 - t1*z2) * r;
        float bx = (s1*x2 - s2*x1) * r;
        float by = (s1*y2 - s2*y1) * r;
        float bz = (s1*z2 - s2*z1) * r;

        for (int j = 0; j < 3; j++) {
            int vi = (j==0)?i0:(j==1)?i1:i2;
            tan1[vi*3+0] += tx; tan1[vi*3+1] += ty; tan1[vi*3+2] += tz;
            tan2[vi*3+0] += bx; tan2[vi*3+1] += by; tan2[vi*3+2] += bz;
        }
    }

    /* Orthogonalize and normalize per vertex */
    for (int i = 0; i < vc; i++) {
        float *n = &nrm[i*3];
        float *t = &tan1[i*3];
        float *b = &tan2[i*3];

        /* Gram-Schmidt: t = normalize(t - n * dot(n, t)) */
        float ndt = n[0]*t[0] + n[1]*t[1] + n[2]*t[2];
        t[0] -= n[0]*ndt; t[1] -= n[1]*ndt; t[2] -= n[2]*ndt;
        float tl = sqrtf(t[0]*t[0]+t[1]*t[1]+t[2]*t[2]) + 0.0001f;
        t[0] /= tl; t[1] /= tl; t[2] /= tl;

        /* Determine handedness */
        float cx = n[1]*t[2] - n[2]*t[1];
        float cy = n[2]*t[0] - n[0]*t[2];
        float cz = n[0]*t[1] - n[1]*t[0];
        float hand = (cx*b[0] + cy*b[1] + cz*b[2] < 0.0f) ? -1.0f : 1.0f;

        tangents_out[i*4+0] = t[0];
        tangents_out[i*4+1] = t[1];
        tangents_out[i*4+2] = t[2];
        tangents_out[i*4+3] = hand;
    }

    free(tan1); free(tan2);
}

/* ================================================================
 * Camera texture loading (from MJPEG stream)
 * ================================================================ */
static pthread_t g_cam_thread;
static unsigned char *g_cam_pixels = NULL;
static int g_cam_w = 0, g_cam_h = 0, g_cam_ready = 0;
static pthread_mutex_t g_cam_lock = PTHREAD_MUTEX_INITIALIZER;
static GLuint g_cam_tex = 0;

/* Simple JPEG snapshot grabber from /snapshot endpoint */
static void *camera_thread(void *arg) {
    (void)arg;
    char host[64]; int port = CAMERA_PORT;
    strcpy(host, CAMERA_HOST);

    while (g_running) {
        int sock = socket(AF_INET, SOCK_STREAM, 0);
        if (sock < 0) { usleep(500000); continue; }

        struct timeval tv = {2, 0}; /* 2s timeout */
        setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

        struct sockaddr_in addr = {0};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port);
        addr.sin_addr.s_addr = inet_addr(host);

        if (connect(sock, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
            close(sock); usleep(500000); continue;
        }

        char req[256];
        snprintf(req, sizeof(req),
            "GET /snapshot HTTP/1.0\r\nHost: %s:%d\r\nConnection: close\r\n\r\n",
            host, port);
        send(sock, req, strlen(req), 0);

        /* Read response into buffer */
        char buf[131072];
        int total = 0;
        while (total < (int)sizeof(buf) - 1) {
            int n = recv(sock, buf + total, sizeof(buf) - 1 - total, 0);
            if (n <= 0) break;
            total += n;
        }
        buf[total] = 0;
        close(sock);

        /* Find body (after \r\n\r\n) */
        char *body = strstr(buf, "\r\n\r\n");
        if (!body) { usleep(500000); continue; }
        body += 4;
        int body_len = total - (body - buf);

        /* Find Content-Length (fallback: use remaining bytes) */
        char *cl = strstr(buf, "Content-Length:");
        if (cl) {
            int clen = atoi(cl + 15);
            if (clen > 0 && clen < body_len) body_len = clen;
        }

        /* Decode JPEG */
        int w, h, n;
        unsigned char *img = stbi_load_from_memory(
            (unsigned char*)body, body_len, &w, &h, &n, 4);
        if (img) {
            pthread_mutex_lock(&g_cam_lock);
            free(g_cam_pixels);
            g_cam_pixels = img;
            g_cam_w = w; g_cam_h = h;
            g_cam_ready = 1;
            pthread_mutex_unlock(&g_cam_lock);
        }

        usleep(500000); /* ~2 fps */
    }
    return NULL;
}

/* ================================================================
 * HTTP state update thread
 * ================================================================ */
static void *http_thread(void *arg) {
    (void)arg;
    char host[64]; int port = HTTP_PORT;
    strcpy(host, HTTP_HOST);

    while (g_running) {
        int sock = socket(AF_INET, SOCK_STREAM, 0);
        if (sock < 0) { sleep(2); continue; }

        struct sockaddr_in addr = {0};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port);
        addr.sin_addr.s_addr = inet_addr(host);

        if (connect(sock, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
            close(sock); sleep(2); continue;
        }

        const char *req =
            "GET /state HTTP/1.0\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
        send(sock, req, strlen(req), 0);

        char buf[8192];
        int total = 0;
        while (total < (int)sizeof(buf)-1) {
            int n = recv(sock, buf + total, sizeof(buf)-1-total, 0);
            if (n <= 0) break;
            total += n;
        }
        buf[total] = 0;
        close(sock);

        /* Parse JSON-like response: {"morph":{"A":0.5,"I":0},"emotion":"happy","talking":true} */
        char *body = strstr(buf, "\r\n\r\n");
        if (!body) { sleep(1); continue; }
        body += 4;

        pthread_mutex_lock(&g_state.lock);
        /* Parse morph weights */
        char *mpos = strstr(body, "\"morph\"");
        if (mpos) {
            char *open = strchr(mpos, '{');
            char *close = strchr(mpos, '}');
            if (open && close && close > open) {
                *close = 0;
                char *tok = strtok(open+1, ",");
                while (tok) {
                    char name[32]; float val = 0;
                    if (sscanf(tok, " \"%31[^\"]\":%f", name, &val) == 2 ||
                        sscanf(tok, "\"%31[^\"]\":%f", name, &val) == 2) {
                        for (int i = 0; i < g_morph_map_count; i++) {
                            if (strcmp(g_morph_map[i].name, name) == 0) {
                                g_state.morph_weights[g_morph_map[i].group] = val;
                                break;
                            }
                        }
                    }
                    tok = strtok(NULL, ",");
                }
            }
        }
        /* Parse emotion */
        char *epos = strstr(body, "\"emotion\"");
        if (epos) {
            char *q1 = strchr(epos, '"');
            char *q2 = q1 ? strchr(q1+1, '"') : NULL;
            char *q3 = q2 ? strchr(q2+1, '"') : NULL;
            char *q4 = q3 ? strchr(q3+1, '"') : NULL;
            if (q3 && q4) {
                int len = q4 - q3 - 1;
                if (len > 63) len = 63;
                strncpy(g_state.emotion, q3+1, len);
                g_state.emotion[len] = 0;
            }
        }
        /* Parse talking */
        if (strstr(body, "\"talking\":true")) g_state.talking = 1;
        else if (strstr(body, "\"talking\":false")) g_state.talking = 0;
        pthread_mutex_unlock(&g_state.lock);

        sleep(1); /* poll interval */
    }
    return NULL;
}

/* ================================================================
 * Skeleton: compute node world matrix (recursive)
 * ================================================================ */
static void compute_node_world(cgltf_data *data, int ni, float *out) {
    cgltf_node *node = &data->nodes[ni];
    float local[16];
    /* build identity */
    for (int i = 0; i < 16; i++) local[i] = (i % 5 == 0) ? 1.0f : 0.0f;

    if (node->has_matrix) {
        /* cgltf node->matrix is column-major float[16] */
        memcpy(local, node->matrix, 64);
    } else {
        /* TRS: translate * rotate * scale */
        float t[16], r[16], s[16], tmp[16];
        for (int i = 0; i < 16; i++) { t[i]=(i%5==0)?1.0f:0.0f; r[i]=(i%5==0)?1.0f:0.0f; s[i]=(i%5==0)?1.0f:0.0f; }
        /* scale */
        if (node->has_scale) { s[0]=node->scale[0]; s[5]=node->scale[1]; s[10]=node->scale[2]; }
        /* rotation from quaternion */
        if (node->has_rotation) {
            float x=node->rotation[0], y=node->rotation[1], z=node->rotation[2], w=node->rotation[3];
            r[0]=1-2*y*y-2*z*z; r[1]=2*x*y+2*w*z;   r[2]=2*x*z-2*w*y;
            r[4]=2*x*y-2*w*z;   r[5]=1-2*x*x-2*z*z; r[6]=2*y*z+2*w*x;
            r[8]=2*x*z+2*w*y;   r[9]=2*y*z-2*w*x;   r[10]=1-2*x*x-2*y*y;
        }
        /* translation */
        if (node->has_translation) { t[12]=node->translation[0]; t[13]=node->translation[1]; t[14]=node->translation[2]; }
        /* M = T * R * S */
        float *a=tmp, *b=local;
        /* a = S */ memcpy(a, s, 64);
        /* b = R * a */ { for(int rr=0;rr<4;rr++)for(int cc=0;cc<4;cc++){b[cc*4+rr]=0;for(int k=0;k<4;k++)b[cc*4+rr]+=r[k*4+rr]*a[cc*4+k];}}
        memcpy(a, b, 64);
        /* b = T * a */ { for(int rr=0;rr<4;rr++)for(int cc=0;cc<4;cc++){b[cc*4+rr]=0;for(int k=0;k<4;k++)b[cc*4+rr]+=t[k*4+rr]*a[cc*4+k];}}
        memcpy(local, b, 64);
    }

    if (node->parent) {
        int pi = (int)(node->parent - data->nodes);
        float parent[16];
        compute_node_world(data, pi, parent);
        /* world = parent * local */
        for (int rr = 0; rr < 4; rr++)
            for (int cc = 0; cc < 4; cc++) {
                out[cc*4+rr] = 0;
                for (int k = 0; k < 4; k++)
                    out[cc*4+rr] += parent[k*4+rr] * local[cc*4+k];
            }
    } else {
        memcpy(out, local, 64);
    }
}


/* ================================================================
 * Model loading (no skinning)
 * ================================================================ */
static int load_model(const char *path) {
    cgltf_options opts = {0};
    cgltf_data *data = NULL;
    if (cgltf_parse_file(&opts, path, &data) != cgltf_result_success ||
        cgltf_load_buffers(&opts, data, path) != cgltf_result_success) {
        fprintf(stderr, "Failed to load: %s\n", path);
        return -1;
    }

    g_mesh_count = 0;
    g_morph_map_count = 0;

    for (size_t mi = 0; mi < data->meshes_count && g_mesh_count < MAX_MESHES; mi++) {
        cgltf_mesh *cm = &data->meshes[mi];
        for (size_t pi = 0; pi < cm->primitives_count && g_mesh_count < MAX_MESHES; pi++) {
            cgltf_primitive *pr = &cm->primitives[pi];
            if (pr->type != cgltf_primitive_type_triangles) continue;

            Mesh *m = &g_mesh[g_mesh_count];
            memset(m, 0, sizeof(Mesh));
            m->morph_group = -1;

            /* Read indices */
            int ic = 0;
            unsigned short *idx = NULL;
            if (pr->indices) {
                ic = (int)pr->indices->count;
                idx = malloc(ic * sizeof(unsigned short));
                for (int i = 0; i < ic; i++)
                    idx[i] = (unsigned short)cgltf_accessor_read_index(pr->indices, i);
            }

            /* Read vertex attributes */
            float *pos=NULL, *nrm=NULL, *uv=NULL;
            float *morph_pos=NULL, *morph_nrm=NULL;
            int vc = 0, has_morph = 0;

            for (size_t ai = 0; ai < pr->attributes_count; ai++) {
                cgltf_attribute *a = &pr->attributes[ai];
                cgltf_accessor *ac = a->data;
                int cnt = (int)ac->count;

                if (a->type == cgltf_attribute_type_position) {
                    vc = cnt; pos = malloc(vc*3*sizeof(float));
                    for (int i = 0; i < vc; i++) cgltf_accessor_read_float(ac, i, &pos[i*3], 3);
                } else if (a->type == cgltf_attribute_type_normal) {
                    nrm = malloc(vc*3*sizeof(float));
                    for (int i = 0; i < vc; i++) cgltf_accessor_read_float(ac, i, &nrm[i*3], 3);
                } else if (a->type == cgltf_attribute_type_texcoord) {
                    uv = malloc(vc*2*sizeof(float));
                    for (int i = 0; i < vc; i++) cgltf_accessor_read_float(ac, i, &uv[i*2], 2);
                } else if (a->type == cgltf_attribute_type_joints) {
                    float *jf = malloc(vc*4*sizeof(float));
                    for (int i = 0; i < vc; i++) {
                        cgltf_uint js[4]; cgltf_accessor_read_uint(ac, i, (cgltf_uint*)js, 4);
                        jf[i*4]=js[0];jf[i*4+1]=js[1];jf[i*4+2]=js[2];jf[i*4+3]=js[3];
                    }
                    m->has_skin = 1;
                    glGenBuffers(1, &m->vbo_joints); glBindBuffer(GL_ARRAY_BUFFER, m->vbo_joints);
                    glBufferData(GL_ARRAY_BUFFER, vc*4*sizeof(float), jf, GL_STATIC_DRAW);
                    free(jf);
                } else if (a->type == cgltf_attribute_type_weights) {
                    float *wf = malloc(vc*4*sizeof(float));
                    for (int i = 0; i < vc; i++) cgltf_accessor_read_float(ac, i, &wf[i*4], 4);
                    glGenBuffers(1, &m->vbo_weights); glBindBuffer(GL_ARRAY_BUFFER, m->vbo_weights);
                    glBufferData(GL_ARRAY_BUFFER, vc*4*sizeof(float), wf, GL_STATIC_DRAW);
                    free(wf);
                }
            }

            /* Morph targets (first target only) */
            if (pr->targets_count > 0) {
                cgltf_morph_target *mt = &pr->targets[0];
                for (size_t ai = 0; ai < mt->attributes_count; ai++) {
                    cgltf_attribute *a = &mt->attributes[ai];
                    cgltf_accessor *ac = a->data;
                    int cnt = (int)ac->count;
                    if (a->type == cgltf_attribute_type_position) {
                        has_morph = 1;
                        morph_pos = malloc(cnt*3*sizeof(float));
                        for (int i = 0; i < cnt; i++) cgltf_accessor_read_float(ac, i, &morph_pos[i*3], 3);
                    } else if (a->type == cgltf_attribute_type_normal) {
                        morph_nrm = malloc(cnt*3*sizeof(float));
                        for (int i = 0; i < cnt; i++) cgltf_accessor_read_float(ac, i, &morph_nrm[i*3], 3);
                    }
                }
                /* Map to morph group by mesh name */
                char mname[64]; snprintf(mname, sizeof(mname), "%s",
                    cm->name ? cm->name : "unnamed");
                m->morph_group = find_or_add_morph_group(mname);
            }

            if (!pos || !ic) { free(pos);free(nrm);free(uv);free(idx);free(morph_pos);free(morph_nrm); continue; }
            if (!idx && vc>0) { ic=vc; idx=malloc(ic*sizeof(unsigned short)); for(int i=0;i<ic;i++)idx[i]=i; }

            /* Upload to GL */
            glGenBuffers(1, &m->vbo_pos); glBindBuffer(GL_ARRAY_BUFFER, m->vbo_pos);
            glBufferData(GL_ARRAY_BUFFER, vc*3*sizeof(float), pos, GL_STATIC_DRAW);
            if (nrm) { glGenBuffers(1, &m->vbo_norm); glBindBuffer(GL_ARRAY_BUFFER, m->vbo_norm);
                glBufferData(GL_ARRAY_BUFFER, vc*3*sizeof(float), nrm, GL_STATIC_DRAW); }
            if (uv)  { glGenBuffers(1, &m->vbo_uv); glBindBuffer(GL_ARRAY_BUFFER, m->vbo_uv);
                glBufferData(GL_ARRAY_BUFFER, vc*2*sizeof(float), uv, GL_STATIC_DRAW); }
            if (nrm && uv) {
                float *tangents = malloc(vc * 4 * sizeof(float));
                compute_tangents(pos, nrm, uv, idx, vc, ic, tangents);
                glGenBuffers(1, &m->vbo_tangent); glBindBuffer(GL_ARRAY_BUFFER, m->vbo_tangent);
                glBufferData(GL_ARRAY_BUFFER, vc*4*sizeof(float), tangents, GL_STATIC_DRAW);
                free(tangents);
            }
            glGenBuffers(1, &m->vbo_idx); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m->vbo_idx);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, ic*sizeof(unsigned short), idx, GL_STATIC_DRAW);
            m->index_count = ic;

            if (has_morph && morph_pos) {
                glGenBuffers(1, &m->vbo_morph_pos); glBindBuffer(GL_ARRAY_BUFFER, m->vbo_morph_pos);
                glBufferData(GL_ARRAY_BUFFER, vc*3*sizeof(float), morph_pos, GL_STATIC_DRAW);
                if (morph_nrm) {
                    glGenBuffers(1, &m->vbo_morph_norm); glBindBuffer(GL_ARRAY_BUFFER, m->vbo_morph_norm);
                    glBufferData(GL_ARRAY_BUFFER, vc*3*sizeof(float), morph_nrm, GL_STATIC_DRAW);
                }
                m->has_morph = 1;
            }

            /* Material */
            m->base_color[0]=0.8f;m->base_color[1]=0.8f;m->base_color[2]=0.8f;m->base_color[3]=1.0f;
            m->roughness = 0.5f;
            m->metallic = 0.0f;
            m->emissive[0]=m->emissive[1]=m->emissive[2]=0.0f;
            if (pr->material) {
                cgltf_material *mat = pr->material;
                if (mat->has_pbr_metallic_roughness) {
                    memcpy(m->base_color, mat->pbr_metallic_roughness.base_color_factor, 4*sizeof(float));
                    m->roughness = mat->pbr_metallic_roughness.roughness_factor;
                    m->metallic = mat->pbr_metallic_roughness.metallic_factor;
                }
                m->emissive[0] = mat->emissive_factor[0];
                m->emissive[1] = mat->emissive_factor[1];
                m->emissive[2] = mat->emissive_factor[2];
                m->alpha_mode = (int)mat->alpha_mode;
                m->alpha_cutoff = mat->alpha_cutoff;
                if (m->alpha_mode != 1) m->alpha_cutoff = 0.0f;

                cgltf_texture *tx = mat->pbr_metallic_roughness.base_color_texture.texture;
                if (tx && tx->image && tx->image->buffer_view) {
                    cgltf_buffer_view *bv = tx->image->buffer_view;
                    m->tex = load_texture((const unsigned char*)bv->buffer->data+bv->offset, bv->size);
                    if (m->tex) m->has_tex = 1;
                }
                /* Load normal map */
                if (mat->normal_texture.texture && mat->normal_texture.texture->image &&
                    mat->normal_texture.texture->image->buffer_view) {
                    cgltf_buffer_view *nbv = mat->normal_texture.texture->image->buffer_view;
                    m->normal_tex = load_texture(
                        (const unsigned char*)nbv->buffer->data+nbv->offset, nbv->size);
                    if (m->normal_tex) m->has_normal_map = 1;
                }
            }

            printf("  Mesh[%d] %d verts %d idx tex=%d norm=%d morph=%d grp=%d alpha=%d rough=%.2f metal=%.2f\n",
                   g_mesh_count, vc, ic, m->has_tex, m->has_normal_map, m->has_morph, m->morph_group, m->alpha_mode, m->roughness, m->metallic);

            free(pos); free(nrm); free(uv); free(idx);
            free(morph_pos); free(morph_nrm);
            g_mesh_count++;
        }
    }

    printf("Loaded %d meshes, %d morph groups\n", g_mesh_count, g_morph_map_count);
    for (int i = 0; i < g_morph_map_count; i++)
        printf("  Morph[%d]: %s\n", i, g_morph_map[i].name);

    /* Load skin/skeleton */
    g_joint_count = 0;
    g_data = data;  /* keep alive for joint matrix calc */
    if (data->skins_count > 0) {
        cgltf_skin *skin = &data->skins[0];
        g_joint_count = (int)skin->joints_count;
        if (g_joint_count > 256) g_joint_count = 256;
        for (int j = 0; j < g_joint_count; j++) {
            g_joint_nodes[j] = (int)(skin->joints[j] - data->nodes);
            /* load inverse bind matrix */
            if (skin->inverse_bind_matrices) {
                cgltf_accessor_read_float(skin->inverse_bind_matrices, j, &g_inv_bind[j*16], 16);
            } else {
                for (int k = 0; k < 16; k++) g_inv_bind[j*16+k] = (k%5==0)?1.0f:0.0f;
            }
        }
        /* Pre-compute joint world * inv_bind once (static T-pose) */
        for (int j = 0; j < g_joint_count; j++) {
            float world[16];
            compute_node_world(data, g_joint_nodes[j], world);
            /* joint_mat = world * inv_bind */
            for (int rr = 0; rr < 4; rr++)
                for (int cc = 0; cc < 4; cc++) {
                    g_joint_mats[j*16+cc*4+rr] = 0;
                    for (int k = 0; k < 4; k++)
                        g_joint_mats[j*16+cc*4+rr] += world[k*4+rr] * g_inv_bind[j*16+cc*4+k];
                }
        }
        /* Save base matrices for animation */
        memcpy(g_joint_base, g_joint_mats, 256*16*sizeof(float));
        /* Auto-detect expression morph targets */
        for (int i = 0; i < g_morph_map_count; i++) {
            const char *n = g_morph_map[i].name;
            if (strstr(n, "Blink") || strstr(n, "blink") || strstr(n, "Eye") || strstr(n, "eye")) g_blink_idx = i;
            if (strstr(n, "Joy") || strstr(n, "joy") || strstr(n, "Happy") || strstr(n, "happy") || strstr(n, "Fun") || strstr(n, "fun")) g_joy_idx = i;
            if (strstr(n, "Sad") || strstr(n, "sad") || strstr(n, "Sorrow") || strstr(n, "sorrow")) g_sad_idx = i;
            if (strstr(n, "Surprised") || strstr(n, "surprised") || strstr(n, "A") || strstr(n, "I")) g_surprised_idx = i;
        }
        printf("Morph detect: blink=%d joy=%d sad=%d surprised=%d\n", g_blink_idx, g_joy_idx, g_sad_idx, g_surprised_idx);

        /* Auto-detect spine and head joints by name */
        for (int j = 0; j < g_joint_count; j++) {
            const char *nm = skin->joints[j]->name;
            if (!nm) continue;
            if (g_spine_joint < 0 && (strstr(nm, "Spine") || strstr(nm, "spine") || strstr(nm, "Chest"))) g_spine_joint = j;
            if (g_head_joint < 0 && (strstr(nm, "Head") || strstr(nm, "head") || strstr(nm, "Neck") || strstr(nm, "neck"))) g_head_joint = j;
        }
        printf("Skin: %d joints loaded (static T-pose cached)\n", g_joint_count);
        /* Scan joint names for animation targets */
        for (int j = 0; j < g_joint_count; j++) {
            cgltf_node *jn = skin->joints[j];
            const char *nm = jn->name ? jn->name : "(unnamed)";
            if (strstr(nm, "Spine") || strstr(nm, "spine") ||
                strstr(nm, "Chest") || strstr(nm, "chest") ||
                strstr(nm, "Head") || strstr(nm, "head") ||
                strstr(nm, "Neck") || strstr(nm, "neck") ||
                strstr(nm, "Hips") || strstr(nm, "hips"))
                printf("  J%02d: %s\n", j, nm);
        }
        printf("  ... (%d total, spine=%d head=%d)\n", g_joint_count, g_spine_joint, g_head_joint);
    }
    return 0;
}

/* ================================================================
 * Star background quad
 * ================================================================ */
static GLuint g_star_vbo = 0, g_star_ibo = 0;

static void init_star_quad() {
    float verts[] = { -1,-1, 1,-1, 1,1, -1,1 };
    unsigned short idxs[] = {0,1,2, 0,2,3};
    glGenBuffers(1, &g_star_vbo); glBindBuffer(GL_ARRAY_BUFFER, g_star_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);
    glGenBuffers(1, &g_star_ibo); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_star_ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(idxs), idxs, GL_STATIC_DRAW);
}

/* ================================================================
 * Camera overlay quad
 * ================================================================ */
static GLuint g_cam_quad_vbo = 0, g_cam_quad_ibo = 0;

static void init_camera_quad() {
    /* Quad in NDC: bottom-right corner, 25% of screen */
    float s = 0.25f;
    float x0 = 1.0f - s*2, y0 = -1.0f, x1 = 1.0f, y1 = -1.0f + s*2*((float)g_sw/g_sh);
    float verts[] = {
        x0, y0, 0.0f, 1.0f,  /* bottom-left,  UV=(0,1)  */
        x1, y0, 1.0f, 1.0f,  /* bottom-right, UV=(1,1)  */
        x1, y1, 1.0f, 0.0f,  /* top-right,    UV=(1,0)  */
        x0, y1, 0.0f, 0.0f,  /* top-left,     UV=(0,0)  */
    };
    unsigned short idxs[] = {0,1,2, 0,2,3};
    glGenBuffers(1, &g_cam_quad_vbo); glBindBuffer(GL_ARRAY_BUFFER, g_cam_quad_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);
    glGenBuffers(1, &g_cam_quad_ibo); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_cam_quad_ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(idxs), idxs, GL_STATIC_DRAW);
}

static void update_camera_texture() {
    pthread_mutex_lock(&g_cam_lock);
    if (g_cam_ready && g_cam_pixels) {
        if (!g_cam_tex) glGenTextures(1, &g_cam_tex);
        glBindTexture(GL_TEXTURE_2D, g_cam_tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, g_cam_w, g_cam_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, g_cam_pixels);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        g_cam_ready = 0;
    }
    pthread_mutex_unlock(&g_cam_lock);
}

/* ================================================================
 * Main
 * ================================================================ */
int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "Usage: %s <model.vrm>\n", argv[0]); return 1; }

    /* Init shared state */
    memset(&g_state, 0, sizeof(g_state));
    pthread_mutex_init(&g_state.lock, NULL);
    strcpy(g_state.emotion, "neutral");

    /* GBM EGL */
    setvbuf(stdout, NULL, _IONBF, 0);
    int fd = open("/dev/dri/renderD128", O_RDWR);
    if (fd < 0) fd = open("/dev/dri/card0", O_RDWR);
    if (fd < 0) { fprintf(stderr, "No DRM device\n"); return 1; }
    struct gbm_device *gbm_dev = gbm_create_device(fd);
    typedef EGLDisplay (*PFN)(EGLenum, void*, const EGLint*);
    PFN getPlat = (PFN)eglGetProcAddress("eglGetPlatformDisplayEXT");
    EGLDisplay ed = getPlat(EGL_PLATFORM_GBM_KHR, gbm_dev, NULL);
    if (ed == EGL_NO_DISPLAY) { fprintf(stderr, "EGL GBM failed\n"); return 1; }
    eglInitialize(ed, NULL, NULL);
    EGLint ca[] = {EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES2_BIT,EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_DEPTH_SIZE,24,EGL_SAMPLE_BUFFERS,1,EGL_SAMPLES,4,EGL_NONE};
    EGLConfig cfg; EGLint nc; eglChooseConfig(ed, ca, &cfg, 1, &nc);
    EGLint ctxa[] = {EGL_CONTEXT_CLIENT_VERSION,2,EGL_NONE};
    EGLContext ctx = eglCreateContext(ed, cfg, EGL_NO_CONTEXT, ctxa);
    EGLSurface surf = eglCreatePbufferSurface(ed, cfg, (EGLint[]){EGL_WIDTH,g_sw,EGL_HEIGHT,g_sh,EGL_NONE});
    eglMakeCurrent(ed, surf, surf, ctx);
    printf("GPU: %s | GL: %s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));

    /* Load model */
    if (load_model(argv[1]) != 0) return 1;

    /* Shaders */
    GLuint prog = create_program(g_vert_src, g_frag_src);
    GLuint cam_prog = create_program(g_cam_vert, g_cam_frag);
    GLuint star_prog = create_program(g_star_vert, g_star_frag);
    GLuint skin_prog = create_program(g_vert_skin_src, g_frag_src);

    /* Main shader uniforms */
    glUseProgram(prog);
    GLint u_mvp=glGetUniformLocation(prog,"u_mvp");
    GLint u_model=glGetUniformLocation(prog,"u_model");
    GLint u_morph_weight=glGetUniformLocation(prog,"u_morph_weight");
    GLint u_has_morph=glGetUniformLocation(prog,"u_has_morph");
    GLint u_light_dir=glGetUniformLocation(prog,"u_light_dir");
    GLint u_light_color=glGetUniformLocation(prog,"u_light_color");
    GLint u_ambient=glGetUniformLocation(prog,"u_ambient");
    GLint u_base_color=glGetUniformLocation(prog,"u_base_color");
    GLint u_tex=glGetUniformLocation(prog,"u_tex");
    GLint u_has_tex=glGetUniformLocation(prog,"u_has_tex");
    GLint u_alpha_cutoff=glGetUniformLocation(prog,"u_alpha_cutoff");
    GLint u_alpha_mode=glGetUniformLocation(prog,"u_alpha_mode");
    GLint u_roughness=glGetUniformLocation(prog,"u_roughness");
    GLint u_metallic=glGetUniformLocation(prog,"u_metallic");
    GLint u_emissive=glGetUniformLocation(prog,"u_emissive");
    GLint u_normal_tex=glGetUniformLocation(prog,"u_normal_tex");
    GLint u_has_normal_map=glGetUniformLocation(prog,"u_has_normal_map");
    GLint u_normal_scale=glGetUniformLocation(prog,"u_normal_scale");
    GLint a_pos=glGetAttribLocation(prog,"a_position");
    GLint a_norm=glGetAttribLocation(prog,"a_normal");
    GLint a_uv=glGetAttribLocation(prog,"a_texcoord");
    GLint a_tangent=glGetAttribLocation(prog,"a_tangent");
    GLint a_morph_pos=glGetAttribLocation(prog,"a_morph_pos");
    GLint a_morph_norm=glGetAttribLocation(prog,"a_morph_norm");
    glUniform3f(u_light_dir, 0.5f, 1.0f, 0.8f);
    glUniform3f(u_light_color, 1.15f, 1.1f, 1.0f);
    glUniform3f(u_ambient, 0.25f, 0.22f, 0.28f);

    /* Skin program uniforms */
    glUseProgram(skin_prog);
    GLint sk_u_mvp=glGetUniformLocation(skin_prog,"u_mvp");
    GLint sk_u_model=glGetUniformLocation(skin_prog,"u_model");
    GLint skinmw=glGetUniformLocation(skin_prog,"u_morph_weight");
    GLint skinhm=glGetUniformLocation(skin_prog,"u_has_morph");
    GLint skinjm=glGetUniformLocation(skin_prog,"u_joint_mats");
    GLint skinld=glGetUniformLocation(skin_prog,"u_light_dir");
    GLint skinlc=glGetUniformLocation(skin_prog,"u_light_color");
    GLint sk_u_ambient=glGetUniformLocation(skin_prog,"u_ambient");
    GLint skinbc=glGetUniformLocation(skin_prog,"u_base_color");
    GLint sk_u_tex=glGetUniformLocation(skin_prog,"u_tex");
    GLint sk_u_has_tex=glGetUniformLocation(skin_prog,"u_has_tex");
    GLint skinac=glGetUniformLocation(skin_prog,"u_alpha_cutoff");
    GLint skinam=glGetUniformLocation(skin_prog,"u_alpha_mode");
    GLint sk_rough=glGetUniformLocation(skin_prog,"u_roughness");
    GLint sk_metallic=glGetUniformLocation(skin_prog,"u_metallic");
    GLint sk_emissive=glGetUniformLocation(skin_prog,"u_emissive");
    GLint sk_normal_tex=glGetUniformLocation(skin_prog,"u_normal_tex");
    GLint sk_has_normal_map=glGetUniformLocation(skin_prog,"u_has_normal_map");
    GLint sk_normal_scale=glGetUniformLocation(skin_prog,"u_normal_scale");
    GLint sk_a_pos=glGetAttribLocation(skin_prog,"a_position");
    GLint sk_a_norm=glGetAttribLocation(skin_prog,"a_normal");
    GLint sk_a_uv=glGetAttribLocation(skin_prog,"a_texcoord");
    GLint sk_a_joints=glGetAttribLocation(skin_prog,"a_joints");
    GLint sk_a_weights=glGetAttribLocation(skin_prog,"a_weights");
    GLint sk_a_tangent=glGetAttribLocation(skin_prog,"a_tangent");
    GLint skinap=glGetAttribLocation(skin_prog,"a_morph_pos");
    GLint skinan=glGetAttribLocation(skin_prog,"a_morph_norm");
printf("Skin attribs: pos=%d norm=%d uv=%d joints=%d wts=%d mpos=%d mnorm=%d\n", sk_a_pos, sk_a_norm, sk_a_uv, sk_a_joints, sk_a_weights, skinap, skinan);

    /* Joint matrices — will be computed per-frame below */

    /* Camera shader uniforms */

    glUseProgram(cam_prog);
    GLint cu_tex=glGetUniformLocation(cam_prog,"u_tex");
    GLint ca_pos=glGetAttribLocation(cam_prog,"a_pos");
    GLint ca_uv=glGetAttribLocation(cam_prog,"a_uv");

    /* Star shader uniforms */
    glUseProgram(star_prog);
    GLint su_time=glGetUniformLocation(star_prog,"u_time");
    GLint sa_pos=glGetAttribLocation(star_prog,"a_pos");

    /* Init camera quad */
    init_camera_quad();
    init_star_quad();

    /* Start threads */
    pthread_create(&g_cam_thread, NULL, camera_thread, NULL);
    pthread_t http_tid;
    pthread_create(&http_tid, NULL, http_thread, NULL);

    glEnable(GL_DEPTH_TEST);

    /* Camera */
    vec3 cam_pos={0,1.2f,4.5f}, cam_tgt={0,0.9f,0};
    float cam_dist=4.5f, cam_yaw=0, cam_pitch=0.25f;
    int dragging=0, last_mx=0, last_my=0;
    struct timespec fs, fe;
    int frame = 0;

    while (g_running) {
        clock_gettime(CLOCK_MONOTONIC, &fs);

        /* No X11 events in headless mode — static camera */

        /* Update camera */
        cam_pos[0]=cam_tgt[0]+cam_dist*cosf(cam_pitch)*sinf(cam_yaw);
        cam_pos[1]=cam_tgt[1]+cam_dist*sinf(cam_pitch);
        cam_pos[2]=cam_tgt[2]+cam_dist*cosf(cam_pitch)*cosf(cam_yaw);

        /* Matrices */
        mat4x4 proj, view, model, mvp;
        mat4x4_perspective(proj, 0.785f, (float)g_sw/g_sh, 0.1f, 100.0f);
        mat4x4_look_at(view, cam_pos, cam_tgt, (vec3){0,1,0});
        mat4x4_identity(model);
        mat4x4_mul(mvp, proj, view); mat4x4_mul(mvp, mvp, model);

        /* Auto-animated morph weights (blink + expression cycle) */
        float auto_morph[MAX_MORPH_GROUPS];
        memset(auto_morph, 0, sizeof(auto_morph));
        {
            float bt = frame * 0.02f;
            /* Blink-like pulse on morph[0] every ~4 seconds */
            float blink_phase = fmodf(bt, 4.0f);
            auto_morph[0] = 0.0f;
            if (blink_phase > 3.75f) {
                float t = (blink_phase - 3.75f) / 0.20f;
                if (t < 0.5f) auto_morph[0] = t * 2.0f;
                else if (t < 1.0f) auto_morph[0] = (1.0f - t) * 2.0f;
            }
            /* Expression wave: 0→1→0 every 8 seconds */
            float wave = (sinf(bt * 0.785f) + 1.0f) * 0.5f;  /* 8s cycle, 0..1 */
            if (auto_morph[0] < 0.1f) auto_morph[0] = wave;  /* expression when not blinking */
        }

        /* Get morph weights from shared state (HTTP overrides auto) */
        float morph_w[MAX_MORPH_GROUPS]; int mc;
        pthread_mutex_lock(&g_state.lock);
        mc = g_state.morph_weight_count;
        memcpy(morph_w, g_state.morph_weights, sizeof(morph_w));
        int has_http = (mc > 0);
        pthread_mutex_unlock(&g_state.lock);

        /* Merge: HTTP overrides, auto fills gaps */
        if (!has_http) {
            mc = g_morph_map_count;
            memcpy(morph_w, auto_morph, sizeof(auto_morph));
        }

        /* Clear */
        glViewport(0, 0, g_sw, g_sh);
        glClearColor(0.04f, 0.03f, 0.08f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

        /* Render stars */
        glUseProgram(star_prog);
        glUniform1f(su_time, frame * 0.05f);
        glBindBuffer(GL_ARRAY_BUFFER, g_star_vbo);
        glVertexAttribPointer(sa_pos, 2, GL_FLOAT, GL_FALSE, 0, 0);
        glEnableVertexAttribArray(sa_pos);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_star_ibo);
        glDisable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE);
        glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, 0);
        glDisable(GL_BLEND);
        glEnable(GL_DEPTH_TEST);

        /* GBM-only: simple head tracking — gentle auto-rotate model */
        {
            float t = frame * 0.01f;
            cam_yaw = sinf(t * 0.3f) * 0.3f;
        }

        /* Animate joints: breathing (spine scale) + nodding (head rotation) */
        {
            float bt = frame * 0.02f;  /* breathing phase */
            float nt = frame * 0.015f; /* nodding phase */

            /* Start from base (static T-pose) */
            memcpy(g_joint_mats, g_joint_base, 256*16*sizeof(float));

            /* Breathing: subtle scale on spine joint */
            if (g_spine_joint >= 0) {
                float breath = 1.0f + sinf(bt) * 0.008f;  /* ±0.8% scale */
                /* Apply Y-scale to spine joint matrix */
                int off = g_spine_joint * 16;
                g_joint_mats[off+1]  *= breath;   /* column 1 (Y) scale */
                g_joint_mats[off+5]  *= breath;
                g_joint_mats[off+9]  *= breath;
                /* Also slightly scale X and Z for natural look */
                float xz = 1.0f + sinf(bt) * 0.003f;
                g_joint_mats[off+0]  *= xz;
                g_joint_mats[off+4]  *= xz;
                g_joint_mats[off+8]  *= xz;
            }

            /* Nodding: subtle rotation on head/neck joint */
            if (g_head_joint >= 0) {
                float nod = sinf(nt) * 0.04f;  /* ±2.3° rotation around X */
                float c = cosf(nod), s = sinf(nod);
                int off = g_head_joint * 16;
                /* Apply X-rotation to upper 3x3 of joint matrix */
                float m1, m2, m4, m5, m7, m8;
                m1 = g_joint_mats[off+1];  m2 = g_joint_mats[off+2];
                m4 = g_joint_mats[off+5];  m5 = g_joint_mats[off+6];
                m7 = g_joint_mats[off+9];  m8 = g_joint_mats[off+10];
                g_joint_mats[off+1]  = c*m1 - s*m2;
                g_joint_mats[off+2]  = s*m1 + c*m2;
                g_joint_mats[off+5]  = c*m4 - s*m5;
                g_joint_mats[off+6]  = s*m4 + c*m5;
                g_joint_mats[off+9]  = c*m7 - s*m8;
                g_joint_mats[off+10] = s*m7 + c*m8;
            }
        }

        /* Render model */
        for (int i = 0; i < g_mesh_count; i++) {
            Mesh *m = &g_mesh[i];
            float mw = (m->has_morph && m->morph_group >= 0 && m->morph_group < mc)
                       ? morph_w[m->morph_group] : 0.0f;

            int use_skin = m->has_skin;  // All skinned meshes

            if (use_skin) {
                glUseProgram(skin_prog);
                glUniformMatrix4fv(sk_u_mvp, 1, GL_FALSE, (const float*)mvp);
                glUniformMatrix4fv(sk_u_model, 1, GL_FALSE, (const float*)model);
                glUniform1f(skinmw, mw);
                glUniform1i(skinhm, m->has_morph && fabsf(mw) > 0.001f);
                glUniformMatrix4fv(skinjm, 256, GL_FALSE, g_joint_mats);
                glUniform4fv(skinbc, 1, m->base_color);
                glUniform1f(sk_rough, m->roughness);
                glUniform1f(sk_metallic, m->metallic);
                glUniform3fv(sk_emissive, 1, m->emissive);
                glUniform1i(sk_has_normal_map, m->has_normal_map);
                glUniform1f(sk_normal_scale, 1.0f);
                glUniform1i(sk_u_has_tex, m->has_tex);
                glUniform1f(skinac, m->alpha_cutoff);
                glUniform1i(skinam, m->alpha_mode);
glUniform3f(skinld, 0.5f, 1.0f, 0.8f);                glUniform3f(skinlc, 1.15f, 1.1f, 1.0f);                glUniform3f(sk_u_ambient, 0.25f, 0.22f, 0.28f);
            } else {
                glUseProgram(prog);
                glUniformMatrix4fv(u_mvp, 1, GL_FALSE, (const float*)mvp);
                glUniformMatrix4fv(u_model, 1, GL_FALSE, (const float*)model);
                glUniform1f(u_morph_weight, mw);
                glUniform1i(u_has_morph, m->has_morph && fabsf(mw) > 0.001f);
                glUniform4fv(u_base_color, 1, m->base_color);
                glUniform1f(u_roughness, m->roughness);
                glUniform1f(u_metallic, m->metallic);
                glUniform3fv(u_emissive, 1, m->emissive);
                glUniform1i(u_has_normal_map, m->has_normal_map);
                glUniform1f(u_normal_scale, 1.0f);
                glUniform1i(u_has_tex, m->has_tex);
                glUniform1f(u_alpha_cutoff, m->alpha_cutoff);
                glUniform1i(u_alpha_mode, m->alpha_mode);
            }

            if (m->alpha_mode == 2) {
                glEnable(GL_BLEND);
                glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                glDepthMask(GL_FALSE);
            } else {
                glDisable(GL_BLEND);
                glDepthMask(GL_TRUE);
            }

            if (m->has_tex) { glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, m->tex); glUniform1i(use_skin ? sk_u_tex : u_tex, 0); }
            if (m->has_normal_map) {
                glActiveTexture(GL_TEXTURE1);
                glBindTexture(GL_TEXTURE_2D, m->normal_tex);
                glUniform1i(use_skin ? sk_normal_tex : u_normal_tex, 1);
            }

            if (use_skin) {
                glBindBuffer(GL_ARRAY_BUFFER, m->vbo_pos);
                glVertexAttribPointer(sk_a_pos, 3, GL_FLOAT, GL_FALSE, 0, 0);
                glEnableVertexAttribArray(sk_a_pos);
                if (m->vbo_norm) { glBindBuffer(GL_ARRAY_BUFFER, m->vbo_norm); glVertexAttribPointer(sk_a_norm, 3, GL_FLOAT, GL_FALSE, 0, 0); glEnableVertexAttribArray(sk_a_norm); }
                else glDisableVertexAttribArray(sk_a_norm);
                if (m->vbo_uv) { glBindBuffer(GL_ARRAY_BUFFER, m->vbo_uv); glVertexAttribPointer(sk_a_uv, 2, GL_FLOAT, GL_FALSE, 0, 0); glEnableVertexAttribArray(sk_a_uv); }
                else glDisableVertexAttribArray(sk_a_uv);
                if (m->vbo_joints) { glBindBuffer(GL_ARRAY_BUFFER, m->vbo_joints); glVertexAttribPointer(sk_a_joints, 4, GL_FLOAT, GL_FALSE, 0, 0); glEnableVertexAttribArray(sk_a_joints); }
                else glDisableVertexAttribArray(sk_a_joints);
                if (m->vbo_weights) { glBindBuffer(GL_ARRAY_BUFFER, m->vbo_weights); glVertexAttribPointer(sk_a_weights, 4, GL_FLOAT, GL_FALSE, 0, 0); glEnableVertexAttribArray(sk_a_weights); }
                else glDisableVertexAttribArray(sk_a_weights);
                if (m->vbo_tangent) { glBindBuffer(GL_ARRAY_BUFFER, m->vbo_tangent); glVertexAttribPointer(sk_a_tangent, 4, GL_FLOAT, GL_FALSE, 0, 0); glEnableVertexAttribArray(sk_a_tangent); }
                else glDisableVertexAttribArray(sk_a_tangent);
                if (m->has_morph && m->vbo_morph_pos) {
                    glBindBuffer(GL_ARRAY_BUFFER, m->vbo_morph_pos);
                    glVertexAttribPointer(skinap, 3, GL_FLOAT, GL_FALSE, 0, 0);
                    glEnableVertexAttribArray(skinap);
                    if (m->vbo_morph_norm) { glBindBuffer(GL_ARRAY_BUFFER, m->vbo_morph_norm); glVertexAttribPointer(skinan, 3, GL_FLOAT, GL_FALSE, 0, 0); glEnableVertexAttribArray(skinan); }
                    else glDisableVertexAttribArray(skinan);
                } else {
                    glDisableVertexAttribArray(skinap);
                    glDisableVertexAttribArray(skinan);
                }
            } else {
                glBindBuffer(GL_ARRAY_BUFFER, m->vbo_pos);
                glVertexAttribPointer(a_pos, 3, GL_FLOAT, GL_FALSE, 0, 0);
                glEnableVertexAttribArray(a_pos);
                if (m->vbo_norm) { glBindBuffer(GL_ARRAY_BUFFER, m->vbo_norm); glVertexAttribPointer(a_norm, 3, GL_FLOAT, GL_FALSE, 0, 0); glEnableVertexAttribArray(a_norm); }
                else glDisableVertexAttribArray(a_norm);
                if (m->vbo_uv) { glBindBuffer(GL_ARRAY_BUFFER, m->vbo_uv); glVertexAttribPointer(a_uv, 2, GL_FLOAT, GL_FALSE, 0, 0); glEnableVertexAttribArray(a_uv); }
                else glDisableVertexAttribArray(a_uv);
                if (m->vbo_tangent) { glBindBuffer(GL_ARRAY_BUFFER, m->vbo_tangent); glVertexAttribPointer(a_tangent, 4, GL_FLOAT, GL_FALSE, 0, 0); glEnableVertexAttribArray(a_tangent); }
                else glDisableVertexAttribArray(a_tangent);
                if (m->has_morph && m->vbo_morph_pos) {
                    glBindBuffer(GL_ARRAY_BUFFER, m->vbo_morph_pos);
                    glVertexAttribPointer(a_morph_pos, 3, GL_FLOAT, GL_FALSE, 0, 0);
                    glEnableVertexAttribArray(a_morph_pos);
                    if (m->vbo_morph_norm) { glBindBuffer(GL_ARRAY_BUFFER, m->vbo_morph_norm); glVertexAttribPointer(a_morph_norm, 3, GL_FLOAT, GL_FALSE, 0, 0); glEnableVertexAttribArray(a_morph_norm); }
                    else glDisableVertexAttribArray(a_morph_norm);
                } else {
                    glDisableVertexAttribArray(a_morph_pos);
                    glDisableVertexAttribArray(a_morph_norm);
                }
            }

            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m->vbo_idx);
            glDrawElements(GL_TRIANGLES, m->index_count, GL_UNSIGNED_SHORT, 0);
        }
        glDepthMask(GL_TRUE);

        /* Camera overlay */
        update_camera_texture();
        if (g_cam_tex) {
            glUseProgram(cam_prog);
            glDisable(GL_DEPTH_TEST);
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, g_cam_tex);
            glUniform1i(cu_tex, 0);
            glBindBuffer(GL_ARRAY_BUFFER, g_cam_quad_vbo);
            glVertexAttribPointer(ca_pos, 2, GL_FLOAT, GL_FALSE, 4*sizeof(float), 0);
            glEnableVertexAttribArray(ca_pos);
            glVertexAttribPointer(ca_uv, 2, GL_FLOAT, GL_FALSE, 4*sizeof(float), (void*)(2*sizeof(float)));
            glEnableVertexAttribArray(ca_uv);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_cam_quad_ibo);
            glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, 0);
            glDisable(GL_BLEND);
            glEnable(GL_DEPTH_TEST);
        }

        glFinish();

        frame++;
        clock_gettime(CLOCK_MONOTONIC, &fe);
        long el = (fe.tv_sec-fs.tv_sec)*1000000L + (fe.tv_nsec-fs.tv_nsec)/1000L;

        /* Frame counter + pixel check */
        if (frame > 0 && frame % 100 == 0) {
            unsigned char px[4];
            glReadPixels(g_sw/2, g_sh/2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
            printf("F%d %ldus PXL R=%d G=%d B=%d\n", frame, el, px[0], px[1], px[2]);
        }
        if (el < FRAME_US) usleep(FRAME_US - el);
    }

    g_running = 0;
    pthread_join(http_tid, NULL);
    pthread_join(g_cam_thread, NULL);

    if (g_data) cgltf_free(g_data);
    eglDestroyContext(ed, ctx); eglDestroySurface(ed, surf); eglTerminate(ed);
    printf("Done.\n");
    return 0;
}
