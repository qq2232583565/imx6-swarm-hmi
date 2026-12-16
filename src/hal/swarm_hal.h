#ifndef SWARM_HAL_SWARM_HAL_H
#define SWARM_HAL_SWARM_HAL_H

#include <cstdint>
#include <memory>

namespace swarm_app {

struct SensorSnapshot {
    bool ap3216c_ok;
    uint16_t ir;
    uint16_t als;
    uint16_t ps;

    bool icm20608_ok;
    float accel_x_g;
    float accel_y_g;
    float accel_z_g;
    float imu_g_delta;  // |sqrt(ax^2 + ay^2 + az^2) - 1.0g|
    float temp_c;

    SensorSnapshot()
        : ap3216c_ok(false),
          ir(0),
          als(0),
          ps(0),
          icm20608_ok(false),
          accel_x_g(0.0f),
          accel_y_g(0.0f),
          accel_z_g(1.0f),
          imu_g_delta(0.0f),
          temp_c(25.0f) {}
};

class ISwarmHal {
public:
    virtual ~ISwarmHal() {}

    virtual bool init() = 0;
    virtual void shutdown() = 0;
    virtual bool read_sensors(SensorSnapshot* out) = 0;

    // 非阻塞检查物理急停按键（KEY0）是否产生新的按下边沿
    virtual bool poll_key_pressed() = 0;

    virtual bool set_alarm(bool led_on, bool beep_on) = 0;
    virtual const char* backend_name() const = 0;
};

// 工厂函数：ARM 交叉编译返回 HalImx6，x86 宿主机返回 HalMock（C++11 兼容，不用 make_unique）
std::unique_ptr<ISwarmHal> create_swarm_hal();

}  // namespace swarm_app

#endif  // SWARM_HAL_SWARM_HAL_H