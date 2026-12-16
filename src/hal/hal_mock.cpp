#include "hal/swarm_hal.h"

#include <cstdio>

namespace swarm_app {
namespace {

class HalMock : public ISwarmHal {
public:
    HalMock() : initialized_(false), led_on_(false), beep_on_(false) {}
    ~HalMock() override { shutdown(); }

    bool init() override {
        initialized_ = true;
        led_on_ = false;
        beep_on_ = false;
        std::printf("[HAL-MOCK] initialized (x86 virtual sensors & actuator)\n");
        return true;
    }

    void shutdown() override {
        if (!initialized_) {
            return;
        }
        set_alarm(false, false);
        initialized_ = false;
    }

    bool read_sensors(SensorSnapshot* out) override {
        if (!initialized_ || out == NULL) {
            return false;
        }
        *out = SensorSnapshot();
        out->ap3216c_ok = true;
        out->ir = 8;
        out->als = 360;
        out->ps = 20;

        out->icm20608_ok = true;
        out->accel_x_g = 0.01f;
        out->accel_y_g = -0.01f;
        out->accel_z_g = 1.00f;
        out->imu_g_delta = 0.01f;
        out->temp_c = 26.5f;
        return true;
    }

    bool poll_key_pressed() override {
        return false;
    }

    bool set_alarm(bool led_on, bool beep_on) override {
        if (!initialized_) {
            return false;
        }
        if (led_on != led_on_ || beep_on != beep_on_) {
            led_on_ = led_on;
            beep_on_ = beep_on;
            std::printf("[HAL-MOCK] actuator -> led=%d beep=%d\n",
                        led_on_ ? 1 : 0, beep_on_ ? 1 : 0);
        }
        return true;
    }

    const char* backend_name() const override { return "x86-mock"; }

private:
    bool initialized_;
    bool led_on_;
    bool beep_on_;
};

}  // namespace

std::unique_ptr<ISwarmHal> create_swarm_hal() {
    return std::unique_ptr<ISwarmHal>(new HalMock());
}

}  // namespace swarm_app