/*
 * VRM Native Renderer v0.26 — DRM Display Output
 * Mali EGL/GLES | glTF 2.0 + VRM | Morph Targets | HTTP Backend | Camera PiP
 * GGX PBR + Normal Maps + MSAA + DRM/KMS direct scanout
 *
 * 编译: gcc -O2 -std=gnu11 -o native_renderer native_renderer_drm.c \
 *         -lEGL -lGLESv2 -lgbm -ldrm -lm -lpthread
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
#include <errno.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm_fourcc.h>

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

/* 2AMate: 智能家居设备状态（由 /state 的 home 区块填充） */
#define UI_MAX_LIGHTS   3
#define UI_MAX_CLIMATES 2
typedef struct {
    char name[48];      /* UTF-8 中文名 */
    char entity[64];
    int on;
    int brightness;     /* 0-100, -1 未知 */
} ui_light_t;
typedef struct {
    char name[48];
    char entity[64];
    int on;
    char mode[16];      /* cool/heat/auto/fan_only/dry/off */
    float temp;         /* 目标温度 */
    float current;      /* 当前温度 */
} ui_climate_t;

/* Shared state between HTTP thread and render thread */
typedef struct {
    float morph_weights[MAX_MORPH_GROUPS];
    int morph_weight_count;
    char expression[64];
    char emotion[64];
    int talking;
    int listening;
    int thinking;
    char reply_text[512];
    float eye_blink;
    /* 2AMate home devices */
    ui_light_t lights[UI_MAX_LIGHTS];
    int light_count;
    ui_climate_t climates[UI_MAX_CLIMATES];
    int climate_count;
    int home_valid;     /* 收到过至少一次 home 区块 */
    pthread_mutex_t lock;
} SharedState;

static SharedState g_state;
volatile int g_running = 1;
static int g_sw = 0, g_sh = 0;  /* set from DRM mode */
static int g_rw = 0, g_rh = 0;  /* logical render resolution */

/* DRM/KMS display state */
static int g_drm_fd = -1;
static struct gbm_device *g_gbm_dev = NULL;
static struct gbm_surface *g_gbm_surf = NULL;
static drmModeModeInfo g_mode;
static uint32_t g_connector_id = 0;
static uint32_t g_encoder_id = 0;
static uint32_t g_crtc_id = 0;
static uint32_t g_fb[2] = {0, 0};   /* double-buffered framebuffers */
static struct gbm_bo *g_prev_bo = NULL;
static int g_buf_idx = 0;

/* FBO portrait rotation */
static GLuint g_fbo = 0, g_fbo_tex = 0, g_fbo_depth = 0;
static GLuint g_rot_vbo = 0, g_rot_ibo = 0;
static GLuint g_rot_prog = 0;
static GLint g_rot_tex_loc = -1, g_rot_pos_loc = -1, g_rot_uv_loc = -1;

/* Skeleton / skinning data */
static cgltf_data *g_data = NULL;
static int g_joint_count = 0;
static int g_joint_nodes[256];
static float g_inv_bind[256*16];
static float g_joint_mats[256*16];
static float g_joint_base[256*16];
static int g_spine_joint = -1;
static int g_head_joint = -1;
static int g_larm_joint = -1;
static int g_rarm_joint = -1;
static int g_blink_idx = -1;
static int g_joy_idx = -1;
static int g_sad_idx = -1;
static int g_surprised_idx = -1;
static int g_mouth_a_idx = -1;
static int g_mouth_i_idx = -1;
static int g_mouth_o_idx = -1;

/* Shaders (unchanged) */
static const char *g_vert_skin_src =
    "attribute vec3 a_position;\n"
    "attribute vec3 a_normal;\n"
    "attribute vec2 a_texcoord;\n"
    "attribute vec4 a_joints;\n"
    "attribute vec4 a_weights;\n"
    "attribute vec3 a_morph_pos0;\n"
    "attribute vec3 a_morph_norm0;\n"
    "attribute vec3 a_morph_pos1;\n"
    "attribute vec3 a_morph_norm1;\n"
    "attribute vec3 a_morph_pos2;\n"
    "attribute vec3 a_morph_norm2;\n"
    "attribute vec3 a_morph_pos3;\n"
    "attribute vec3 a_morph_norm3;\n"
    "uniform mat4 u_mvp;\n"
    "uniform mat4 u_model;\n"
    "uniform mat4 u_joint_mats[256];\n"
    "uniform float u_morph_w[4];\n"
    "varying vec3 v_normal;\n"
    "varying vec2 v_texcoord;\n"
    "varying vec3 v_world_pos;\n"
    "void main() {\n"
    "  vec3 pos = a_position;\n"
    "  vec3 norm = a_normal;\n"
    "  pos += a_morph_pos0 * u_morph_w[0];\n"
    "  pos += a_morph_pos1 * u_morph_w[1];\n"
    "  pos += a_morph_pos2 * u_morph_w[2];\n"
    "  pos += a_morph_pos3 * u_morph_w[3];\n"
    "  norm += a_morph_norm0 * u_morph_w[0];\n"
    "  norm += a_morph_norm1 * u_morph_w[1];\n"
    "  norm += a_morph_norm2 * u_morph_w[2];\n"
    "  norm += a_morph_norm3 * u_morph_w[3];\n"
    "  int j0=int(a_joints.x),j1=int(a_joints.y),j2=int(a_joints.z),j3=int(a_joints.w);\n"
    "  mat4 sm  = u_joint_mats[j0]*a_weights.x;\n"
    "       sm += u_joint_mats[j1]*a_weights.y;\n"
    "       sm += u_joint_mats[j2]*a_weights.z;\n"
    "       sm += u_joint_mats[j3]*a_weights.w;\n"
    "  pos = (sm * vec4(pos, 1.0)).xyz;\n"
    "  norm = mat3(sm) * norm;\n"
    "  vec4 wp = u_model * vec4(pos, 1.0);\n"
    "  v_world_pos = wp.xyz;\n"
    "  v_normal = normalize(mat3(u_model) * norm);\n"
    "  v_texcoord = a_texcoord;\n"
    "  gl_Position = u_mvp * vec4(pos, 1.0);\n"
    "}\n";

static const char *g_vert_src =
    "attribute vec3 a_position;\n"
    "attribute vec3 a_normal;\n"
    "attribute vec2 a_texcoord;\n"
    "attribute vec3 a_morph_pos0;\n"
    "attribute vec3 a_morph_norm0;\n"
    "attribute vec3 a_morph_pos1;\n"
    "attribute vec3 a_morph_norm1;\n"
    "attribute vec3 a_morph_pos2;\n"
    "attribute vec3 a_morph_norm2;\n"
    "attribute vec3 a_morph_pos3;\n"
    "attribute vec3 a_morph_norm3;\n"
    "uniform mat4 u_mvp;\n"
    "uniform mat4 u_model;\n"
    "uniform float u_morph_w[4];\n"
    "varying vec3 v_normal;\n"
    "varying vec2 v_texcoord;\n"
    "varying vec3 v_world_pos;\n"
    "void main() {\n"
    "  vec3 pos = a_position;\n"
    "  vec3 norm = a_normal;\n"
    "  pos += a_morph_pos0 * u_morph_w[0];\n"
    "  pos += a_morph_pos1 * u_morph_w[1];\n"
    "  pos += a_morph_pos2 * u_morph_w[2];\n"
    "  pos += a_morph_pos3 * u_morph_w[3];\n"
    "  norm += a_morph_norm0 * u_morph_w[0];\n"
    "  norm += a_morph_norm1 * u_morph_w[1];\n"
    "  norm += a_morph_norm2 * u_morph_w[2];\n"
    "  norm += a_morph_norm3 * u_morph_w[3];\n"
    "  vec4 wp = u_model * vec4(pos, 1.0);\n"
    "  v_world_pos = wp.xyz;\n"
    "  v_normal = normalize(mat3(u_model) * norm);\n"
    "  v_texcoord = a_texcoord;\n"
    "  gl_Position = u_mvp * vec4(pos, 1.0);\n"
    "}\n";

