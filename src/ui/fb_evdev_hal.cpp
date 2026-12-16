#include "ui/fb_evdev_hal.h"

#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace swarm_app {

FbEvdevHal::FbEvdevHal()
    : fb_fd_(-1),
      fb_mem_(nullptr),
      fb_size_(0),
      line_len_(0),
      width_(800),
      height_(480),
      bpp_(16),
      xoffset_(0),
      yoffset_(0),
      saved_fb_(nullptr),
      saved_fb_offset_(0),
      saved_fb_size_(0),
      touch_fd_(-1),
      touch_min_x_(0),
      touch_max_x_(799),
      touch_min_y_(0),
      touch_max_y_(479),
      last_x_(0),
      last_y_(0),
      pressed_(false),
      buf1_(nullptr),
      buf2_(nullptr),
      frame_count_(0u) {}

FbEvdevHal::~FbEvdevHal() {
    shutdown();
}

int FbEvdevHal::open_touch_device() {
    for (int i = 0; i < 16; ++i) {
        char path[64];
        std::snprintf(path, sizeof(path), "/dev/input/event%d", i);
        int fd = ::open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) {
            continue;
        }
        char name[128];
        std::memset(name, 0, sizeof(name));
        ::ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);

        if (std::strstr(name, "goodix") || std::strstr(name, "Goodix") ||
            std::strstr(name, "ft5x") || std::strstr(name, "touch") ||
            std::strstr(name, "Touch")) {
            struct input_absinfo abs_x;
            struct input_absinfo abs_y;
            std::memset(&abs_x, 0, sizeof(abs_x));
            std::memset(&abs_y, 0, sizeof(abs_y));

            if (::ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &abs_x) == 0 && abs_x.maximum > 0) {
                touch_min_x_ = abs_x.minimum;
                touch_max_x_ = abs_x.maximum;
            } else if (::ioctl(fd, EVIOCGABS(ABS_X), &abs_x) == 0 && abs_x.maximum > 0) {
                touch_min_x_ = abs_x.minimum;
                touch_max_x_ = abs_x.maximum;
            }

            if (::ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &abs_y) == 0 && abs_y.maximum > 0) {
                touch_min_y_ = abs_y.minimum;
                touch_max_y_ = abs_y.maximum;
            } else if (::ioctl(fd, EVIOCGABS(ABS_Y), &abs_y) == 0 && abs_y.maximum > 0) {
                touch_min_y_ = abs_y.minimum;
                touch_max_y_ = abs_y.maximum;
            }

            std::printf("[UI-HAL] touch bound: %s (name=\"%s\", x=%d..%d, y=%d..%d)\n",
                        path, name, touch_min_x_, touch_max_x_, touch_min_y_, touch_max_y_);
            return fd;
        }
        ::close(fd);
    }
    std::fprintf(stderr, "[UI-HAL] WARN: no touchscreen found under /dev/input/event*\n");
    return -1;
}

