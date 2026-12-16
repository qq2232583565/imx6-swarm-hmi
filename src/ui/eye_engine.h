#ifndef SWARM_UI_EYE_ENGINE_H
#define SWARM_UI_EYE_ENGINE_H

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace swarm_app {

enum UiAction {
    UI_ACT_NONE = 0,
    UI_ACT_ESTOP = 1,
    UI_ACT_RESET = 2,
    UI_ACT_EXIT = 3
};

struct UiSnapshot {
    std::string node_id;
    std::string script_name;
    std::string joint_pose;
    std::string estop_reason;
    int32_t state;
    int32_t expression;
    int32_t joint_angle;
    int32_t peers_online;
    float min_rtt_ms;
    float sched_err_ms;
    uint16_t als;
    uint16_t ps;
    float imu_g_delta;
    uint32_t beat_flash_seq;

    UiSnapshot()
        : joint_pose("STAND_IDLE"),
          state(0),
          expression(0),
          joint_angle(0),
          peers_online(0),
          min_rtt_ms(0.0f),
          sched_err_ms(0.0f),
          als(0),
          ps(0),
          imu_g_delta(0.0f),
          beat_flash_seq(0) {}
};

// 800x480 LVGL 8.3.11 机器人眼屏表情动画引擎（独立渲染线程）
class EyeEngine {
public:
    EyeEngine();
    ~EyeEngine();

    bool start();
    void stop();

    void update_snapshot(const UiSnapshot& snap);
    UiAction poll_action();

    bool is_running() const { return running_.load(); }
    float real_fps() const { return real_fps_.load(); }

private:
    void render_loop();

    std::atomic<bool> running_;
    std::atomic<int> pending_action_;
    std::atomic<float> real_fps_;
    std::mutex snap_mutex_;
    UiSnapshot snapshot_;
    std::thread worker_;
};

}  // namespace swarm_app

#endif  // SWARM_UI_EYE_ENGINE_H