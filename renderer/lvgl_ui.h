/* LVGL UI overlay for 2AHermes native renderer — v2
 * LVGL renders to a memory buffer (512×768 RGBA), uploaded as GL texture
 * and overlaid into the FBO (portrait space).
 *
 * Must be included AFTER create_program(), g_rw, g_rh definitions.
 */

#ifndef LVGL_UI_H
#define LVGL_UI_H

#include "lv_conf.h"
#include "lvgl/lvgl.h"

#define UI_BUF_W  512
#define UI_BUF_H  768

/* GL resources */
static GLuint g_lv_prog = 0, g_lv_tex = 0, g_lv_vbo = 0, g_lv_ibo = 0;
static GLint  g_lv_pos_loc = -1, g_lv_uv_loc = -1, g_lv_tex_loc = -1;

/* LVGL draw buffer */
static lv_color32_t g_lv_pixels[UI_BUF_W * UI_BUF_H];
static int g_lv_dirty = 1;

/* LVGL widgets */
static lv_obj_t *g_lv_status = NULL;
static lv_obj_t *g_lv_reply  = NULL;
static lv_obj_t *g_lv_hint   = NULL;
static lv_obj_t *g_lv_hud    = NULL;

/* Shaders */
static const char *lv_vs =
    "attribute vec2 a_pos;\n"
    "attribute vec2 a_uv;\n"
    "varying vec2 v_uv;\n"
    "void main(){gl_Position=vec4(a_pos,0,1);v_uv=a_uv;}\n";
static const char *lv_fs =
    "precision mediump float;\n"
    "varying vec2 v_uv;\n"
    "uniform sampler2D u_tex;\n"
    "void main(){gl_FragColor=texture2D(u_tex,v_uv);}\n";

/* LVGL flush callback */
static void lv_flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
    int w = lv_area_get_width(area), h = lv_area_get_height(area);
    lv_color32_t *src = (lv_color32_t *)px_map;
    for (int y = 0; y < h; y++) {
        int dy = area->y1 + y; if (dy < 0 || dy >= UI_BUF_H) continue;
        for (int x = 0; x < w; x++) {
            int dx = area->x1 + x; if (dx < 0 || dx >= UI_BUF_W) continue;
            g_lv_pixels[dy * UI_BUF_W + dx] = src[y * w + x];
        }
    }
    g_lv_dirty = 1;
    lv_display_flush_ready(disp);
}

static void lv_create_widgets(void)
{
    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_0, 0);

    /* Top HUD */
    g_lv_hud = lv_label_create(scr);
    lv_label_set_text(g_lv_hud, "2AHermes");
    lv_obj_set_style_text_color(g_lv_hud, lv_color_hex(0xe6edf3), 0);
    lv_obj_set_style_text_font(g_lv_hud, &lv_font_montserrat_20, 0);
    lv_obj_align(g_lv_hud, LV_ALIGN_TOP_LEFT, 10, 8);

    /* Status */
    g_lv_status = lv_label_create(scr);
    lv_label_set_text(g_lv_status, "IDLE");
    lv_obj_set_style_text_color(g_lv_status, lv_color_hex(0x8b949e), 0);
    lv_obj_align(g_lv_status, LV_ALIGN_TOP_RIGHT, -10, 8);

    /* Reply */
    g_lv_reply = lv_label_create(scr);
    lv_label_set_long_mode(g_lv_reply, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(g_lv_reply, UI_BUF_W - 40);
    lv_obj_set_style_text_color(g_lv_reply, lv_color_hex(0xe6edf3), 0);
    lv_obj_set_style_text_font(g_lv_reply, &lv_font_montserrat_24, 0);
    lv_obj_set_style_bg_color(g_lv_reply, lv_color_hex(0x161b22), 0);
    lv_obj_set_style_bg_opa(g_lv_reply, LV_OPA_80, 0);
    lv_obj_set_style_radius(g_lv_reply, 10, 0);
    lv_obj_set_style_pad_all(g_lv_reply, 10, 0);
    lv_obj_align(g_lv_reply, LV_ALIGN_CENTER, 0, -15);
    lv_obj_add_flag(g_lv_reply, LV_OBJ_FLAG_HIDDEN);

    /* Hint */
    g_lv_hint = lv_label_create(scr);
    lv_label_set_text(g_lv_hint, "Say something...");
    lv_obj_set_style_text_color(g_lv_hint, lv_color_hex(0x484f58), 0);
    lv_obj_align(g_lv_hint, LV_ALIGN_BOTTOM_MID, 0, -8);
}

static uint32_t lv_tick_get_cb(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

/* Talk button state */
static lv_obj_t *g_lv_talk_btn = NULL;
volatile int g_talk_requested = 0;

static void talk_btn_event_cb(lv_event_t *e) {
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        g_talk_requested = 1;
        fprintf(stderr, "TALK button pressed!\n");
    }
}

extern void touch_input_init(void);

