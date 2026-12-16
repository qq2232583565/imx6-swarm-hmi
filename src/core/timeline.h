#ifndef SWARM_CORE_TIMELINE_H
#define SWARM_CORE_TIMELINE_H

#include "core/swarm_fsm.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace swarm_app {

enum TrackType {
    TRACK_EXPR = 0,
    TRACK_BEAT = 1,
    TRACK_JOINT = 2
};

inline const char* track_name(TrackType t) {
    switch (t) {
        case TRACK_EXPR:  return "expr";
        case TRACK_BEAT:  return "beat";
        case TRACK_JOINT: return "joint";
        default:          return "unknown";
    }
}

struct TimelineEvent {
    int64_t at_ms;
    TrackType track;

    // TRACK_EXPR
    int32_t expr;

    // TRACK_BEAT (LED / 蜂鸣器脉冲)
    bool led;
    bool beep;
    int32_t hold_ms;

    // TRACK_JOINT (虚拟肢体/关节目标姿态)
    std::string pose;
    int32_t angle_deg;

    TimelineEvent()
        : at_ms(0),
          track(TRACK_EXPR),
          expr(EXPR_IDLE),
          led(false),
          beep(false),
          hold_ms(120),
          angle_deg(0) {}
};

struct TimelineScript {
    std::string name;
    int64_t duration_ms;
    std::vector<TimelineEvent> events;

    TimelineScript() : duration_ms(0) {}
};

struct DispatchedEvent {
    TimelineEvent ev;
    int64_t dispatch_err_us;  // actual_local_us - scheduled_local_us

    DispatchedEvent() : dispatch_err_us(0) {}
};

struct TimelineTickResult {
    std::vector<DispatchedEvent> fired_events;
    bool beat_auto_off;   // 上一个声光节拍脉冲已到 hold_ms，应关闭 LED/BEEP
    bool finished;        // 整场剧本达到 duration_ms 自然结束

    TimelineTickResult() : beat_auto_off(false), finished(false) {}
};

// 解析声明式 JSON 剧本（零第三方依赖，严格校验语法与字段合法性）
bool parse_choreography_json(const std::string& json_text,
                             TimelineScript* out_script,
                             std::string* out_err);

// 从磁盘文件加载并解析 JSON 剧本
bool load_choreography_file(const std::string& path,
                            TimelineScript* out_script,
                            std::string* out_err);

// 内置默认演示剧本（当磁盘文件与远程剧本均未提供时作为安全兜底）
std::string default_choreography_json();

// 基于 CLOCK_MONOTONIC 的三轨无累计漂移统一事件时间轴调度器
class TimelineScheduler {
public:
    TimelineScheduler();

    bool load_script(const TimelineScript& script);
    bool load_json(const std::string& json_text, std::string* out_err);

    // 以绝对单调时间 start_local_us 为 t=0 锚点开演（与 FutureTrigger 目标时刻严格对齐）
    bool start(int64_t start_local_us);

    // 急停或 STOP 抢占：立即中止后续所有事件并复位脉冲状态
    void abort();

    // 推进时间轴：派发所有已到期事件、处理声光脉冲自动关断与演出自然结束
    TimelineTickResult poll(int64_t now_local_us);

    // 返回下一个需要精确唤醒的本地单调时间戳（无挂起项返回 -1）
    int64_t next_deadline_us() const;

    bool has_script() const { return has_script_; }
    bool is_running() const { return running_; }
    bool beat_active() const { return beat_active_; }
    const TimelineScript& script() const { return script_; }
    size_t next_event_index() const { return next_idx_; }
    int64_t start_local_us() const { return start_local_us_; }

private:
    TimelineScript script_;
    bool has_script_;
    bool running_;
    int64_t start_local_us_;
    size_t next_idx_;
    bool beat_active_;
    int64_t beat_off_us_;
};

}  // namespace swarm_app

#endif  // SWARM_CORE_TIMELINE_H