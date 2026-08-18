/* LVGL UI overlay for 2AMate — 智能家居数字人面板
 * 512×768 RGBA buffer → GL texture → FBO (portrait space).
 *
 * 布局: 顶栏(标题+状态) / 灯卡片行 / 空调卡片 / 回复框 / TALK 按钮
 * 中文: FreeType 运行时加载 NotoSansSC，Montserrat 兜底英文数字
 *
 * Must be included AFTER create_program(), g_rw, g_rh, g_state definitions.
 */

#ifndef LVGL_UI_H
#define LVGL_UI_H

#include <stdint.h>
#include "lv_conf.h"
#include "lvgl/lvgl.h"

#define UI_BUF_W  512
#define UI_BUF_H  768
#define CN_FONT_PATH  "/opt/2amate/renderer/fonts/NotoSansSC-Regular.ttf"

/* GL resources */
static GLuint g_lv_prog = 0, g_lv_tex = 0, g_lv_vbo = 0, g_lv_ibo = 0;
static GLint  g_lv_pos_loc = -1, g_lv_uv_loc = -1, g_lv_tex_loc = -1;

/* LVGL draw buffer */
static lv_color32_t g_lv_pixels[UI_BUF_W * UI_BUF_H];
static int g_lv_dirty = 1;

/* Fonts */
static lv_font_t *g_font_cn16 = NULL, *g_font_cn20 = NULL, *g_font_cn28 = NULL;

/* Widgets */
static lv_obj_t *g_lv_status_dot = NULL;
static lv_obj_t *g_lv_status = NULL;
static lv_obj_t *g_lv_reply  = NULL;
static lv_obj_t *g_lv_talk_btn = NULL;

/* Home cards (dynamic) */
static lv_obj_t *g_light_cards[UI_MAX_LIGHTS] = {NULL};
static lv_obj_t *g_light_state_lbl[UI_MAX_LIGHTS] = {NULL};
static lv_obj_t *g_climate_cards[UI_MAX_CLIMATES] = {NULL};
static lv_obj_t *g_climate_info_lbl[UI_MAX_CLIMATES] = {NULL};
static lv_obj_t *g_climate_temp_lbl[UI_MAX_CLIMATES] = {NULL};
static lv_obj_t *g_climate_pwr_lbl[UI_MAX_CLIMATES] = {NULL};
static char g_built_light_entity[UI_MAX_LIGHTS][64];
static char g_built_climate_entity[UI_MAX_CLIMATES][64];
static int g_cards_built = 0;

/* UI action queue → http_thread POST /ui/action */
static char g_ui_action[256];
static pthread_mutex_t g_ui_action_lock = PTHREAD_MUTEX_INITIALIZER;

volatile int g_talk_requested = 0;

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

static uint32_t lv_tick_get_cb(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static void queue_ui_action(const char *json)
{
    pthread_mutex_lock(&g_ui_action_lock);
    strncpy(g_ui_action, json, sizeof(g_ui_action) - 1);
    g_ui_action[sizeof(g_ui_action) - 1] = 0;
    pthread_mutex_unlock(&g_ui_action_lock);
}

static void talk_btn_event_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        g_talk_requested = 1;
        fprintf(stderr, "TALK button pressed!\n");
    }
}

/* 灯卡片点击 → toggle */
static void light_card_event_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    char json[200];
    pthread_mutex_lock(&g_state.lock);
    snprintf(json, sizeof(json), "{\"action\":\"light_toggle\",\"entity\":\"%s\"}",
             g_state.lights[idx].entity);
    pthread_mutex_unlock(&g_state.lock);
    queue_ui_action(json);
}

/* 空调按钮: 0=电源 1=减温 2=加温, user_data = idx*10 + kind */
static void climate_btn_event_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    int ud = (int)(intptr_t)lv_event_get_user_data(e);
    int idx = ud / 10, kind = ud % 10;
    char json[220];
    pthread_mutex_lock(&g_state.lock);
    if (kind == 0)
        snprintf(json, sizeof(json), "{\"action\":\"ac_toggle\",\"entity\":\"%s\"}",
                 g_state.climates[idx].entity);
    else
        snprintf(json, sizeof(json), "{\"action\":\"ac_temp\",\"entity\":\"%s\",\"delta\":%d}",
                 g_state.climates[idx].entity, kind == 2 ? 1 : -1);
    pthread_mutex_unlock(&g_state.lock);
    queue_ui_action(json);
}