bool FbEvdevHal::init() {
    fb_fd_ = ::open("/dev/fb0", O_RDWR | O_CLOEXEC);
    if (fb_fd_ < 0) {
        std::fprintf(stderr, "[UI-HAL] open(/dev/fb0) failed: %s\n", std::strerror(errno));
        return false;
    }

    struct fb_var_screeninfo vinfo;
    struct fb_fix_screeninfo finfo;
    if (::ioctl(fb_fd_, FBIOGET_VSCREENINFO, &vinfo) < 0 ||
        ::ioctl(fb_fd_, FBIOGET_FSCREENINFO, &finfo) < 0) {
        std::fprintf(stderr, "[UI-HAL] fb ioctl failed: %s\n", std::strerror(errno));
        ::close(fb_fd_);
        fb_fd_ = -1;
        return false;
    }

    width_ = static_cast<int>(vinfo.xres);
    height_ = static_cast<int>(vinfo.yres);
    bpp_ = static_cast<int>(vinfo.bits_per_pixel);
    xoffset_ = vinfo.xoffset;
    yoffset_ = vinfo.yoffset;
    line_len_ = finfo.line_length;
    fb_size_ = finfo.smem_len;

    fb_mem_ = static_cast<uint8_t*>(
        ::mmap(nullptr, fb_size_, PROT_READ | PROT_WRITE, MAP_SHARED, fb_fd_, 0));
    if (fb_mem_ == MAP_FAILED) {
        std::fprintf(stderr, "[UI-HAL] mmap(/dev/fb0) failed: %s\n", std::strerror(errno));
        fb_mem_ = nullptr;
        ::close(fb_fd_);
        fb_fd_ = -1;
        return false;
    }

    // 绘制前快照原厂桌面显存（800x480x2B = 750KB），退出时原样恢复消除残影
    const uint32_t vis_offset = yoffset_ * line_len_;
    const uint32_t vis_bytes = line_len_ * static_cast<uint32_t>(height_);
    if (vis_offset + vis_bytes <= fb_size_) {
        saved_fb_offset_ = vis_offset;
        saved_fb_size_ = vis_bytes;
        saved_fb_ = new uint8_t[saved_fb_size_];
        std::memcpy(saved_fb_, fb_mem_ + saved_fb_offset_, saved_fb_size_);
    }

    std::printf("[UI-HAL] /dev/fb0 mapped: %dx%d %dbpp stride=%u (snapshot=%uB)\n",
                width_, height_, bpp_, line_len_, saved_fb_size_);

    touch_max_x_ = width_ - 1;
    touch_max_y_ = height_ - 1;
    touch_fd_ = open_touch_device();

    const uint32_t buf_pixels = static_cast<uint32_t>(width_) * 80u;
    buf1_ = new lv_color_t[buf_pixels];
    buf2_ = new lv_color_t[buf_pixels];
    lv_disp_draw_buf_init(&draw_buf_, buf1_, buf2_, buf_pixels);

    lv_disp_drv_init(&disp_drv_);
    disp_drv_.hor_res = static_cast<lv_coord_t>(width_);
    disp_drv_.ver_res = static_cast<lv_coord_t>(height_);
    disp_drv_.draw_buf = &draw_buf_;
    disp_drv_.flush_cb = FbEvdevHal::disp_flush_cb;
    disp_drv_.user_data = this;
    lv_disp_drv_register(&disp_drv_);

    lv_indev_drv_init(&indev_drv_);
    indev_drv_.type = LV_INDEV_TYPE_POINTER;
    indev_drv_.read_cb = FbEvdevHal::touch_read_cb;
    indev_drv_.user_data = this;
    lv_indev_drv_register(&indev_drv_);

    frame_count_.store(0u, std::memory_order_relaxed);
    return true;
}

void FbEvdevHal::shutdown() {
    if (touch_fd_ >= 0) {
        ::close(touch_fd_);
        touch_fd_ = -1;
    }
    if (fb_mem_) {
        if (saved_fb_ && saved_fb_size_ > 0) {
            std::memcpy(fb_mem_ + saved_fb_offset_, saved_fb_, saved_fb_size_);
            std::printf("[UI-HAL] restored %uB factory desktop framebuffer snapshot\n",
                        saved_fb_size_);
        }
        ::munmap(fb_mem_, fb_size_);
        fb_mem_ = nullptr;
    }
    delete[] saved_fb_;
    saved_fb_ = nullptr;
    saved_fb_size_ = 0;

    if (fb_fd_ >= 0) {
        ::close(fb_fd_);
        fb_fd_ = -1;
    }
    delete[] buf1_;
    delete[] buf2_;
    buf1_ = nullptr;
    buf2_ = nullptr;
}