static const char *g_frag_src =
    "precision highp float;\n"
    "varying vec3 v_normal;\n"
    "varying vec2 v_texcoord;\n"
    "varying vec3 v_world_pos;\n"
    "uniform vec3 u_light_dir;\n"
    "uniform vec3 u_light_color;\n"
    "uniform vec3 u_ambient;\n"
    "uniform vec4 u_base_color;\n"
    "uniform sampler2D u_tex;\n"
    "uniform int u_has_tex;\n"
    "uniform float u_alpha_cutoff;\n"
    "uniform int u_alpha_mode;\n"
    "uniform float u_roughness;\n"
    "uniform float u_metallic;\n"
    "uniform vec3 u_emissive;\n"
    "void main() {\n"
    "  vec3 N = normalize(v_normal);\n"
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

#include "lvgl_ui.h"

/* ================================================================
 * Mesh
 * ================================================================ */
#define MAX_MORPH_PER_MESH 4
typedef struct {
    int index_count;
    GLuint vbo_pos, vbo_norm, vbo_uv, vbo_idx;
    GLuint vbo_morph_pos[MAX_MORPH_PER_MESH];
    GLuint vbo_morph_nrm[MAX_MORPH_PER_MESH];
    GLuint tex;
    int has_tex, has_morph, morph_count;
    float base_color[4];
    float alpha_cutoff;
    int alpha_mode;
    int morph_group[MAX_MORPH_PER_MESH];
    int has_skin;
    GLuint vbo_joints, vbo_weights;
    float roughness, metallic;
    float emissive[3];
} Mesh;

static Mesh g_mesh[MAX_MESHES];
static int g_mesh_count = 0;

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
 * Camera texture loading (from MJPEG stream)
 * ================================================================ */
static pthread_t g_cam_thread;
static unsigned char *g_cam_pixels = NULL;
static int g_cam_w = 0, g_cam_h = 0, g_cam_ready = 0;
static pthread_mutex_t g_cam_lock = PTHREAD_MUTEX_INITIALIZER;
static GLuint g_cam_tex = 0;

static void *camera_thread(void *arg) {
    (void)arg;
    char host[64]; int port = CAMERA_PORT;
    strcpy(host, CAMERA_HOST);

    while (g_running) {
        int sock = socket(AF_INET, SOCK_STREAM, 0);
        if (sock < 0) { usleep(500000); continue; }

        struct timeval tv = {2, 0};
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

        char buf[131072];
        int total = 0;
        while (total < (int)sizeof(buf) - 1) {
            int n = recv(sock, buf + total, sizeof(buf) - 1 - total, 0);
            if (n <= 0) break;
            total += n;
        }
        buf[total] = 0;
        close(sock);

        char *body = strstr(buf, "\r\n\r\n");
        if (!body) { usleep(500000); continue; }
        body += 4;
        int body_len = total - (body - buf);

        char *cl = strstr(buf, "Content-Length:");
        if (cl) {
            int clen = atoi(cl + 15);
            if (clen > 0 && clen < body_len) body_len = clen;
        }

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

        usleep(500000);
    }
    return NULL;
}

/* ================================================================
 * HTTP state update thread
 * ================================================================ */
/* ---- 2AMate: 轻量 JSON 字段提取（仅在 [beg,end) 范围内找 key） ---- */
static char *json_find_key(char *beg, char *end, const char *key) {
    char pat[80];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    char *p = beg;
    while ((p = strstr(p, pat)) && p < end) {
        char *c = p + strlen(pat);
        while (*c == ' ' || *c == '\t') c++;
        if (*c == ':') return c + 1;
        p++;
    }
    return NULL;
}
static int json_get_str(char *beg, char *end, const char *key, char *out, int maxlen) {
    char *v = json_find_key(beg, end, key);
    if (!v) return 0;
    while (*v == ' ') v++;
    if (*v != '"') return 0;
    char *q = strchr(v + 1, '"');
    if (!q || q > end) return 0;
    int len = q - v - 1;
    if (len >= maxlen) len = maxlen - 1;
    memcpy(out, v + 1, len);
    out[len] = 0;
    return 1;
}
static int json_get_bool(char *beg, char *end, const char *key, int dflt) {
    char *v = json_find_key(beg, end, key);
    if (!v) return dflt;
    while (*v == ' ') v++;
    if (!strncmp(v, "true", 4)) return 1;
    if (!strncmp(v, "false", 5)) return 0;
    return dflt;
}
static float json_get_num(char *beg, char *end, const char *key, float dflt) {
    char *v = json_find_key(beg, end, key);
    if (!v) return dflt;
    while (*v == ' ') v++;
    return strtof(v, NULL);
}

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

        char *body = strstr(buf, "\r\n\r\n");
        if (!body) { sleep(1); continue; }
        body += 4;

        /* Talk button: trigger interactive session via HTTP */
        if (g_talk_requested) {
            g_talk_requested = 0;
            int tsock = socket(AF_INET, SOCK_STREAM, 0);
            if (tsock >= 0) {
                struct sockaddr_in taddr;
                memset(&taddr, 0, sizeof(taddr));
                taddr.sin_family = AF_INET;
                taddr.sin_port = htons(HTTP_PORT);
                taddr.sin_addr.s_addr = inet_addr(HTTP_HOST);
                if (connect(tsock, (struct sockaddr*)&taddr, sizeof(taddr)) >= 0) {
                    const char *treq = "GET /interactive/start HTTP/1.0\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
                    send(tsock, treq, strlen(treq), 0);
                }
                close(tsock);
            }
        }

        /* 2AMate: 发送 pending UI action → POST /ui/action */
        {
            char act[256] = {0};
            pthread_mutex_lock(&g_ui_action_lock);
            if (g_ui_action[0]) {
                strncpy(act, g_ui_action, sizeof(act) - 1);
                g_ui_action[0] = 0;
            }
            pthread_mutex_unlock(&g_ui_action_lock);
            if (act[0]) {
                int as = socket(AF_INET, SOCK_STREAM, 0);
                if (as >= 0) {
                    struct sockaddr_in aaddr;
                    memset(&aaddr, 0, sizeof(aaddr));
                    aaddr.sin_family = AF_INET;
                    aaddr.sin_port = htons(HTTP_PORT);
                    aaddr.sin_addr.s_addr = inet_addr(HTTP_HOST);
                    if (connect(as, (struct sockaddr*)&aaddr, sizeof(aaddr)) >= 0) {
                        char hdr[512];
                        int bl = (int)strlen(act);
                        int hl = snprintf(hdr, sizeof(hdr),
                            "POST /ui/action HTTP/1.0\r\nHost: 127.0.0.1\r\n"
                            "Content-Type: application/json\r\n"
                            "Content-Length: %d\r\nConnection: close\r\n\r\n", bl);
                        send(as, hdr, hl, 0);
                        send(as, act, bl, 0);
                        char rbuf[512];
                        recv(as, rbuf, sizeof(rbuf), 0); /* 等响应但不用 */
                    }
                    close(as);
                }
            }
        }
        pthread_mutex_lock(&g_state.lock);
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
        if (strstr(body, "\"talking\":true")) g_state.talking = 1;
        else if (strstr(body, "\"talking\":false")) g_state.talking = 0;
        /* Parse listening */
        { char *lp = strstr(body, "\"listening\""); if (lp) { char *c = strchr(lp, ':'); if (c) g_state.listening = (strstr(c, "true") != NULL); } }
        /* Parse thinking */
        { char *tp = strstr(body, "\"thinking\""); if (tp) { char *c = strchr(tp, ':'); if (c) g_state.thinking = (strstr(c, "true") != NULL); } }
        /* Parse reply_text */
        { char *rp = strstr(body, "\"reply_text\""); if (rp) { char *q1 = strchr(rp, '"'); if (q1) { char *q2 = strchr(q1+1, '"'); if (q2) { char *q3 = strchr(q2+1, '"'); if (q3) { char *q4 = strchr(q3+1, '"'); if (q4 && q4 > q3) { int len = q4-q3-1; if(len>511)len=511; memcpy(g_state.reply_text, q3+1, len); g_state.reply_text[len]=0; }}}}}}

        /* 2AMate: Parse home 区块 {"lights":[...],"climates":[...]} */
        { char *hp = strstr(body, "\"home\"");
          if (hp) {
            /* lights 数组 */
            char *la = strstr(hp, "\"lights\"");
            int n = 0;
            if (la) {
                char *p = strchr(la, '[');
                while (p && n < UI_MAX_LIGHTS) {
                    char *ob = strchr(p, '{');
                    if (!ob) break;
                    char *oe = strchr(ob, '}');
                    if (!oe) break;
                    char *next = strchr(oe, '{');
                    char *arr_end = strchr(oe, ']');
                    if (arr_end && (!next || arr_end < next)) { /* 本对象有效 */ }
                    ui_light_t *L = &g_state.lights[n];
                    L->on = json_get_bool(ob, oe, "on", 0);
                    L->brightness = (int)json_get_num(ob, oe, "brightness", -1);
                    if (!json_get_str(ob, oe, "entity", L->entity, sizeof(L->entity))) break;
                    json_get_str(ob, oe, "name", L->name, sizeof(L->name));
                    n++;
                    if (arr_end && (!next || arr_end < next)) break;
                    p = oe;
                }
            }
            g_state.light_count = n;
            /* climates 数组 */
            char *ca = strstr(hp, "\"climates\"");
            n = 0;
            if (ca) {
                char *p = strchr(ca, '[');
                while (p && n < UI_MAX_CLIMATES) {
                    char *ob = strchr(p, '{');
                    if (!ob) break;
                    char *oe = strchr(ob, '}');
                    if (!oe) break;
                    char *next = strchr(oe, '{');
                    char *arr_end = strchr(oe, ']');
                    ui_climate_t *C = &g_state.climates[n];
                    C->on = json_get_bool(ob, oe, "on", 0);
                    C->temp = json_get_num(ob, oe, "temp", 26.0f);
                    C->current = json_get_num(ob, oe, "current", 0.0f);
                    if (!json_get_str(ob, oe, "entity", C->entity, sizeof(C->entity))) break;
                    json_get_str(ob, oe, "name", C->name, sizeof(C->name));
                    json_get_str(ob, oe, "mode", C->mode, sizeof(C->mode));
                    n++;
                    if (arr_end && (!next || arr_end < next)) break;
                    p = oe;
                }
            }
            g_state.climate_count = n;
            g_state.home_valid = 1;
          }
        }
        pthread_mutex_unlock(&g_state.lock);

        sleep(1);
    }
    return NULL;
}

