#ifndef SWARM_CORE_SWARM_FSM_H
#define SWARM_CORE_SWARM_FSM_H

#include <cstdint>
#include <map>
#include <string>

namespace swarm_app {

// 与 idl/SwarmMsg.idl 字段定义保持严格 1-to-1 一致
enum SwarmState {
    STATE_IDLE = 0,
    STATE_READY = 1,
    STATE_PERFORMING = 2,
    STATE_ESTOP = 3
};

enum SwarmExpr {
    EXPR_IDLE = 0,
    EXPR_BLINK = 1,
    EXPR_HAPPY = 2,
    EXPR_DANCE = 3,
    EXPR_ALERT = 4,
    EXPR_ESTOP = 5
};

enum CmdType {
    CMD_NOP = 0,
    CMD_PREPARE = 1,
    CMD_START_AT = 2,
    CMD_STOP = 3,
    CMD_SET_EXPR = 4,
    CMD_LOAD_SCRIPT = 5,
    CMD_RESET_ESTOP = 6
};

enum CmdPriority {
    PRIO_NONE = 0,
    PRIO_INTERACT = 20,
    PRIO_CHOREOGRAPHY = 50,
    PRIO_CONSOLE_STOP = 80,
    PRIO_ESTOP = 100
};

struct CommandInput {
    std::string sender_id;
    uint32_t cmd_id;
    int32_t cmd_type;
    int32_t priority;
    int64_t exec_master_us;
    std::string payload;

    CommandInput()
        : cmd_id(0),
          cmd_type(CMD_NOP),
          priority(PRIO_NONE),
          exec_master_us(0) {}
};

struct FsmDecision {
    bool accepted;
    SwarmState prev_state;
    SwarmState new_state;
    bool schedule_start;
    bool cancel_scheduled;
    std::string reason;

    FsmDecision()
        : accepted(false),
          prev_state(STATE_IDLE),
          new_state(STATE_IDLE),
          schedule_start(false),
          cancel_scheduled(false) {}
};

class SwarmFsm {
public:
    SwarmFsm();

    // 处理来自 DDS 或本地控制台的控制命令（含去重、ESTOP 锁、优先级仲裁）
    FsmDecision apply_command(const CommandInput& cmd);

    // 最高优先级急停触发（物理按键 / IMU 冲击 / 全群 ESTOP 广播）
    FsmDecision trigger_estop(const std::string& source_id, const std::string& reason);

    // 未来绝对时间戳到达时调用：仅在 READY 状态才真正进入 PERFORMING
    bool on_scheduled_start_fired();

    // 演出自然结束时调用：PERFORMING -> IDLE
    bool on_performance_finished();

    // 当对端节点离线重连时清理其 cmd_id 记录，避免重启后序号回零被误拒
    void reset_sender_seq(const std::string& sender_id);

    SwarmState state() const { return state_; }
    int32_t active_priority() const { return active_priority_; }
    int32_t expression() const { return expression_; }
    const std::string& estop_source() const { return estop_source_; }
    const std::string& estop_reason() const { return estop_reason_; }
    const std::string& loaded_script() const { return loaded_script_; }

private:
    SwarmState state_;
    int32_t active_priority_;
    int32_t expression_;
    std::string estop_source_;
    std::string estop_reason_;
    std::string loaded_script_;
    std::map<std::string, uint32_t> last_cmd_id_by_sender_;
};

}  // namespace swarm_app

#endif  // SWARM_CORE_SWARM_FSM_H