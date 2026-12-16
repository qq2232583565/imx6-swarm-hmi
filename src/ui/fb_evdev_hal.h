#ifndef SWARM_UI_FB_EVDEV_HAL_H
#define SWARM_UI_FB_EVDEV_HAL_H

#include <atomic>
#include <cstdint>

#include "lvgl.h"

namespace swarm_app {

// Linux /dev/fb0 mmap RGB565 直刷 + 750KB 原厂桌面显存无痕快照 + goodix-ts 触摸屏
class FbEvdevHal {
public:
    FbEvdevHal();
    ~FbEvdevHal();

    bool init();
    void shutdown();

    int width() const { return width_; }
    int height() const { return height_; }

    // 取出并清零自上次统计以来真实刷入 /dev/fb0 的完整帧数
    uint32_t consume_frame_count() {
        return frame_count_.exchange(0u, std::memory_order_relaxed);
    }

private:
    static void disp_flush_cb(lv_disp_drv_t* drv, const lv_area_t* area, lv_color_t* color_p);
    static void touch_read_cb(lv_indev_drv_t* drv, lv_indev_data_t* data);

    void flush_pixels(const lv_area_t* area, const lv_color_t* color_p);
    void poll_touch(lv_indev_data_t* data);
    int open_touch_device();

    int fb_fd_;
    uint8_t* fb_mem_;
    uint32_t fb_size_;
    uint32_t line_len_;
    int width_;
    int height_;
    int bpp_;
    uint32_t xoffset_;
    uint32_t yoffset_;

    // 进入前备份原厂桌面显存（800x480x2B = 750KB），退出时原样恢复消除残影
    uint8_t* saved_fb_;
    uint32_t saved_fb_offset_;
    uint32_t saved_fb_size_;

    int touch_fd_;
    int touch_min_x_;
    int touch_max_x_;
    int touch_min_y_;
    int touch_max_y_;
    int last_x_;
    int last_y_;
    bool pressed_;

    lv_disp_draw_buf_t draw_buf_;
    lv_color_t* buf1_;
    lv_color_t* buf2_;
    lv_disp_drv_t disp_drv_;
    lv_indev_drv_t indev_drv_;

    std::atomic<uint32_t> frame_count_;
};

}  // namespace swarm_app

#endif  // SWARM_UI_FB_EVDEV_HAL_H