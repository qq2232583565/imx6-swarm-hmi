#include "core/swarm_fsm.h"

#include <cerrno>
#include <cstdlib>

namespace swarm_app {

namespace {

bool parse_expression_id(const std::string& payload, int32_t* out_expr) {
    if (payload.empty() || out_expr == NULL) {
        return false;
    }
    char* endptr = NULL;
    errno = 0;
    long val = std::strtol(payload.c_str(), &endptr, 10);
    if (errno == 0 && endptr != payload.c_str() && *endptr == '\0') {
        if (val >= EXPR_IDLE && val <= EXPR_ESTOP) {
            *out_expr = static_cast<int32_t>(val);
            return true;
        }
        return false;
    }
    if (payload == "IDLE")  { *out_expr = EXPR_IDLE;  return true; }
    if (payload == "BLINK") { *out_expr = EXPR_BLINK; return true; }
    if (payload == "HAPPY") { *out_expr = EXPR_HAPPY; return true; }
    if (payload == "DANCE") { *out_expr = EXPR_DANCE; return true; }
    if (payload == "ALERT") { *out_expr = EXPR_ALERT; return true; }
    if (payload == "ESTOP") { *out_expr = EXPR_ESTOP; return true; }
    return false;
}

}  // namespace

SwarmFsm::SwarmFsm()
    : state_(STATE_IDLE),
      active_priority_(PRIO_NONE),
      expression_(EXPR_IDLE) {}

void SwarmFsm::reset_sender_seq(const std::string& sender_id) {
    last_cmd_id_by_sender_.erase(sender_id);
}

FsmDecision SwarmFsm::trigger_estop(const std::string& source_id,
                                    const std::string& reason) {
    FsmDecision dec;
    dec.accepted = true;
    dec.prev_state = state_;
    dec.new_state = STATE_ESTOP;
    dec.schedule_start = false;
    dec.cancel_scheduled = true;
    dec.reason = "estop_triggered";

    state_ = STATE_ESTOP;
    active_priority_ = PRIO_ESTOP;
    expression_ = EXPR_ESTOP;
    estop_source_ = source_id;
    estop_reason_ = reason.empty() ? "unspecified" : reason;
    return dec;
}

FsmDecision SwarmFsm::apply_command(const CommandInput& cmd) {
    FsmDecision dec;
    dec.prev_state = state_;
    dec.new_state = state_;

    // 1. 同一发送方的重复/过期 cmd_id 过滤（cmd_id == 0 保留给无序号本地测试命令）
    if (cmd.cmd_id != 0 && !cmd.sender_id.empty()) {
        std::map<std::string, uint32_t>::const_iterator it =
            last_cmd_id_by_sender_.find(cmd.sender_id);
        if (it != last_cmd_id_by_sender_.end() && cmd.cmd_id <= it->second) {
            dec.accepted = false;
            dec.reason = "duplicate_or_stale_cmd_id";
            return dec;
        }
    }

    // 2. ESTOP 强锁定规则：处于急停态时，仅允许高优先级 RESET_ESTOP 解锁
    if (state_ == STATE_ESTOP) {
        if (cmd.cmd_type != CMD_RESET_ESTOP) {
            dec.accepted = false;
            dec.reason = "locked_in_estop";
            return dec;
        }
        if (cmd.priority < PRIO_CONSOLE_STOP) {
            dec.accepted = false;
            dec.reason = "reset_estop_priority_too_low";
            return dec;
        }
        state_ = STATE_IDLE;
        active_priority_ = PRIO_NONE;
        expression_ = EXPR_IDLE;
        estop_source_.clear();
        estop_reason_.clear();

        if (cmd.cmd_id != 0 && !cmd.sender_id.empty()) {
            last_cmd_id_by_sender_[cmd.sender_id] = cmd.cmd_id;
        }
        dec.accepted = true;
        dec.new_state = state_;
        dec.cancel_scheduled = true;
        dec.reason = "estop_cleared";
        return dec;
    }

    // 3. 优先级冲突消解：低优先级命令不可抢占当前高优先级任务
    if (cmd.priority < active_priority_) {
        dec.accepted = false;
        dec.reason = "preempted_by_higher_priority";
        return dec;
    }

    // 4. 按命令类型执行状态迁移
    switch (cmd.cmd_type) {
        case CMD_NOP:
            dec.accepted = true;
            dec.reason = "nop_ok";
            break;

        case CMD_PREPARE:
            if (state_ == STATE_PERFORMING) {
                dec.accepted = false;
                dec.reason = "must_stop_before_prepare";
                return dec;
            }
            state_ = STATE_READY;
            active_priority_ = (cmd.priority > PRIO_NONE) ? cmd.priority : PRIO_CHOREOGRAPHY;
            expression_ = EXPR_BLINK;
            dec.accepted = true;
            dec.new_state = state_;
            dec.reason = "prepared_ready";
            break;

        case CMD_START_AT:
            if (state_ != STATE_READY) {
                dec.accepted = false;
                dec.reason = "not_ready_for_start";
                return dec;
            }
            if (cmd.exec_master_us <= 0) {
                dec.accepted = false;
                dec.reason = "invalid_exec_timestamp";
                return dec;
            }
            // 保持 READY 状态直到未来绝对时间戳真正到达（防止提前切入 PERFORMING）
            active_priority_ = (cmd.priority > active_priority_) ? cmd.priority : active_priority_;
            dec.accepted = true;
            dec.new_state = state_;
            dec.schedule_start = true;
            dec.reason = "start_scheduled";
            break;

        case CMD_STOP:
            state_ = STATE_IDLE;
            active_priority_ = PRIO_NONE;
            expression_ = EXPR_IDLE;
            dec.accepted = true;
            dec.new_state = state_;
            dec.cancel_scheduled = true;
            dec.reason = "stopped_to_idle";
            break;

        case CMD_SET_EXPR: {
            int32_t expr = EXPR_IDLE;
            if (!parse_expression_id(cmd.payload, &expr)) {
                dec.accepted = false;
                dec.reason = "invalid_expression_payload";
                return dec;
            }
            expression_ = expr;
            dec.accepted = true;
            dec.new_state = state_;
            dec.reason = "expression_updated";
            break;
        }

        case CMD_LOAD_SCRIPT:
            if (state_ == STATE_PERFORMING) {
                dec.accepted = false;
                dec.reason = "cannot_load_while_performing";
                return dec;
            }
            loaded_script_ = cmd.payload;
            dec.accepted = true;
            dec.new_state = state_;
            dec.reason = "script_loaded";
            break;

        case CMD_RESET_ESTOP:
            dec.accepted = true;
            dec.new_state = state_;
            dec.reason = "not_in_estop";
            break;

        default:
            dec.accepted = false;
            dec.reason = "unknown_cmd_type";
            return dec;
    }

    if (dec.accepted && cmd.cmd_id != 0 && !cmd.sender_id.empty()) {
        last_cmd_id_by_sender_[cmd.sender_id] = cmd.cmd_id;
    }
    return dec;
}

bool SwarmFsm::on_scheduled_start_fired() {
    // 竞态保护：若等待倒计时期间收到 STOP 或 ESTOP，绝不允许再切入 PERFORMING
    if (state_ != STATE_READY) {
        return false;
    }
    state_ = STATE_PERFORMING;
    expression_ = EXPR_DANCE;
    return true;
}

bool SwarmFsm::on_performance_finished() {
    if (state_ != STATE_PERFORMING) {
        return false;
    }
    state_ = STATE_IDLE;
    active_priority_ = PRIO_NONE;
    expression_ = EXPR_IDLE;
    return true;
}

}  // namespace swarm_app