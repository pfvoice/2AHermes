/* Touch input for 2AHermes — hx3918 via evdev
 * Compile: gcc -c -I. touch_input.c
 * Must be compiled with -I. for lv_conf.h + lvgl includes
 */
#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <pthread.h>
#include <linux/input.h>
#include "lv_conf.h"
#include "lvgl/lvgl.h"

#define TOUCH_DEV "/dev/input/event1"
#define UI_BUF_W  512
#define UI_BUF_H  768

/* Touch state — shared between thread and indev callback */
static int g_touch_x = 0, g_touch_y = 0;
static int g_touch_down = 0;
static int g_touch_max_x = 4095, g_touch_max_y = 4095;
static pthread_mutex_t g_touch_mutex = PTHREAD_MUTEX_INITIALIZER;
static lv_indev_t *g_touch_indev = NULL;

extern volatile int g_running;

static void *touch_thread(void *arg)
{
    (void)arg;
    int fd = open(TOUCH_DEV, O_RDONLY);
    if (fd < 0) {
        fprintf(stderr, "touch: cannot open %s\n", TOUCH_DEV);
        return NULL;
    }

    struct input_event ev;
    int x = 0, y = 0, has_data = 0;

    while (g_running) {
        if (read(fd, &ev, sizeof(ev)) != (ssize_t)sizeof(ev))
            continue;

        if (ev.type == EV_ABS) {
            if (ev.code == ABS_X) { x = ev.value; has_data = 1; }
            if (ev.code == ABS_Y) { y = ev.value; }
        } else if (ev.type == EV_SYN && ev.code == SYN_REPORT) {
            if (has_data) {
                pthread_mutex_lock(&g_touch_mutex);
                g_touch_x = x;
                g_touch_y = y;
                g_touch_down = 1;
                if (x > g_touch_max_x) g_touch_max_x = x;
                if (y > g_touch_max_y) g_touch_max_y = y;
                pthread_mutex_unlock(&g_touch_mutex);
            } else {
                pthread_mutex_lock(&g_touch_mutex);
                g_touch_down = 0;
                pthread_mutex_unlock(&g_touch_mutex);
            }
            has_data = 0;
            x = y = 0;
        }
    }
    close(fd);
    return NULL;
}

static void touch_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    int mx = g_touch_max_x > 0 ? g_touch_max_x : 4095;
    int my = g_touch_max_y > 0 ? g_touch_max_y : 4095;

    pthread_mutex_lock(&g_touch_mutex);
    if (g_touch_down) {
        data->point.x = (int32_t)g_touch_x * UI_BUF_W / mx;
        data->point.y = (int32_t)g_touch_y * UI_BUF_H / my;
        data->state = LV_INDEV_STATE_PRESSED;
    } else {
        data->state = LV_INDEV_STATE_RELEASED;
    }
    pthread_mutex_unlock(&g_touch_mutex);
}

/* Call this from lvgl_ui_init() after LVGL display is created */
void touch_input_init(void)
{
    g_touch_indev = lv_indev_create();
    lv_indev_set_type(g_touch_indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(g_touch_indev, touch_read_cb);

    pthread_t tid;
    pthread_create(&tid, NULL, touch_thread, NULL);
    fprintf(stderr, "touch: input initialized on %s\n", TOUCH_DEV);
}

/* Check if talk button was pressed (call from main loop, resets after read) */
int touch_talk_requested(void)
{
    /* For now, expose touch_down state. The button callback sets a global.
     * We'll wire the button event in lvgl_ui.h */
    return 0;
}
