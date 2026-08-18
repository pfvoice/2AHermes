/* LVGL v9 configuration for 2AHermes — buffer-only mode, no display driver */
#ifndef LV_CONF_H
#define LV_CONF_H

#define LV_COLOR_DEPTH 32          /* RGBA8888 */
#define LV_COLOR_CHROMA_KEY lv_color_hex(0x000000) /* black = transparent */

/* Memory & performance */
#define LV_MEM_SIZE (512 * 1024)
#define LV_DEF_REFR_PERIOD 16      /* ~60Hz tick */
#define LV_DPI_DEF 130

/* Fonts */
#define LV_FONT_DEFAULT &lv_font_montserrat_16
#define LV_FONT_MONTSERRAT_16 1
#define LV_FONT_MONTSERRAT_20 1
#define LV_FONT_MONTSERRAT_24 1
#define LV_FONT_MONTSERRAT_28 1

/* FreeType — 运行时加载中文字体 (2AMate) */
#define LV_USE_FREETYPE 1

/* Disable unused features to save space */
#define LV_USE_DRAW_SW 1
#define LV_DRAW_SW_SUPPORT_RGB565 0
#define LV_USE_OS 1                /* enable LVGL tick timer */

/* No display/input drivers — we're buffer-only */
#define LV_USE_DISPLAY 1
#define LV_USE_INDEV 1

/* Widgets we need */
#define LV_USE_LABEL 1
#define LV_USE_BUTTON 1
#define LV_USE_BAR 1
#define LV_USE_ARC 1
#define LV_USE_SLIDER 0

/* Styles */
#define LV_USE_STYLE 1
#define LV_STYLE_PROP_CNT 512

/* Layout */
#define LV_USE_FLEX 1

/* Misc */
#define LV_USE_LOG 0
#define LV_USE_ASSERT_NULL 0
#define LV_USE_ASSERT_MALLOC 0

#endif