void FbEvdevHal::disp_flush_cb(lv_disp_drv_t* drv, const lv_area_t* area, lv_color_t* color_p) {
    FbEvdevHal* self = static_cast<FbEvdevHal*>(drv->user_data);
    self->flush_pixels(area, color_p);
    if (lv_disp_flush_is_last(drv)) {
        self->frame_count_.fetch_add(1u, std::memory_order_relaxed);
    }
    lv_disp_flush_ready(drv);
}

void FbEvdevHal::flush_pixels(const lv_area_t* area, const lv_color_t* color_p) {
    if (!fb_mem_) {
        return;
    }
    const int32_t x1 = (area->x1 < 0) ? 0 : area->x1;
    const int32_t y1 = (area->y1 < 0) ? 0 : area->y1;
    const int32_t x2 = (area->x2 >= width_) ? (width_ - 1) : area->x2;
    const int32_t y2 = (area->y2 >= height_) ? (height_ - 1) : area->y2;
    if (x2 < x1 || y2 < y1) {
        return;
    }

    const int32_t src_w = area->x2 - area->x1 + 1;
    const int32_t copy_w = x2 - x1 + 1;

    if (bpp_ == 16) {
        for (int32_t y = y1; y <= y2; ++y) {
            uint8_t* dst = fb_mem_ + (static_cast<uint32_t>(y) + yoffset_) * line_len_ +
                           (static_cast<uint32_t>(x1) + xoffset_) * 2u;
            const lv_color_t* src = color_p + (y - area->y1) * src_w + (x1 - area->x1);
            std::memcpy(dst, src, static_cast<size_t>(copy_w) * 2u);
        }
    } else if (bpp_ == 32) {
        for (int32_t y = y1; y <= y2; ++y) {
            uint32_t* dst = reinterpret_cast<uint32_t*>(
                fb_mem_ + (static_cast<uint32_t>(y) + yoffset_) * line_len_ +
                (static_cast<uint32_t>(x1) + xoffset_) * 4u);
            const lv_color_t* src = color_p + (y - area->y1) * src_w + (x1 - area->x1);
            for (int32_t i = 0; i < copy_w; ++i) {
                dst[i] = lv_color_to32(src[i]);
            }
        }
    }
}

void FbEvdevHal::touch_read_cb(lv_indev_drv_t* drv, lv_indev_data_t* data) {
    FbEvdevHal* self = static_cast<FbEvdevHal*>(drv->user_data);
    self->poll_touch(data);
}

void FbEvdevHal::poll_touch(lv_indev_data_t* data) {
    if (touch_fd_ >= 0) {
        struct input_event ev;
        while (::read(touch_fd_, &ev, sizeof(ev)) == static_cast<ssize_t>(sizeof(ev))) {
            if (ev.type == EV_ABS) {
                if (ev.code == ABS_MT_POSITION_X || ev.code == ABS_X) {
                    const int span = touch_max_x_ - touch_min_x_;
                    int x = (span > 0) ? ((ev.value - touch_min_x_) * (width_ - 1) / span)
                                       : ev.value;
                    if (x < 0) x = 0;
                    if (x >= width_) x = width_ - 1;
                    last_x_ = x;
                } else if (ev.code == ABS_MT_POSITION_Y || ev.code == ABS_Y) {
                    const int span = touch_max_y_ - touch_min_y_;
                    int y = (span > 0) ? ((ev.value - touch_min_y_) * (height_ - 1) / span)
                                       : ev.value;
                    if (y < 0) y = 0;
                    if (y >= height_) y = height_ - 1;
                    last_y_ = y;
                } else if (ev.code == ABS_MT_TRACKING_ID) {
                    pressed_ = (ev.value != -1);
                }
            } else if (ev.type == EV_KEY && ev.code == BTN_TOUCH) {
                pressed_ = (ev.value != 0);
            }
        }
    }
    data->point.x = static_cast<lv_coord_t>(last_x_);
    data->point.y = static_cast<lv_coord_t>(last_y_);
    data->state = pressed_ ? LV_INDEV_STATE_PR : LV_INDEV_STATE_REL;
}

}  // namespace swarm_app