/* ================================================================
 * Skeleton: compute node world matrix (recursive)
 * ================================================================ */
static void compute_node_world(cgltf_data *data, int ni, float *out) {
    cgltf_node *node = &data->nodes[ni];
    float local[16];
    for (int i = 0; i < 16; i++) local[i] = (i % 5 == 0) ? 1.0f : 0.0f;

    if (node->has_matrix) {
        memcpy(local, node->matrix, 64);
    } else {
        float t[16], r[16], s[16], tmp[16];
        for (int i = 0; i < 16; i++) { t[i]=(i%5==0)?1.0f:0.0f; r[i]=(i%5==0)?1.0f:0.0f; s[i]=(i%5==0)?1.0f:0.0f; }
        if (node->has_scale) { s[0]=node->scale[0]; s[5]=node->scale[1]; s[10]=node->scale[2]; }
        if (node->has_rotation) {
            float x=node->rotation[0], y=node->rotation[1], z=node->rotation[2], w=node->rotation[3];
            r[0]=1-2*y*y-2*z*z; r[1]=2*x*y+2*w*z;   r[2]=2*x*z-2*w*y;
            r[4]=2*x*y-2*w*z;   r[5]=1-2*x*x-2*z*z; r[6]=2*y*z+2*w*x;
            r[8]=2*x*z+2*w*y;   r[9]=2*y*z-2*w*x;   r[10]=1-2*x*x-2*y*y;
        }
        if (node->has_translation) { t[12]=node->translation[0]; t[13]=node->translation[1]; t[14]=node->translation[2]; }
        float *a=tmp, *b=local;
        memcpy(a, s, 64);
        { for(int rr=0;rr<4;rr++)for(int cc=0;cc<4;cc++){b[cc*4+rr]=0;for(int k=0;k<4;k++)b[cc*4+rr]+=r[k*4+rr]*a[cc*4+k];}}
        memcpy(a, b, 64);
        { for(int rr=0;rr<4;rr++)for(int cc=0;cc<4;cc++){b[cc*4+rr]=0;for(int k=0;k<4;k++)b[cc*4+rr]+=t[k*4+rr]*a[cc*4+k];}}
        memcpy(local, b, 64);
    }

    if (node->parent) {
        int pi = (int)(node->parent - data->nodes);
        float parent[16];
        compute_node_world(data, pi, parent);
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
 * DRM/KMS display setup
 * ================================================================ */
static int drm_find_connector(int fd, drmModeRes *res, uint32_t *conn_id, uint32_t *enc_id, uint32_t *crtc_id) {
    for (int i = 0; i < res->count_connectors; i++) {
        drmModeConnector *conn = drmModeGetConnector(fd, res->connectors[i]);
        if (!conn) continue;
        if (conn->connection == DRM_MODE_CONNECTED && conn->count_modes > 0) {
            *conn_id = conn->connector_id;
            *enc_id = conn->encoder_id;
            /* Find a CRTC for this connector */
            if (conn->encoder_id) {
                drmModeEncoder *enc = drmModeGetEncoder(fd, conn->encoder_id);
                if (enc) {
                    *crtc_id = enc->crtc_id;
                    drmModeFreeEncoder(enc);
                }
            }
            /* If no CRTC found via encoder, pick one from resources */
            if (*crtc_id == 0 && res->count_crtcs > 0) {
                *crtc_id = res->crtcs[0];
            }
            printf("DRM: connector %u, encoder %u, crtc %u, mode %dx%d\n",
                   *conn_id, *enc_id, *crtc_id,
                   conn->modes[0].hdisplay, conn->modes[0].vdisplay);
            memcpy(&g_mode, &conn->modes[0], sizeof(drmModeModeInfo));
            drmModeFreeConnector(conn);
            return 0;
        }
        drmModeFreeConnector(conn);
    }
    return -1;
}

static int drm_setup_display(void) {
    g_drm_fd = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
    if (g_drm_fd < 0) {
        perror("open /dev/dri/card0");
        return -1;
    }

    /* Try to become DRM master */
    if (drmSetMaster(g_drm_fd) != 0) {
        fprintf(stderr, "drmSetMaster failed (may already be master), continuing...\n");
    }

    drmModeRes *res = drmModeGetResources(g_drm_fd);
    if (!res) {
        fprintf(stderr, "drmModeGetResources failed\n");
        close(g_drm_fd);
        return -1;
    }

    if (drm_find_connector(g_drm_fd, res, &g_connector_id, &g_encoder_id, &g_crtc_id) != 0) {
        fprintf(stderr, "No connected DRM connector found\n");
        drmModeFreeResources(res);
        close(g_drm_fd);
        return -1;
    }

    drmModeFreeResources(res);

    g_sw = g_mode.hdisplay;
    g_sh = g_mode.vdisplay;
    /* Swap for portrait DSI panel: physical is 1860w×2480h but DRM reports 2480×1860 */
    g_rw = g_sh;   /* render width  = shorter physical side */
    g_rh = g_sw;   /* render height = taller physical side */
    printf("Display: %dx%d (render: %dx%d portrait)\n", g_sw, g_sh, g_rw, g_rh);

    return 0;
}

/* ================================================================
 * DRM page flip: take the GBM bo and make it visible
 * ================================================================ */
static int drm_page_flip(struct gbm_bo *bo) {
    if (!bo) return -1;

    uint32_t handle = gbm_bo_get_handle(bo).u32;
    uint32_t stride = gbm_bo_get_stride(bo);
    uint32_t width = gbm_bo_get_width(bo);
    uint32_t height = gbm_bo_get_height(bo);

    /* Create a dumb framebuffer from the GBM bo */
    uint32_t fb_id = 0;
    int ret = drmModeAddFB(g_drm_fd, width, height, 24, 32, stride, handle, &fb_id);
    if (ret != 0) {
        /* Try XRGB8888 */
        uint32_t fhandles[4] = {handle, 0, 0, 0};
        uint32_t fstrides[4] = {stride, 0, 0, 0};
        uint32_t foffsets[4] = {0, 0, 0, 0};
        ret = drmModeAddFB2(g_drm_fd, width, height, DRM_FORMAT_XRGB8888,
                            fhandles, fstrides, foffsets, &fb_id, 0);
        if (ret != 0) {
            fprintf(stderr, "drmModeAddFB/AddFB2 failed: %s\n", strerror(errno));
            return -1;
        }
    }

    /* Set CRTC directly — Mali/Rockchip doesn't support page flip with GBM bo */
    ret = drmModeSetCrtc(g_drm_fd, g_crtc_id, fb_id, 0, 0,
                         &g_connector_id, 1, &g_mode);
    if (ret != 0) {
        fprintf(stderr, "drmModeSetCrtc failed: %s\n", strerror(errno));
        drmModeRmFB(g_drm_fd, fb_id);
        return -1;
    }

    /* Free old framebuffer */
    if (g_fb[g_buf_idx] != 0) {
        drmModeRmFB(g_drm_fd, g_fb[g_buf_idx]);
    }
    g_fb[g_buf_idx] = fb_id;
    g_buf_idx ^= 1;

    return 0;
}

/* ================================================================
 * Model loading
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

            float *pos = NULL, *nrm = NULL, *uv = NULL;
            unsigned short *idx = NULL;
            int vc = 0, ic = 0;

            cgltf_accessor *ia = pr->indices;
            if (ia) {
                ic = (int)ia->count;
                idx = malloc(ic * sizeof(unsigned short));
                for (int i = 0; i < ic; i++) idx[i] = (unsigned short)cgltf_accessor_read_index(ia, i);
            }

            float *morph_pos = NULL, *morph_nrm = NULL;
            int has_morph = 0;

            for (size_t ai = 0; ai < pr->attributes_count; ai++) {
                cgltf_attribute *a = &pr->attributes[ai];
                cgltf_accessor *ac = a->data;
                if (vc == 0) vc = (int)ac->count;

                if (a->type == cgltf_attribute_type_position) {
                    pos = malloc(vc * 3 * sizeof(float));
                    for (int i = 0; i < vc; i++) cgltf_accessor_read_float(ac, i, &pos[i*3], 3);
                } else if (a->type == cgltf_attribute_type_normal) {
                    nrm = malloc(vc * 3 * sizeof(float));
                    for (int i = 0; i < vc; i++) cgltf_accessor_read_float(ac, i, &nrm[i*3], 3);
                } else if (a->type == cgltf_attribute_type_texcoord) {
                    uv = malloc(vc * 2 * sizeof(float));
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

            /* Morph targets: Face meshes load 4 targets (blink + mouth A/I/O) */
            if (pr->targets_count > 0) {
                const char* mname = cm->name ? cm->name : "";
                int is_face = (strstr(mname, "Face") && pr->targets_count > 33);
                int tgt_idx[4] = {12, 29, 30, 33};  /* EYE_Close, MTH_A, MTH_I, MTH_O */
                int num_targets = is_face ? 4 : 1;

                for (int ti = 0; ti < num_targets; ti++) {
                    int tidx = is_face ? tgt_idx[ti] : 0;
                    cgltf_morph_target *mt = &pr->targets[tidx];
                    float *mpos = NULL, *mnrm = NULL;
                    int cnt = 0;
                    for (size_t ai = 0; ai < mt->attributes_count; ai++) {
                        cgltf_attribute *a = &mt->attributes[ai];
                        cgltf_accessor *ac = a->data;
                        cnt = (int)ac->count;
                        if (a->type == cgltf_attribute_type_position) {
                            mpos = malloc(cnt*3*sizeof(float));
                            for (int i = 0; i < cnt; i++) cgltf_accessor_read_float(ac, i, &mpos[i*3], 3);
                        } else if (a->type == cgltf_attribute_type_normal) {
                            mnrm = malloc(cnt*3*sizeof(float));
                            for (int i = 0; i < cnt; i++) cgltf_accessor_read_float(ac, i, &mnrm[i*3], 3);
                        }
                    }
                    if (mpos && cnt > 0) {
                        has_morph = 1;
                        m->morph_count++;
                        glGenBuffers(1, &m->vbo_morph_pos[ti]); glBindBuffer(GL_ARRAY_BUFFER, m->vbo_morph_pos[ti]);
                        glBufferData(GL_ARRAY_BUFFER, cnt*3*sizeof(float), mpos, GL_STATIC_DRAW);
                        if (mnrm) {
                            glGenBuffers(1, &m->vbo_morph_nrm[ti]); glBindBuffer(GL_ARRAY_BUFFER, m->vbo_morph_nrm[ti]);
                            glBufferData(GL_ARRAY_BUFFER, cnt*3*sizeof(float), mnrm, GL_STATIC_DRAW);
                        }
                        free(mpos); free(mnrm);
                    }
                }
                if (is_face) {
                    if (g_blink_idx < 0) g_blink_idx = 0;
                    if (g_mouth_a_idx < 0) g_mouth_a_idx = 1;
                    if (g_mouth_i_idx < 0) g_mouth_i_idx = 2;
                    if (g_mouth_o_idx < 0) g_mouth_o_idx = 3;
                }
                if (has_morph) m->has_morph = 1;
            }
            if (!pos || !ic) { free(pos);free(nrm);free(uv);free(idx);free(morph_pos);free(morph_nrm); continue; }
            if (!idx && vc>0) { ic=vc; idx=malloc(ic*sizeof(unsigned short)); for(int i=0;i<ic;i++)idx[i]=i; }

            glGenBuffers(1, &m->vbo_pos); glBindBuffer(GL_ARRAY_BUFFER, m->vbo_pos);
            glBufferData(GL_ARRAY_BUFFER, vc*3*sizeof(float), pos, GL_STATIC_DRAW);
            if (nrm) { glGenBuffers(1, &m->vbo_norm); glBindBuffer(GL_ARRAY_BUFFER, m->vbo_norm);
                glBufferData(GL_ARRAY_BUFFER, vc*3*sizeof(float), nrm, GL_STATIC_DRAW); }
            if (uv)  { glGenBuffers(1, &m->vbo_uv); glBindBuffer(GL_ARRAY_BUFFER, m->vbo_uv);
                glBufferData(GL_ARRAY_BUFFER, vc*2*sizeof(float), uv, GL_STATIC_DRAW); }
            glGenBuffers(1, &m->vbo_idx); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m->vbo_idx);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, ic*sizeof(unsigned short), idx, GL_STATIC_DRAW);
            m->index_count = ic;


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
            }

            printf("  Mesh[%d] %d verts %d idx tex=%d morph=%d cnt=%d alpha=%d rough=%.2f metal=%.2f\n",
                   g_mesh_count, vc, ic, m->has_tex, m->has_morph, m->morph_count, m->alpha_mode, m->roughness, m->metallic);

            free(pos); free(nrm); free(uv); free(idx);
            free(morph_pos); free(morph_nrm);
            g_mesh_count++;
        }
    }

    printf("Loaded %d meshes, %d morph groups\n", g_mesh_count, g_morph_map_count);
    for (int i = 0; i < g_morph_map_count; i++)
        printf("  Morph[%d]: %s\n", i, g_morph_map[i].name);

    g_joint_count = 0;
    g_data = data;
    if (data->skins_count > 0) {
        cgltf_skin *skin = &data->skins[0];
        g_joint_count = (int)skin->joints_count;
        if (g_joint_count > 256) g_joint_count = 256;
        for (int j = 0; j < g_joint_count; j++) {
            g_joint_nodes[j] = (int)(skin->joints[j] - data->nodes);
            if (skin->inverse_bind_matrices) {
                cgltf_accessor_read_float(skin->inverse_bind_matrices, j, &g_inv_bind[j*16], 16);
            } else {
                for (int k = 0; k < 16; k++) g_inv_bind[j*16+k] = (k%5==0)?1.0f:0.0f;
            }
        }
        /* Use default VRM A-pose — no arm rotation (matches Web V0.19) */
        /* Detect UpperArm joints for future animation use */
        for (int j = 0; j < g_joint_count; j++) {
            cgltf_node *node = &data->nodes[g_joint_nodes[j]];
            const char *nm = node->name ? node->name : "";
            if (strstr(nm, "UpperArm")) {
                if (strstr(nm, "_L_")) g_larm_joint = j;
                if (strstr(nm, "_R_")) g_rarm_joint = j;
            }
        }
        for (int j = 0; j < g_joint_count; j++) {
            float world[16];
            compute_node_world(data, g_joint_nodes[j], world);
            for (int rr = 0; rr < 4; rr++)
                for (int cc = 0; cc < 4; cc++) {
                    g_joint_mats[j*16+cc*4+rr] = 0;
                    for (int k = 0; k < 4; k++)
                        g_joint_mats[j*16+cc*4+rr] += world[k*4+rr] * g_inv_bind[j*16+cc*4+k];
                }
        }
        memcpy(g_joint_base, g_joint_mats, 256*16*sizeof(float));
        /* Morph indices set during mesh loading (blink=0 for face meshes) */
        printf("Morph: blink=%d joy=%d sad=%d surprised=%d mouth_a=%d mouth_i=%d mouth_o=%d\n", g_blink_idx, g_joy_idx, g_sad_idx, g_surprised_idx, g_mouth_a_idx, g_mouth_i_idx, g_mouth_o_idx);

        for (int j = 0; j < g_joint_count; j++) {
            const char *nm = skin->joints[j]->name;
            if (!nm) continue;
            if (g_spine_joint < 0 && (strstr(nm, "Spine") || strstr(nm, "spine") || strstr(nm, "Chest"))) g_spine_joint = j;
            if (g_head_joint < 0 && (strstr(nm, "Head") || strstr(nm, "head") || strstr(nm, "Neck") || strstr(nm, "neck"))) g_head_joint = j;
            if (g_larm_joint < 0 && strstr(nm, "UpperArm") && strstr(nm, "_L_")) g_larm_joint = j;
            if (g_rarm_joint < 0 && strstr(nm, "UpperArm") && strstr(nm, "_R_")) g_rarm_joint = j;
        }
        printf("Skin: %d joints loaded (static T-pose cached)\n", g_joint_count);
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
        printf("  ... (%d total, spine=%d head=%d Larm=%d Rarm=%d)\n", g_joint_count, g_spine_joint, g_head_joint, g_larm_joint, g_rarm_joint);
    }
    return 0;
}