/* ---- 卡片样式辅助 ---- */
static void style_card(lv_obj_t *o, uint32_t bg)
{
    lv_obj_set_style_bg_color(o, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, 12, 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_pad_all(o, 10, 0);
}

static lv_obj_t *mk_label(lv_obj_t *parent, const char *text,
                          lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    if (font) lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    return l;
}

/* ---- 家居卡片：按 g_state 设备列表构建 ---- */
static void build_home_cards(void)
{
    lv_obj_t *scr = lv_scr_act();
    int y = 52;

    /* 灯卡片行 */
    int lc = g_state.light_count;
    if (lc > UI_MAX_LIGHTS) lc = UI_MAX_LIGHTS;
    if (lc > 0) {
        int gap = 10, marg = 16;
        int cw = (UI_BUF_W - marg * 2 - gap * (lc - 1)) / lc;
        for (int i = 0; i < lc; i++) {
            lv_obj_t *card = lv_obj_create(scr);
            lv_obj_set_size(card, cw, 88);
            lv_obj_set_pos(card, marg + i * (cw + gap), y);
            style_card(card, 0x161b22);
            lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_event_cb(card, light_card_event_cb, LV_EVENT_CLICKED,
                                (void *)(intptr_t)i);
            lv_obj_t *name = mk_label(card, g_state.lights[i].name,
                                      g_font_cn20, 0xe6edf3);
            lv_obj_align(name, LV_ALIGN_TOP_LEFT, 0, 0);
            lv_obj_t *st = mk_label(card, "—", g_font_cn16, 0x8b949e);
            lv_obj_align(st, LV_ALIGN_BOTTOM_LEFT, 0, 0);
            g_light_cards[i] = card;
            g_light_state_lbl[i] = st;
            strncpy(g_built_light_entity[i], g_state.lights[i].entity, 63);
        }
        y += 88 + 10;
    }

    /* 空调卡片 */
    int cc = g_state.climate_count;
    if (cc > UI_MAX_CLIMATES) cc = UI_MAX_CLIMATES;
    for (int i = 0; i < cc; i++) {
        lv_obj_t *card = lv_obj_create(scr);
        lv_obj_set_size(card, UI_BUF_W - 32, 108);
        lv_obj_set_pos(card, 16, y);
        style_card(card, 0x161b22);

        lv_obj_t *name = mk_label(card, g_state.climates[i].name,
                                  g_font_cn20, 0xe6edf3);
        lv_obj_align(name, LV_ALIGN_TOP_LEFT, 0, 0);

        lv_obj_t *info = mk_label(card, "—", g_font_cn16, 0x8b949e);
        lv_obj_align(info, LV_ALIGN_TOP_RIGHT, 0, 4);

        /* 电源按钮 */
        lv_obj_t *pwr = lv_button_create(card);
        lv_obj_set_size(pwr, 88, 52);
        lv_obj_align(pwr, LV_ALIGN_BOTTOM_LEFT, 0, 0);
        lv_obj_set_style_bg_color(pwr, lv_color_hex(0x30363d), 0);
        lv_obj_set_style_radius(pwr, 10, 0);
        lv_obj_t *pl = mk_label(pwr, "电源", g_font_cn20, 0xe6edf3);
        lv_obj_center(pl);
        lv_obj_add_event_cb(pwr, climate_btn_event_cb, LV_EVENT_CLICKED,
                            (void *)(intptr_t)(i * 10 + 0));

        /* 温度显示 */
        lv_obj_t *tl = mk_label(card, "--°", g_font_cn28, 0xe6edf3);
        lv_obj_align(tl, LV_ALIGN_BOTTOM_MID, 0, -4);

        /* [-] [+] */
        for (int k = 0; k < 2; k++) {
            lv_obj_t *b = lv_button_create(card);
            lv_obj_set_size(b, 52, 52);
            lv_obj_align(b, LV_ALIGN_BOTTOM_RIGHT, k == 0 ? -128 : -64, 0);
            lv_obj_set_style_bg_color(b, lv_color_hex(0x30363d), 0);
            lv_obj_set_style_radius(b, 10, 0);
            lv_obj_t *bl = mk_label(b, k == 0 ? "-" : "+",
                                    g_font_cn28, 0xe6edf3);
            lv_obj_center(bl);
            lv_obj_add_event_cb(b, climate_btn_event_cb, LV_EVENT_CLICKED,
                                (void *)(intptr_t)(i * 10 + (k == 0 ? 1 : 2)));
        }

        g_climate_cards[i] = card;
        g_climate_info_lbl[i] = info;
        g_climate_temp_lbl[i] = tl;
        g_climate_pwr_lbl[i] = pl;
        strncpy(g_built_climate_entity[i], g_state.climates[i].entity, 63);
        y += 108 + 10;
    }
    g_cards_built = 1;
}

/* ---- 每帧刷新卡片显示（数据来自 g_state，已在外层加锁快照） ---- */
static const char *mode_cn(const char *m)
{
    if (!strcmp(m, "cool")) return "制冷";
    if (!strcmp(m, "heat")) return "制热";
    if (!strcmp(m, "auto")) return "自动";
    if (!strcmp(m, "fan_only")) return "送风";
    if (!strcmp(m, "dry")) return "除湿";
    return "待机";
}

static void refresh_home_cards(void)
{
    char buf[64];
    for (int i = 0; i < UI_MAX_LIGHTS; i++) {
        if (!g_light_cards[i]) continue;
        int on = g_state.lights[i].on;
        lv_obj_set_style_bg_color(g_light_cards[i],
            lv_color_hex(on ? 0x1a3a26 : 0x161b22), 0);
        if (on && g_state.lights[i].brightness > 0)
            snprintf(buf, sizeof(buf), "已开 %d%%", g_state.lights[i].brightness);
        else
            snprintf(buf, sizeof(buf), "%s", on ? "已开" : "已关");
        lv_label_set_text(g_light_state_lbl[i], buf);
        lv_obj_set_style_text_color(g_light_state_lbl[i],
            lv_color_hex(on ? 0x3fb950 : 0x8b949e), 0);
    }
    for (int i = 0; i < UI_MAX_CLIMATES; i++) {
        if (!g_climate_cards[i]) continue;
        ui_climate_t *c = &g_state.climates[i];
        lv_obj_set_style_bg_color(g_climate_cards[i],
            lv_color_hex(c->on ? 0x1a2f4a : 0x161b22), 0);
        if (c->on) {
            snprintf(buf, sizeof(buf), "%s · 当前%.0f°",
                     mode_cn(c->mode), c->current);
            lv_obj_set_style_text_color(g_climate_info_lbl[i],
                lv_color_hex(0x58a6ff), 0);
        } else {
            snprintf(buf, sizeof(buf), "已关闭");
            lv_obj_set_style_text_color(g_climate_info_lbl[i],
                lv_color_hex(0x8b949e), 0);
        }
        lv_label_set_text(g_climate_info_lbl[i], buf);
        snprintf(buf, sizeof(buf), "%.0f°", c->temp);
        lv_label_set_text(g_climate_temp_lbl[i], buf);
        lv_obj_set_style_text_color(g_climate_temp_lbl[i],
            lv_color_hex(c->on ? 0xe6edf3 : 0x484f58), 0);
    }
}

/* ---- 顶栏 / 回复框 / TALK ---- */
static void lv_create_widgets(void)
{
    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_0, 0);

    lv_obj_t *title = mk_label(scr, "2AMate", g_font_cn20, 0xe6edf3);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 16, 12);

    g_lv_status_dot = lv_obj_create(scr);
    lv_obj_set_size(g_lv_status_dot, 12, 12);
    lv_obj_set_style_radius(g_lv_status_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(g_lv_status_dot, 0, 0);
    lv_obj_align(g_lv_status_dot, LV_ALIGN_TOP_RIGHT, -86, 16);

    g_lv_status = mk_label(scr, "待机", g_font_cn16, 0x8b949e);
    lv_obj_align(g_lv_status, LV_ALIGN_TOP_RIGHT, -16, 12);

    g_lv_reply = lv_label_create(scr);
    lv_label_set_long_mode(g_lv_reply, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(g_lv_reply, UI_BUF_W - 48);
    lv_obj_set_style_text_color(g_lv_reply, lv_color_hex(0xe6edf3), 0);
    if (g_font_cn20) lv_obj_set_style_text_font(g_lv_reply, g_font_cn20, 0);
    lv_obj_set_style_bg_color(g_lv_reply, lv_color_hex(0x161b22), 0);
    lv_obj_set_style_bg_opa(g_lv_reply, LV_OPA_80, 0);
    lv_obj_set_style_radius(g_lv_reply, 10, 0);
    lv_obj_set_style_pad_all(g_lv_reply, 12, 0);
    lv_obj_align(g_lv_reply, LV_ALIGN_BOTTOM_MID, 0, -100);
    lv_obj_add_flag(g_lv_reply, LV_OBJ_FLAG_HIDDEN);

    g_lv_talk_btn = lv_button_create(scr);
    lv_obj_set_size(g_lv_talk_btn, UI_BUF_W - 32, 64);
    lv_obj_align(g_lv_talk_btn, LV_ALIGN_BOTTOM_MID, 0, -16);
    lv_obj_set_style_bg_color(g_lv_talk_btn, lv_color_hex(0x238636), 0);
    lv_obj_set_style_radius(g_lv_talk_btn, 16, 0);
    lv_obj_t *tl = mk_label(g_lv_talk_btn, "按住说话", g_font_cn20, 0xffffff);
    lv_obj_center(tl);
    lv_obj_add_event_cb(g_lv_talk_btn, talk_btn_event_cb, LV_EVENT_CLICKED, NULL);
}

static void load_cn_fonts(void)
{
    if (lv_freetype_init(96) != LV_RESULT_OK) {
        fprintf(stderr, "freetype init failed, fallback to montserrat\n");
        return;
    }
    g_font_cn16 = lv_freetype_font_create(CN_FONT_PATH,
        LV_FREETYPE_FONT_RENDER_MODE_BITMAP, 16, LV_FREETYPE_FONT_STYLE_NORMAL);
    g_font_cn20 = lv_freetype_font_create(CN_FONT_PATH,
        LV_FREETYPE_FONT_RENDER_MODE_BITMAP, 20, LV_FREETYPE_FONT_STYLE_NORMAL);
    g_font_cn28 = lv_freetype_font_create(CN_FONT_PATH,
        LV_FREETYPE_FONT_RENDER_MODE_BITMAP, 28, LV_FREETYPE_FONT_STYLE_NORMAL);
    if (!g_font_cn20)
        fprintf(stderr, "CN font load failed: %s\n", CN_FONT_PATH);
}

extern void touch_input_init(void);

void lvgl_ui_init(void) {
    fprintf(stderr, "LVGL init start (2AMate)\n");
    lv_init();
    lv_tick_set_cb(lv_tick_get_cb);
    load_cn_fonts();

    static lv_color32_t lv_buf1[UI_BUF_W * UI_BUF_H];
    static lv_color32_t lv_buf2[UI_BUF_W * UI_BUF_H];
    lv_display_t *disp = lv_display_create(UI_BUF_W, UI_BUF_H);
    lv_display_set_flush_cb(disp, lv_flush_cb);
    lv_display_set_buffers(disp, lv_buf1, lv_buf2, sizeof(lv_buf1),
                           LV_DISPLAY_RENDER_MODE_DIRECT);

    lv_create_widgets();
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

    printf("LVGL UI initialized: %dx%d (2AMate)\n", UI_BUF_W, UI_BUF_H);
}

/* 每帧调用: tick LVGL, 刷新状态与卡片, 画入 FBO */
void lvgl_ui_draw(int listening, int thinking, int talking,
                  const char *reply_text, int rw, int rh)
{
    if (!g_lv_prog || rw <= 0 || rh <= 0) return;

    lv_tick_inc(16);
    lv_timer_handler();

    /* 首次拿到 home 数据时建卡 */
    if (!g_cards_built && g_state.home_valid) {
        pthread_mutex_lock(&g_state.lock);
        build_home_cards();
        pthread_mutex_unlock(&g_state.lock);
    }

    /* 状态点 + 文字 */
    uint32_t dot; const char *txt; uint32_t tc;
    if (listening)      { dot = 0x3fb950; txt = "聆听中"; tc = 0x3fb950; }
    else if (thinking)  { dot = 0x58a6ff; txt = "思考中"; tc = 0x58a6ff; }
    else if (talking)   { dot = 0xd29922; txt = "说话中"; tc = 0xd29922; }
    else                { dot = 0x8b949e; txt = "待机";   tc = 0x8b949e; }
    lv_obj_set_style_bg_color(g_lv_status_dot, lv_color_hex(dot), 0);
    lv_label_set_text(g_lv_status, txt);
    lv_obj_set_style_text_color(g_lv_status, lv_color_hex(tc), 0);

    if (reply_text && reply_text[0]) {
        lv_label_set_text(g_lv_reply, reply_text);
        lv_obj_clear_flag(g_lv_reply, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(g_lv_reply, LV_OBJ_FLAG_HIDDEN);
    }

    refresh_home_cards();

    if (g_lv_dirty) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, g_lv_tex);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, UI_BUF_W, UI_BUF_H,
                        GL_RGBA, GL_UNSIGNED_BYTE, g_lv_pixels);
        g_lv_dirty = 0;
    }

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
