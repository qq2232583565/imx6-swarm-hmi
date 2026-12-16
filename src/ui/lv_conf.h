#if 1

#ifndef LV_CONF_H
#define LV_CONF_H

#include <stdint.h>

/* 匹配正点原子 i.MX6ULL 4.3 寸 LCD /dev/fb0 原生格式：800x480 16bpp RGB565 */
#define LV_COLOR_DEPTH 16
#define LV_COLOR_16_SWAP 0

/* 512KB 内部静态内存池 */
#define LV_MEM_CUSTOM 0
#define LV_MEM_SIZE (512U * 1024U)

/* 目标刷新周期 16ms（~60Hz 上限，确保真机实测流畅 >= 25 FPS） */
#define LV_DISP_DEF_REFR_PERIOD 16
#define LV_INDEV_DEF_READ_PERIOD 20

/* 使用 CLOCK_MONOTONIC 单调时钟驱动 LVGL 心跳 */
#define LV_TICK_CUSTOM 1
#define LV_TICK_CUSTOM_INCLUDE "lv_tick_custom.h"
#define LV_TICK_CUSTOM_SYS_TIME_EXPR (swarm_lv_tick_get())

#define LV_USE_LOG 0

/* 内置字体（含 48px 大字号用于 ESTOP 红眼醒目 X 标志） */
#define LV_FONT_MONTSERRAT_14 1
#define LV_FONT_MONTSERRAT_16 1
#define LV_FONT_MONTSERRAT_20 1
#define LV_FONT_MONTSERRAT_28 1
#define LV_FONT_MONTSERRAT_48 1
#define LV_FONT_DEFAULT &lv_font_montserrat_16

#define LV_USE_THEME_DEFAULT 1
#define LV_THEME_DEFAULT_DARK 1

#endif /* LV_CONF_H */
#endif /* End of "Content enable" */