/* ================================================================
 * Star background quad
 * ================================================================ */
static GLuint g_star_vbo = 0, g_star_ibo = 0;

static void init_portrait_fbo() {
    glGenTextures(1, &g_fbo_tex);
    glBindTexture(GL_TEXTURE_2D, g_fbo_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, g_rw, g_rh, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glGenRenderbuffers(1, &g_fbo_depth);
    glBindRenderbuffer(GL_RENDERBUFFER, g_fbo_depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, g_rw, g_rh);

    glGenFramebuffers(1, &g_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_fbo_tex, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, g_fbo_depth);

    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE)
        printf("FBO portrait %dx%d OK\n", g_rw, g_rh);
    else
        fprintf(stderr, "FBO incomplete!\n");
}

static void init_rotate_quad() {
    /* Fullscreen quad with UVs rotated 90° CCW:
     * Portrait FBO (g_rw x g_rh) -> Landscape screen (g_sw x g_sh)
     * Screen BL(-1,-1) -> FBO U=1 V=0, Screen BR(1,-1) -> U=1 V=1,
     * Screen TR(1, 1)  -> FBO U=0 V=1, Screen TL(-1,1)  -> U=0 V=0 */
    float verts[] = {
        -1,-1, 1,0,  1,-1, 1,1,  1,1, 0,1,  -1,1, 0,0,
    };
    unsigned short idxs[] = {0,1,2, 0,2,3};
    glGenBuffers(1, &g_rot_vbo); glBindBuffer(GL_ARRAY_BUFFER, g_rot_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);
    glGenBuffers(1, &g_rot_ibo); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_rot_ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(idxs), idxs, GL_STATIC_DRAW);
}

