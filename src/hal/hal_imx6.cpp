#include "hal/swarm_hal.h"

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace swarm_app {
namespace {

// 与 Linux 4.1.15 自研驱动 ap3216c_drv.ko / icm20608_drv.ko 返回布局严格一致
struct Ap3216cRaw {
    uint16_t ir;
    uint16_t als;
    uint16_t ps;
};

struct Icm20608Raw {
    int16_t accel_x;
    int16_t accel_y;
    int16_t accel_z;
    int16_t temp;
    int16_t gyro_x;
    int16_t gyro_y;
    int16_t gyro_z;
};

class HalImx6 : public ISwarmHal {
public:
    HalImx6()
        : fd_ap3216c_(-1),
          fd_icm20608_(-1),
          fd_alarm_(-1),
          fd_key_(-1),
          led_on_(false),
          beep_on_(false),
          alarm_synced_(false) {}

    ~HalImx6() override { shutdown(); }

    bool init() override {
        fd_ap3216c_  = open("/dev/gw_ap3216c", O_RDONLY);
        fd_icm20608_ = open("/dev/gw_icm20608", O_RDONLY);
        fd_alarm_    = open("/dev/gpio_alarm", O_RDWR);
        fd_key_      = open_key_input_by_name("gw_key_input");

        if (fd_ap3216c_ < 0) {
            std::fprintf(stderr, "[HAL-IMX6] warn: open /dev/gw_ap3216c failed: %s\n",
                         std::strerror(errno));
        }
        if (fd_icm20608_ < 0) {
            std::fprintf(stderr, "[HAL-IMX6] warn: open /dev/gw_icm20608 failed: %s\n",
                         std::strerror(errno));
        }
        if (fd_alarm_ < 0) {
            std::fprintf(stderr, "[HAL-IMX6] warn: open /dev/gpio_alarm failed: %s\n",
                         std::strerror(errno));
        }
        if (fd_key_ < 0) {
            std::fprintf(stderr, "[HAL-IMX6] warn: input device 'gw_key_input' not found\n");
        }

        if (fd_ap3216c_ < 0 && fd_icm20608_ < 0 && fd_alarm_ < 0 && fd_key_ < 0) {
            std::fprintf(stderr,
                         "[HAL-IMX6] warn: no hardware drivers open (run load_drivers.sh); running degraded\n");
        } else {
            std::printf("[HAL-IMX6] ready | ap3216c=%s icm20608=%s alarm=%s key=%s\n",
                        fd_ap3216c_ >= 0 ? "ok" : "off",
                        fd_icm20608_ >= 0 ? "ok" : "off",
                        fd_alarm_ >= 0 ? "ok" : "off",
                        fd_key_ >= 0 ? "ok" : "off");
        }

        set_alarm(false, false);
        return true;
    }

    void shutdown() override {
        if (fd_alarm_ >= 0) {
            write_alarm_cmd("all 0");
            close(fd_alarm_);
            fd_alarm_ = -1;
        }
        if (fd_ap3216c_ >= 0) {
            close(fd_ap3216c_);
            fd_ap3216c_ = -1;
        }
        if (fd_icm20608_ >= 0) {
            close(fd_icm20608_);
            fd_icm20608_ = -1;
        }
        if (fd_key_ >= 0) {
            close(fd_key_);
            fd_key_ = -1;
        }
        led_on_ = false;
        beep_on_ = false;
        alarm_synced_ = false;
    }

    bool read_sensors(SensorSnapshot* out) override {
        if (out == NULL) {
            return false;
        }
        *out = SensorSnapshot();

        if (fd_ap3216c_ >= 0) {
            Ap3216cRaw raw;
            if (read(fd_ap3216c_, &raw, sizeof(raw)) == static_cast<ssize_t>(sizeof(raw))) {
                out->ir = raw.ir;
                out->als = raw.als;
                out->ps = raw.ps;
                out->ap3216c_ok = true;
            }
        }

        if (fd_icm20608_ >= 0) {
            Icm20608Raw raw;
            if (read(fd_icm20608_, &raw, sizeof(raw)) == static_cast<ssize_t>(sizeof(raw))) {
                out->accel_x_g = static_cast<float>(raw.accel_x) / 2048.0f;
                out->accel_y_g = static_cast<float>(raw.accel_y) / 2048.0f;
                out->accel_z_g = static_cast<float>(raw.accel_z) / 2048.0f;
                const float norm = std::sqrt(out->accel_x_g * out->accel_x_g +
                                             out->accel_y_g * out->accel_y_g +
                                             out->accel_z_g * out->accel_z_g);
                out->imu_g_delta = std::fabs(norm - 1.0f);
                out->temp_c = (static_cast<float>(raw.temp) - 25.0f) / 326.8f + 25.0f;
                out->icm20608_ok = true;
            }
        }

        return out->ap3216c_ok || out->icm20608_ok;
    }

    bool poll_key_pressed() override {
        if (fd_key_ < 0) {
            return false;
        }
        struct pollfd pfd;
        pfd.fd = fd_key_;
        pfd.events = POLLIN;
        pfd.revents = 0;

        if (poll(&pfd, 1, 0) <= 0 || (pfd.revents & POLLIN) == 0) {
            return false;
        }

        bool pressed_edge = false;
        while (true) {
            struct input_event ev;
            ssize_t n = read(fd_key_, &ev, sizeof(ev));
            if (n != static_cast<ssize_t>(sizeof(ev))) {
                break;
            }
            if (ev.type == EV_KEY && ev.value == 1) {
                pressed_edge = true;
            }
        }
        return pressed_edge;
    }

    bool set_alarm(bool led_on, bool beep_on) override {
        if (fd_alarm_ < 0) {
            return false;
        }
        if (alarm_synced_ && led_on == led_on_ && beep_on == beep_on_) {
            return true;
        }
        bool ok = true;
        if (!led_on && !beep_on) {
            ok = write_alarm_cmd("all 0");
        } else {
            ok = write_alarm_cmd(led_on ? "led 1" : "led 0") &&
                 write_alarm_cmd(beep_on ? "beep 1" : "beep 0");
        }
        if (ok) {
            led_on_ = led_on;
            beep_on_ = beep_on;
            alarm_synced_ = true;
        }
        return ok;
    }

    const char* backend_name() const override { return "imx6ull-hw"; }

private:
    bool write_alarm_cmd(const char* cmd) {
        const size_t len = std::strlen(cmd);
        return write(fd_alarm_, cmd, len) == static_cast<ssize_t>(len);
    }

    static int open_key_input_by_name(const char* target_name) {
        char path[32];
        char name[128];
        for (int i = 0; i < 16; ++i) {
            std::snprintf(path, sizeof(path), "/dev/input/event%d", i);
            int fd = open(path, O_RDONLY | O_NONBLOCK);
            if (fd < 0) {
                continue;
            }
            std::memset(name, 0, sizeof(name));
            if (ioctl(fd, EVIOCGNAME(sizeof(name)), name) >= 0 &&
                std::strcmp(name, target_name) == 0) {
                std::printf("[HAL-IMX6] bound key input: %s (%s)\n", path, name);
                return fd;
            }
            close(fd);
        }
        return -1;
    }

    int fd_ap3216c_;
    int fd_icm20608_;
    int fd_alarm_;
    int fd_key_;
    bool led_on_;
    bool beep_on_;
    bool alarm_synced_;
};

}  // namespace

std::unique_ptr<ISwarmHal> create_swarm_hal() {
    return std::unique_ptr<ISwarmHal>(new HalImx6());
}

}  // namespace swarm_app