void lvgl_ui_init(void) {
    fprintf(stderr, "LVGL init start\n");
    lv_init();
    lv_tick_set_cb(lv_tick_get_cb);

    static lv_color32_t lv_buf1[UI_BUF_W * UI_BUF_H];
    static lv_color32_t lv_buf2[UI_BUF_W * UI_BUF_H];
    lv_display_t *disp = lv_display_create(UI_BUF_W, UI_BUF_H);
    lv_display_set_flush_cb(disp, lv_flush_cb);
    lv_display_set_buffers(disp, lv_buf1, lv_buf2, sizeof(lv_buf1), LV_DISPLAY_RENDER_MODE_DIRECT);

    lv_create_widgets();

    /* TALK button */
    {
        lv_obj_t *scr = lv_scr_act();
        g_lv_talk_btn = lv_button_create(scr);
        lv_obj_t *btn_lbl = lv_label_create(g_lv_talk_btn);
        lv_label_set_text(btn_lbl, "TALK");
        lv_obj_center(btn_lbl);
        lv_obj_set_style_bg_color(g_lv_talk_btn, lv_color_hex(0x238636), 0);
        lv_obj_set_style_radius(g_lv_talk_btn, 20, 0);
        lv_obj_set_size(g_lv_talk_btn, UI_BUF_W - 40, 60);
        lv_obj_align(g_lv_talk_btn, LV_ALIGN_BOTTOM_MID, 0, -20);
        lv_obj_add_event_cb(g_lv_talk_btn, talk_btn_event_cb, LV_EVENT_CLICKED, NULL);
    }

    /* Touch input */
    touch_input_init();

    g_lv_dirty = 1;

    g_lv_prog = create_program(lv_vs, lv_fs);
    g_lv_pos_loc = glGetAttribLocation(g_lv_prog, "a_pos");
    g_lv_uv_loc  = glGetAttribLocation(g_lv_prog, "a_uv");
    g_lv_tex_loc = glGetUniformLocation(g_lv_prog, "u_tex");

    float q[] = {-1,-1, 0,0,  1,-1, 1,0,  1,0, 1,1,  -1,0, 0,1};
    unsigned short idx[] = {0,1,2, 0,2,3};
    glGenBuffers(1, &g_lv_vbo); glBindBuffer(GL_ARRAY_BUFFER, g_lv_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(q), q, GL_DYNAMIC_DRAW);
    glGenBuffers(1, &g_lv_ibo); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_lv_ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(idx), idx, GL_STATIC_DRAW);

    glGenTextures(1, &g_lv_tex);
    glBindTexture(GL_TEXTURE_2D, g_lv_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, UI_BUF_W, UI_BUF_H, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, g_lv_pixels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    printf("LVGL UI initialized: %dx%d\n", UI_BUF_W, UI_BUF_H);
}

/* Called each frame: tick LVGL, update from state, draw into FBO.
 * Must be called with FBO bound. rw/rh = g_rw/g_rh from main. */
void lvgl_ui_draw(int listening, int thinking, int talking,
                  const char *reply_text, int rw, int rh)
{
    if (!g_lv_prog || rw <= 0 || rh <= 0) return;

    lv_tick_inc(16);
    lv_timer_handler();

    /* Update status label */
    if (listening) {
        lv_label_set_text(g_lv_status, "LISTENING");
        lv_obj_set_style_text_color(g_lv_status, lv_color_hex(0x00ff66), 0);
    } else if (thinking) {
        lv_label_set_text(g_lv_status, "THINKING");
        lv_obj_set_style_text_color(g_lv_status, lv_color_hex(0x4f8cff), 0);
    } else if (talking) {
        lv_label_set_text(g_lv_status, "SPEAKING");
        lv_obj_set_style_text_color(g_lv_status, lv_color_hex(0xffaa44), 0);
    } else {
        lv_label_set_text(g_lv_status, "IDLE");
        lv_obj_set_style_text_color(g_lv_status, lv_color_hex(0x8b949e), 0);
    }

    /* Update reply */
    if (reply_text && reply_text[0]) {
        lv_label_set_text(g_lv_reply, reply_text);
        lv_obj_clear_flag(g_lv_reply, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(g_lv_reply, LV_OBJ_FLAG_HIDDEN);
    }

    /* Upload dirty pixels */
    if (g_lv_dirty) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, g_lv_tex);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, UI_BUF_W, UI_BUF_H,
                        GL_RGBA, GL_UNSIGNED_BYTE, g_lv_pixels);
        g_lv_dirty = 0;
    }

    /* Compute quad: full width, bottom-aligned, preserve aspect */
    float pix_h = (float)rw * UI_BUF_H / UI_BUF_W;
    if (pix_h > rh) pix_h = rh;
    float yt = -1.0f + 2.0f * pix_h / (float)rh;

    float q[16] = {-1,-1, 0,0,  1,-1, 1,0,  1,yt, 1,1,  -1,yt, 0,1};

    glUseProgram(g_lv_prog);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_DEPTH_TEST);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_lv_tex);
    glUniform1i(g_lv_tex_loc, 0);

    glBindBuffer(GL_ARRAY_BUFFER, g_lv_vbo);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(q), q);
    glVertexAttribPointer(g_lv_pos_loc, 2, GL_FLOAT, GL_FALSE, 4*sizeof(float), 0);
    glEnableVertexAttribArray(g_lv_pos_loc);
    glVertexAttribPointer(g_lv_uv_loc, 2, GL_FLOAT, GL_FALSE, 4*sizeof(float), (void*)(2*sizeof(float)));
    glEnableVertexAttribArray(g_lv_uv_loc);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_lv_ibo);
    glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, 0);

    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

#endif