static GLuint g_gnd_vbo = 0, g_gnd_ibo = 0;
static int g_gnd_idx_count = 0;

static void init_ground() {
    /* Circle ground: radius 1.6, 32 segments, flat on XZ plane */
    const int segs = 32;
    const float r = 1.6f;
    const int vc = segs + 1;  /* center + ring */
    float *verts = malloc(vc * 3 * sizeof(float));
    unsigned short *idxs = malloc(segs * 3 * sizeof(unsigned short));

    /* Center vertex at (0, 0, 0) */
    verts[0] = 0; verts[1] = 0; verts[2] = 0;

    /* Ring vertices */
    for (int i = 0; i < segs; i++) {
        float a = (float)i / segs * 6.2831853f;
        verts[(i+1)*3+0] = cosf(a) * r;
        verts[(i+1)*3+1] = 0;
        verts[(i+1)*3+2] = sinf(a) * r;
    }

    /* Triangle fan: center + two consecutive ring vertices */
    for (int i = 0; i < segs; i++) {
        idxs[i*3+0] = 0;
        idxs[i*3+1] = (unsigned short)(i + 1);
        idxs[i*3+2] = (unsigned short)((i + 1) % segs + 1);
    }
    g_gnd_idx_count = segs * 3;

    glGenBuffers(1, &g_gnd_vbo); glBindBuffer(GL_ARRAY_BUFFER, g_gnd_vbo);
    glBufferData(GL_ARRAY_BUFFER, vc * 3 * sizeof(float), verts, GL_STATIC_DRAW);
    glGenBuffers(1, &g_gnd_ibo); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_gnd_ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, segs * 3 * sizeof(unsigned short), idxs, GL_STATIC_DRAW);
    free(verts); free(idxs);
}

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
    float s = 0.25f;
    float x0 = 1.0f - s*2, y0 = -1.0f, x1 = 1.0f, y1 = -1.0f + s*2*((float)g_rw/g_rh);
    float verts[] = {
        x0, y0, 0.0f, 1.0f,
        x1, y0, 1.0f, 1.0f,
        x1, y1, 1.0f, 0.0f,
        x0, y1, 0.0f, 0.0f,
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

    memset(&g_state, 0, sizeof(g_state));
    pthread_mutex_init(&g_state.lock, NULL);
    strcpy(g_state.emotion, "neutral");

    /* === DRM/KMS display setup === */
    if (drm_setup_display() != 0) {
        fprintf(stderr, "DRM display setup failed\n");
        return 1;
    }

    /* === EGL + GBM === */
    setvbuf(stdout, NULL, _IONBF, 0);

    g_gbm_dev = gbm_create_device(g_drm_fd);
    if (!g_gbm_dev) {
        fprintf(stderr, "gbm_create_device failed\n");
        return 1;
    }

    typedef EGLDisplay (*PFN)(EGLenum, void*, const EGLint*);
    PFN getPlat = (PFN)eglGetProcAddress("eglGetPlatformDisplayEXT");
    EGLDisplay ed = getPlat(EGL_PLATFORM_GBM_KHR, g_gbm_dev, NULL);
    if (ed == EGL_NO_DISPLAY) { fprintf(stderr, "EGL GBM failed\n"); return 1; }
    eglInitialize(ed, NULL, NULL);

    EGLint ca[] = {EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
                   EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
                   EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
                   EGL_DEPTH_SIZE, 24, EGL_NONE};
    EGLConfig cfg; EGLint nc;
    eglChooseConfig(ed, ca, &cfg, 1, &nc);

    /* Create GBM surface for scanout */
    g_gbm_surf = gbm_surface_create(g_gbm_dev, g_sw, g_sh,
                                     GBM_FORMAT_XRGB8888,
                                     GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING);
    if (!g_gbm_surf) {
        fprintf(stderr, "gbm_surface_create failed\n");
        return 1;
    }

    EGLSurface surf = eglCreateWindowSurface(ed, cfg, (EGLNativeWindowType)g_gbm_surf, NULL);
    if (surf == EGL_NO_SURFACE) {
        fprintf(stderr, "eglCreateWindowSurface failed: 0x%x\n", eglGetError());
        return 1;
    }

    EGLint ctxa[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLContext ctx = eglCreateContext(ed, cfg, EGL_NO_CONTEXT, ctxa);
    eglMakeCurrent(ed, surf, surf, ctx);
    printf("GPU: %s | GL: %s | Display: %dx%d (render: %dx%d)\n",
           glGetString(GL_RENDERER), glGetString(GL_VERSION), g_sw, g_sh, g_rw, g_rh);

    /* Load model */
    if (load_model(argv[1]) != 0) return 1;

    /* Shaders */
    GLuint prog = create_program(g_vert_src, g_frag_src);
    GLuint cam_prog = create_program(g_cam_vert, g_cam_frag);
    GLuint star_prog = create_program(g_star_vert, g_star_frag);
    GLuint skin_prog = create_program(g_vert_skin_src, g_frag_src);

    glUseProgram(prog);
    GLint u_mvp=glGetUniformLocation(prog,"u_mvp");
    GLint u_model=glGetUniformLocation(prog,"u_model");
    GLint u_morph_w=glGetUniformLocation(prog,"u_morph_w");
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
    GLint a_pos=glGetAttribLocation(prog,"a_position");
    GLint a_norm=glGetAttribLocation(prog,"a_normal");
    GLint a_uv=glGetAttribLocation(prog,"a_texcoord");
    GLint a_morph_p0=glGetAttribLocation(prog,"a_morph_pos0");
    GLint a_morph_n0=glGetAttribLocation(prog,"a_morph_norm0");
    GLint a_morph_p1=glGetAttribLocation(prog,"a_morph_pos1");
    GLint a_morph_n1=glGetAttribLocation(prog,"a_morph_norm1");
    GLint a_morph_p2=glGetAttribLocation(prog,"a_morph_pos2");
    GLint a_morph_n2=glGetAttribLocation(prog,"a_morph_norm2");
    GLint a_morph_p3=glGetAttribLocation(prog,"a_morph_pos3");
    GLint a_morph_n3=glGetAttribLocation(prog,"a_morph_norm3");
    glUniform3f(u_light_dir, 0.5f, 1.0f, 0.8f);
    glUniform3f(u_light_color, 1.15f, 1.1f, 1.0f);
    glUniform3f(u_ambient, 0.25f, 0.22f, 0.28f);

    glUseProgram(skin_prog);
    GLint sk_u_mvp=glGetUniformLocation(skin_prog,"u_mvp");
    GLint sk_u_model=glGetUniformLocation(skin_prog,"u_model");
    GLint sk_u_morph_w=glGetUniformLocation(skin_prog,"u_morph_w");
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
    GLint sk_a_pos=glGetAttribLocation(skin_prog,"a_position");
    GLint sk_a_norm=glGetAttribLocation(skin_prog,"a_normal");
    GLint sk_a_uv=glGetAttribLocation(skin_prog,"a_texcoord");
    GLint sk_a_joints=glGetAttribLocation(skin_prog,"a_joints");
    GLint sk_a_weights=glGetAttribLocation(skin_prog,"a_weights");
    GLint sk_a_mp0=glGetAttribLocation(skin_prog,"a_morph_pos0");
    GLint sk_a_mn0=glGetAttribLocation(skin_prog,"a_morph_norm0");
    GLint sk_a_mp1=glGetAttribLocation(skin_prog,"a_morph_pos1");
    GLint sk_a_mn1=glGetAttribLocation(skin_prog,"a_morph_norm1");
    GLint sk_a_mp2=glGetAttribLocation(skin_prog,"a_morph_pos2");
    GLint sk_a_mn2=glGetAttribLocation(skin_prog,"a_morph_norm2");
    GLint sk_a_mp3=glGetAttribLocation(skin_prog,"a_morph_pos3");
    GLint sk_a_mn3=glGetAttribLocation(skin_prog,"a_morph_norm3");
    printf("Skin attribs: pos=%d norm=%d uv=%d joints=%d wts=%d mpos=%d mnorm=%d\n",
           sk_a_pos, sk_a_norm, sk_a_uv, sk_a_joints, sk_a_weights, sk_a_mp0, sk_a_mn0);

    glUseProgram(cam_prog);
    GLint cu_tex=glGetUniformLocation(cam_prog,"u_tex");
    GLint ca_pos=glGetAttribLocation(cam_prog,"a_pos");
    GLint ca_uv=glGetAttribLocation(cam_prog,"a_uv");

    glUseProgram(star_prog);
    GLint su_time=glGetUniformLocation(star_prog,"u_time");
    GLint sa_pos=glGetAttribLocation(star_prog,"a_pos");

    /* Rotate-blit shader */
    g_rot_prog = create_program(g_cam_vert, g_cam_frag);
    lvgl_ui_init();
    glUseProgram(g_rot_prog);
    g_rot_tex_loc = glGetUniformLocation(g_rot_prog, "u_tex");
    g_rot_pos_loc = glGetAttribLocation(g_rot_prog, "a_pos");
    g_rot_uv_loc   = glGetAttribLocation(g_rot_prog, "a_uv");

    init_portrait_fbo();
    init_rotate_quad();
    init_camera_quad();
    init_star_quad();
    init_ground();

    pthread_create(&g_cam_thread, NULL, camera_thread, NULL);
    pthread_t http_tid;
    pthread_create(&http_tid, NULL, http_thread, NULL);

    glEnable(GL_DEPTH_TEST);

    /* Camera */
    vec3 cam_pos={0,1.2f,4.5f}, cam_tgt={0,0.9f,0};
    float cam_dist=4.5f, cam_yaw=0, cam_pitch=0.25f;
    struct timespec fs, fe;
    int frame = 0;

    while (g_running) {
        clock_gettime(CLOCK_MONOTONIC, &fs);

        cam_pos[0]=cam_tgt[0]+cam_dist*cosf(cam_pitch)*sinf(cam_yaw);
        cam_pos[1]=cam_tgt[1]+cam_dist*sinf(cam_pitch);
        cam_pos[2]=cam_tgt[2]+cam_dist*cosf(cam_pitch)*cosf(cam_yaw);

        mat4x4 proj, view, model, mvp;
        mat4x4_perspective(proj, 0.785f, (float)g_rw/g_rh, 0.1f, 100.0f);
        mat4x4_look_at(view, cam_pos, cam_tgt, (vec3){0,1,0});
        /* Rotate model 180° around Y to face the camera */
        mat4x4_rotate_Y(model, (mat4x4){
            1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1
        }, 3.14159265f);
        mat4x4_mul(mvp, proj, view); mat4x4_mul(mvp, mvp, model);

        float auto_morph[MAX_MORPH_GROUPS];
        memset(auto_morph, 0, sizeof(auto_morph));
        {
            /* Blink: brief eye-close every 3-5 seconds (matching Web V0.19) */
            static float blink_next = 3.0f;
            static float blink_timer = 0.0f;
            static int blink_state = 0; /* 0=open, 1=closing, 2=closed, 3=opening */
            float dt = 1.0f / 20.0f;  /* ~20 FPS */

            blink_timer += dt;
            if (blink_state == 0 && blink_timer >= blink_next) {
                blink_state = 1;  /* start closing */
                blink_timer = 0.0f;
            }

            float blink_val = 0.0f;
            if (blink_state == 1) {
                /* Close over 0.08s */
                blink_val = blink_timer / 0.08f;
                if (blink_val >= 1.0f) { blink_val = 1.0f; blink_state = 2; blink_timer = 0.0f; }
            } else if (blink_state == 2) {
                /* Hold closed for 0.12s */
                blink_val = 1.0f;
                if (blink_timer >= 0.12f) { blink_state = 3; blink_timer = 0.0f; }
            } else if (blink_state == 3) {
                /* Open over 0.08s */
                blink_val = 1.0f - blink_timer / 0.08f;
                if (blink_val <= 0.0f) {
                    blink_val = 0.0f;
                    blink_state = 0;
                    blink_timer = 0.0f;
                    blink_next = 2.5f + ((float)(rand() % 200) / 100.0f); /* 2.5-4.5s */
                }
            }

            if (g_blink_idx >= 0) auto_morph[g_blink_idx] = blink_val;

            /* Joy: subtle ongoing smile */
            if (g_joy_idx >= 0) auto_morph[g_joy_idx] = 0.15f;

            /* Mouth shapes: cyclic open/close during speech (~200ms cycle) */
            if (g_state.talking) {
                /* ~5 Hz jaw cycle: sin^2 for natural open-short/closed-long rhythm */
                float mt = frame * 0.12f;
                float raw = sinf(mt * 6.2832f);
                float jaw = raw * raw; /* 0→1→0, stays near 0 longer (lips closed most of the time) */
                float spread = jaw * 0.6f;      /* mouth_i: slight spread when jaw opens */
                float round  = jaw * jaw * 0.5f; /* mouth_o: rounded shape, peaks only at max open */
                if (g_mouth_a_idx >= 0) auto_morph[g_mouth_a_idx] = jaw;
                if (g_mouth_i_idx >= 0) auto_morph[g_mouth_i_idx] = spread;
                if (g_mouth_o_idx >= 0) auto_morph[g_mouth_o_idx] = round;
            } else {
                if (g_mouth_a_idx >= 0) auto_morph[g_mouth_a_idx] = 0.0f;
                if (g_mouth_i_idx >= 0) auto_morph[g_mouth_i_idx] = 0.0f;
                if (g_mouth_o_idx >= 0) auto_morph[g_mouth_o_idx] = 0.0f;
            }
        }

        float morph_w[MAX_MORPH_GROUPS]; int mc;
        pthread_mutex_lock(&g_state.lock);
        mc = g_state.morph_weight_count;
        memcpy(morph_w, g_state.morph_weights, sizeof(morph_w));
        int has_http = (mc > 0);
        pthread_mutex_unlock(&g_state.lock);

        if (!has_http) {
            mc = g_morph_map_count;
            memcpy(morph_w, auto_morph, sizeof(auto_morph));
        }

        /* === Phase 1: render to portrait FBO === */
        glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
        glViewport(0, 0, g_rw, g_rh);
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

        /* Auto-rotate */
        {
            float t = frame * 0.01f;
            cam_yaw = sinf(t * 0.3f) * 0.3f;
        }

        /* Animate joints */
        {
            float bt = frame * 0.02f;
            float nt = frame * 0.015f;
            memcpy(g_joint_mats, g_joint_base, 256*16*sizeof(float));
            if (g_spine_joint >= 0) {
                float breath = 1.0f + sinf(bt) * 0.008f;
                int off = g_spine_joint * 16;
                g_joint_mats[off+1]  *= breath;
                g_joint_mats[off+5]  *= breath;
                g_joint_mats[off+9]  *= breath;
                float xz = 1.0f + sinf(bt) * 0.003f;
                g_joint_mats[off+0]  *= xz;
                g_joint_mats[off+4]  *= xz;
                g_joint_mats[off+8]  *= xz;
            }
            if (g_head_joint >= 0) {
                float nod = sinf(nt) * 0.04f;
                float c = cosf(nod), s = sinf(nod);
                int off = g_head_joint * 16;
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

        /* Render ground */
        {
            glUseProgram(prog);
            float gnd_model[16], gnd_mvp[16];
            /* Same 180 Y rotation as model, but at y=0 (ground level) */
            mat4x4_rotate_Y(gnd_model, (mat4x4){1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1}, 3.14159265f);
            gnd_model[13] = 0.0f;  /* ground at y=0 */
            mat4x4_mul(gnd_mvp, proj, view);
            mat4x4_mul(gnd_mvp, gnd_mvp, gnd_model);
            
            /* Instead of using the full PBR shader, use a simpler approach:
               render with the static shader but override material via uniforms */
            glUniformMatrix4fv(u_mvp, 1, GL_FALSE, gnd_mvp);
            glUniformMatrix4fv(u_model, 1, GL_FALSE, gnd_model);
            float zero_w[4] = {0,0,0,0};
            glUniform1fv(u_morph_w, 4, zero_w);
            float gnd_color[4] = {0.11f, 0.14f, 0.20f, 1.0f};  /* 0x1c2333 */
            glUniform4fv(u_base_color, 1, gnd_color);
            glUniform1f(u_roughness, 0.9f);
            glUniform1f(u_metallic, 0.1f);
            float zero_e[3] = {0,0,0};
            glUniform3fv(u_emissive, 1, zero_e);
            glUniform1i(u_has_tex, 0);
            glUniform1f(u_alpha_cutoff, 0.0f);
            glUniform1i(u_alpha_mode, 0);
            glUniform3f(u_light_dir, 0.5f, 1.0f, 0.8f);
            glUniform3f(u_light_color, 1.15f, 1.1f, 1.0f);
            glUniform3f(u_ambient, 0.15f, 0.12f, 0.18f);

            glBindBuffer(GL_ARRAY_BUFFER, g_gnd_vbo);
            glVertexAttribPointer(a_pos, 3, GL_FLOAT, GL_FALSE, 0, 0);
            glEnableVertexAttribArray(a_pos);
            glDisableVertexAttribArray(a_norm);
            glDisableVertexAttribArray(a_uv);
            glDisableVertexAttribArray(a_morph_p0); glDisableVertexAttribArray(a_morph_n0);
            glDisableVertexAttribArray(a_morph_p1); glDisableVertexAttribArray(a_morph_n1);
            glDisableVertexAttribArray(a_morph_p2); glDisableVertexAttribArray(a_morph_n2);
            glDisableVertexAttribArray(a_morph_p3); glDisableVertexAttribArray(a_morph_n3);

            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_gnd_ibo);
            glDrawElements(GL_TRIANGLES, g_gnd_idx_count, GL_UNSIGNED_SHORT, 0);
        }

        /* Render model */
        for (int i = 0; i < g_mesh_count; i++) {
            Mesh *m = &g_mesh[i];
            /* morph_w[] is global, applied uniformly to all meshes */

            int use_skin = m->has_skin;

            if (use_skin) {
                glUseProgram(skin_prog);
                glUniformMatrix4fv(sk_u_mvp, 1, GL_FALSE, (const float*)mvp);
                glUniformMatrix4fv(sk_u_model, 1, GL_FALSE, (const float*)model);
                glUniform1fv(sk_u_morph_w, 4, morph_w);
                glUniformMatrix4fv(skinjm, 256, GL_FALSE, g_joint_mats);
                glUniform4fv(skinbc, 1, m->base_color);
                glUniform1f(sk_rough, m->roughness);
                glUniform1f(sk_metallic, m->metallic);
                glUniform3fv(sk_emissive, 1, m->emissive);
                glUniform1i(sk_u_has_tex, m->has_tex);
                glUniform1f(skinac, m->alpha_cutoff);
                glUniform1i(skinam, m->alpha_mode);
                glUniform3f(skinld, 0.5f, 1.0f, 0.8f);
                glUniform3f(skinlc, 1.15f, 1.1f, 1.0f);
                glUniform3f(sk_u_ambient, 0.25f, 0.22f, 0.28f);
            } else {
                glUseProgram(prog);
                glUniformMatrix4fv(u_mvp, 1, GL_FALSE, (const float*)mvp);
                glUniformMatrix4fv(u_model, 1, GL_FALSE, (const float*)model);
                glUniform1fv(u_morph_w, 4, morph_w);
                glUniform4fv(u_base_color, 1, m->base_color);
                glUniform1f(u_roughness, m->roughness);
                glUniform1f(u_metallic, m->metallic);
                glUniform3fv(u_emissive, 1, m->emissive);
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
                if (m->has_morph) {
                    for (int mi = 0; mi < MAX_MORPH_PER_MESH; mi++) {
                        GLint ap = (mi==0)?sk_a_mp0:(mi==1)?sk_a_mp1:(mi==2)?sk_a_mp2:sk_a_mp3;
                        GLint an = (mi==0)?sk_a_mn0:(mi==1)?sk_a_mn1:(mi==2)?sk_a_mn2:sk_a_mn3;
                        if (m->vbo_morph_pos[mi]) {
                            glBindBuffer(GL_ARRAY_BUFFER, m->vbo_morph_pos[mi]);
                            glVertexAttribPointer(ap, 3, GL_FLOAT, GL_FALSE, 0, 0);
                            glEnableVertexAttribArray(ap);
                        } else glDisableVertexAttribArray(ap);
                        if (m->vbo_morph_nrm[mi]) {
                            glBindBuffer(GL_ARRAY_BUFFER, m->vbo_morph_nrm[mi]);
                            glVertexAttribPointer(an, 3, GL_FLOAT, GL_FALSE, 0, 0);
                            glEnableVertexAttribArray(an);
                        } else glDisableVertexAttribArray(an);
                    }
                } else {
                    glDisableVertexAttribArray(sk_a_mp0); glDisableVertexAttribArray(sk_a_mn0);
                    glDisableVertexAttribArray(sk_a_mp1); glDisableVertexAttribArray(sk_a_mn1);
                    glDisableVertexAttribArray(sk_a_mp2); glDisableVertexAttribArray(sk_a_mn2);
                    glDisableVertexAttribArray(sk_a_mp3); glDisableVertexAttribArray(sk_a_mn3);
                }
            } else {
                glBindBuffer(GL_ARRAY_BUFFER, m->vbo_pos);
                glVertexAttribPointer(a_pos, 3, GL_FLOAT, GL_FALSE, 0, 0);
                glEnableVertexAttribArray(a_pos);
                if (m->vbo_norm) { glBindBuffer(GL_ARRAY_BUFFER, m->vbo_norm); glVertexAttribPointer(a_norm, 3, GL_FLOAT, GL_FALSE, 0, 0); glEnableVertexAttribArray(a_norm); }
                else glDisableVertexAttribArray(a_norm);
                if (m->vbo_uv) { glBindBuffer(GL_ARRAY_BUFFER, m->vbo_uv); glVertexAttribPointer(a_uv, 2, GL_FLOAT, GL_FALSE, 0, 0); glEnableVertexAttribArray(a_uv); }
                else glDisableVertexAttribArray(a_uv);
                if (m->has_morph) {
                    for (int mi = 0; mi < MAX_MORPH_PER_MESH; mi++) {
                        GLint ap = (mi==0)?a_morph_p0:(mi==1)?a_morph_p1:(mi==2)?a_morph_p2:a_morph_p3;
                        GLint an = (mi==0)?a_morph_n0:(mi==1)?a_morph_n1:(mi==2)?a_morph_n2:a_morph_n3;
                        if (m->vbo_morph_pos[mi]) {
                            glBindBuffer(GL_ARRAY_BUFFER, m->vbo_morph_pos[mi]);
                            glVertexAttribPointer(ap, 3, GL_FLOAT, GL_FALSE, 0, 0);
                            glEnableVertexAttribArray(ap);
                        } else glDisableVertexAttribArray(ap);
                        if (m->vbo_morph_nrm[mi]) {
                            glBindBuffer(GL_ARRAY_BUFFER, m->vbo_morph_nrm[mi]);
                            glVertexAttribPointer(an, 3, GL_FLOAT, GL_FALSE, 0, 0);
                            glEnableVertexAttribArray(an);
                        } else glDisableVertexAttribArray(an);
                    }
                } else {
                    glDisableVertexAttribArray(a_morph_p0); glDisableVertexAttribArray(a_morph_n0);
                    glDisableVertexAttribArray(a_morph_p1); glDisableVertexAttribArray(a_morph_n1);
                    glDisableVertexAttribArray(a_morph_p2); glDisableVertexAttribArray(a_morph_n2);
                    glDisableVertexAttribArray(a_morph_p3); glDisableVertexAttribArray(a_morph_n3);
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

        /* === Phase 1.5: LVGL UI === */
        lvgl_ui_draw(g_state.listening, g_state.thinking, g_state.talking, g_state.reply_text, g_rw, g_rh);

        /* === Phase 2: blit FBO to screen with rotation === */

        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, g_sw, g_sh);
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        glUseProgram(g_rot_prog);
        glDisable(GL_DEPTH_TEST);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, g_fbo_tex);
        glUniform1i(g_rot_tex_loc, 0);
        glBindBuffer(GL_ARRAY_BUFFER, g_rot_vbo);
        glVertexAttribPointer(g_rot_pos_loc, 2, GL_FLOAT, GL_FALSE, 4*sizeof(float), 0);
        glEnableVertexAttribArray(g_rot_pos_loc);
        glVertexAttribPointer(g_rot_uv_loc, 2, GL_FLOAT, GL_FALSE, 4*sizeof(float), (void*)(2*sizeof(float)));
        glEnableVertexAttribArray(g_rot_uv_loc);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_rot_ibo);
        glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, 0);
        glEnable(GL_DEPTH_TEST);

        glFinish();

        /* === DRM display: swap and page flip === */
        eglSwapBuffers(ed, surf);

        struct gbm_bo *bo = gbm_surface_lock_front_buffer(g_gbm_surf);
        if (bo) {
            drm_page_flip(bo);
            if (g_prev_bo) {
                gbm_surface_release_buffer(g_gbm_surf, g_prev_bo);
            }
            g_prev_bo = bo;
        }

        frame++;
        clock_gettime(CLOCK_MONOTONIC, &fe);
        long el = (fe.tv_sec-fs.tv_sec)*1000000L + (fe.tv_nsec-fs.tv_nsec)/1000L;

        if (frame > 0 && frame % 100 == 0) {
            unsigned char px[4];
            unsigned char fpx[4];
            glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
            glReadPixels(g_rw/2, g_rh/2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, fpx);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            glReadPixels(g_sw/2, g_sh/2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
            printf("F%d %ldus FBO R=%dG=%dB=%d  SCR R=%dG=%dB=%d\n",
                   frame, el, fpx[0], fpx[1], fpx[2], px[0], px[1], px[2]);
        }
        if (el < FRAME_US) usleep(FRAME_US - el);
    }

    g_running = 0;
    pthread_join(http_tid, NULL);
    pthread_join(g_cam_thread, NULL);

    /* Cleanup */
    if (g_prev_bo) gbm_surface_release_buffer(g_gbm_surf, g_prev_bo);
    for (int i = 0; i < 2; i++)
        if (g_fb[i]) drmModeRmFB(g_drm_fd, g_fb[i]);
    if (g_data) cgltf_free(g_data);
    eglDestroyContext(ed, ctx);
    eglDestroySurface(ed, surf);
    eglTerminate(ed);
    if (g_gbm_surf) gbm_surface_destroy(g_gbm_surf);
    if (g_gbm_dev) gbm_device_destroy(g_gbm_dev);
    if (g_drm_fd >= 0) {
        drmDropMaster(g_drm_fd);
        close(g_drm_fd);
    }
    printf("Done.\n");
    return 0;
}
