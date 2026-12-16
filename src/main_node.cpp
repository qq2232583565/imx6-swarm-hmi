#include "common/clock_util.h"
#include "core/swarm_fsm.h"
#include "core/time_sync.h"
#include "core/timeline.h"
#include "dds/dds_bus.h"
#include "hal/swarm_hal.h"
#include "ui/eye_engine.h"

#include <sys/select.h>
#include <unistd.h>

#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

using namespace swarm_app;

namespace {

static const char* kFwVersion = "0.4.0";

#if defined(__arm__) || defined(__aarch64__)
static const char* kPlatform = "imx6ull-arm";
static const bool kDefaultUi = true;
#else
static const char* kPlatform = "ubuntu-x86";
static const bool kDefaultUi = false;
#endif

volatile sig_atomic_t g_running = 1;

void on_signal(int) {
    g_running = 0;
}

template <size_t N>
void copy_cstr(char (&dst)[N], const std::string& src) {
    std::snprintf(dst, N, "%s", src.c_str());
}

bool read_file_text(const std::string& path, std::string* out_text) {
    std::ifstream ifs(path.c_str());
    if (!ifs.is_open()) {
        return false;
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    *out_text = oss.str();
    return true;
}

struct PeerState {
    std::string node_id;
    std::string role;
    std::string platform;
    std::string fw_version;
    int32_t state;
    int32_t expression;
    uint32_t last_seq;
    int64_t last_seen_us;
    bool online;
    uint16_t als;
    uint16_t ps;
    float imu_g_delta;
    float ui_fps;

    MinRttFilter rtt_filter;
    uint32_t pending_sync_seq;
    int32_t reported_sched_err_us;

    uint32_t last_reported_cmd;
    int32_t sync_rounds;
    double sum_abs_obs_skew_ms;
    double max_abs_obs_skew_ms;
    double max_abs_sched_err_ms;
    double max_theory_bound_ms;

    PeerState()
        : state(STATE_IDLE),
          expression(EXPR_IDLE),
          last_seq(0),
          last_seen_us(0),
          online(false),
          als(0),
          ps(0),
          imu_g_delta(0.0f),
          ui_fps(0.0f),
          rtt_filter(8, 500000LL),
          pending_sync_seq(0),
          reported_sched_err_us(0),
          last_reported_cmd(0),
          sync_rounds(0),
          sum_abs_obs_skew_ms(0.0),
          max_abs_obs_skew_ms(0.0),
          max_abs_sched_err_ms(0.0),
          max_theory_bound_ms(0.0) {}
};

bool stdin_has_line() {
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(STDIN_FILENO, &rfds);
    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = 0;
    return select(STDIN_FILENO + 1, &rfds, NULL, NULL, &tv) > 0;
}

void print_usage(const char* prog) {
    std::printf(
        "Usage: %s --node-id <id> --role <master|worker> [--iface <eth1|ens37>]\n"
        "          [--subnet <192.168.5.>] [--script <choreography/demo_dance.json>]\n"
        "          [--ps-thresh <200>] [--imu-thresh <0.85>] [--ui|--no-ui] [--auto-demo <rounds>]\n",
        prog);
}

void print_master_help() {
    std::printf(
        "\n--- Master Interactive Commands (v%s) ---\n"
        "  status            : 显示在线节点、RTT、传感器读数与板端眼屏实测 FPS\n"
        "  demo              : 执行 1 轮完整三轨同步演出 (PREPARE -> START_AT +1.5s -> 剧本结束)\n"
        "  load <json_path>  : 读取 JSON 剧本并热下发给全群\n"
        "  prep / start      : 手动准备 / +1.5s 同步开演\n"
        "  conflict          : 发送低优先级表情交互 SET_EXPR(prio=20) 验证冲突拒绝\n"
        "  stop              : 发送 STOP (prio=80)\n"
        "  estop / reset     : 广播全群急停 / 解锁急停\n"
        "  quit              : 优雅退出\n"
        "---------------------------------------------\n",
        kFwVersion);
}

}  // namespace

int main(int argc, char** argv) {
    std::string node_id = "node-01";
    std::string role = "worker";
    std::string script_path = "choreography/demo_dance.json";
    DdsConfig dds_cfg;
    int auto_demo_rounds = 0;
    uint16_t ps_near_thresh = 200;
    float imu_impact_thresh = 0.85f;
    bool enable_ui = kDefaultUi;

    for (int i = 1; i < argc; ++i) {
        std::string arg(argv[i]);
        if (arg == "--node-id" && i + 1 < argc) {
            node_id = argv[++i];
        } else if (arg == "--role" && i + 1 < argc) {
            role = argv[++i];
        } else if (arg == "--iface" && i + 1 < argc) {
            dds_cfg.preferred_iface = argv[++i];
        } else if (arg == "--subnet" && i + 1 < argc) {
            dds_cfg.subnet_prefix = argv[++i];
        } else if (arg == "--script" && i + 1 < argc) {
            script_path = argv[++i];
        } else if (arg == "--ps-thresh" && i + 1 < argc) {
            ps_near_thresh = static_cast<uint16_t>(std::atoi(argv[++i]));
        } else if (arg == "--imu-thresh" && i + 1 < argc) {
            imu_impact_thresh = static_cast<float>(std::atof(argv[++i]));
        } else if (arg == "--ui") {
            enable_ui = true;
        } else if (arg == "--no-ui") {
            enable_ui = false;
        } else if (arg == "--auto-demo" && i + 1 < argc) {
            auto_demo_rounds = std::atoi(argv[++i]);
        } else if (arg == "-h" || arg == "--help") {
            print_usage(argv[0]);
            return EXIT_SUCCESS;
        }
    }

    const bool is_master = (role == "master");

    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    std::setvbuf(stdout, NULL, _IOLBF, 0);

    DdsBus bus;
    if (!bus.init(dds_cfg)) {
        std::fprintf(stderr, "[FATAL] DdsBus init failed\n");
        return EXIT_FAILURE;
    }

    std::unique_ptr<ISwarmHal> hal = create_swarm_hal();
    hal->init();

    SwarmFsm fsm;
    FutureTrigger trigger;
    TimelineScheduler timeline;
    EyeEngine eye_ui;

    {
        TimelineScript init_script;
        std::string err;
        if (load_choreography_file(script_path, &init_script, &err)) {
            timeline.load_script(init_script);
            std::printf("[%s] [SCRIPT] loaded '%s' from %s (%zu events, %lldms)\n",
                        wall_time_hms().c_str(), init_script.name.c_str(),
                        script_path.c_str(), init_script.events.size(),
                        static_cast<long long>(init_script.duration_ms));
        } else {
            timeline.load_json(default_choreography_json(), &err);
            std::printf("[%s] [SCRIPT] using built-in '%s' (%zu events, %lldms)\n",
                        wall_time_hms().c_str(), timeline.script().name.c_str(),
                        timeline.script().events.size(),
                        static_cast<long long>(timeline.script().duration_ms));
        }
    }

    int64_t my_clock_offset_us = 0;
    int32_t my_rtt_us = 0;
    int32_t my_last_sched_err_us = 0;
    bool my_synced = is_master;
    SensorSnapshot last_sensor;

    std::string current_joint_pose = "STAND_IDLE";
    int32_t current_joint_angle = 0;
    uint32_t beat_flash_seq = 0;

    bool ps_near_latched = false;
    int imu_spike_streak = 0;
    int64_t last_hw_estop_us = 0;
    int64_t estop_beep_off_us = 0;
    int64_t interact_led_off_us = 0;

    uint32_t hb_seq = 0;
    uint32_t cmd_seq = 0;
    uint32_t sync_seq = 0;
    uint32_t estop_seq = 0;

    std::map<std::string, PeerState> peers;

    uint32_t active_round_cmd_id = 0;
    int64_t active_round_exec_master_us = 0;
    int64_t active_round_master_fire_us = 0;
    int current_demo_round = 0;
    int demo_phase = 0;
    int64_t demo_phase_ts_us = 0;
    bool single_demo_requested = false;
    bool auto_demo_summary_printed = false;

    int64_t start_us = monotonic_us();
    int64_t last_hb_tx_us = 0;
    int64_t last_sync_ping_us = 0;
    int64_t last_peer_check_us = 0;
    int64_t last_sensor_poll_us = 0;
    int64_t last_ui_push_us = 0;
    int64_t last_fps_log_us = start_us;
    bool stdin_open = is_master && (isatty(STDIN_FILENO) != 0);

    auto count_online_peers = [&]() -> int32_t {
        int32_t n = 0;
        for (std::map<std::string, PeerState>::const_iterator it = peers.begin();
             it != peers.end(); ++it) {
            if (it->second.online) {
                ++n;
            }
        }
        return n;
    };

    auto push_ui_snapshot = [&]() {
        if (!eye_ui.is_running()) {
            return;
        }
        UiSnapshot ui;
        ui.node_id = node_id;
        ui.script_name = timeline.script().name;
        ui.joint_pose = current_joint_pose;
        ui.joint_angle = current_joint_angle;
        ui.estop_reason = fsm.estop_reason();
        ui.state = static_cast<int32_t>(fsm.state());
        ui.expression = fsm.expression();
        ui.peers_online = count_online_peers();
        ui.min_rtt_ms = my_rtt_us / 1000.0f;
        ui.sched_err_ms = my_last_sched_err_us / 1000.0f;
        ui.als = last_sensor.als;
        ui.ps = last_sensor.ps;
        ui.imu_g_delta = last_sensor.imu_g_delta;
        ui.beat_flash_seq = beat_flash_seq;
        eye_ui.update_snapshot(ui);
    };

    if (enable_ui) {
        if (eye_ui.start()) {
            push_ui_snapshot();
            std::printf("[%s] [EYE-UI] LVGL 800x480 eye animation engine started\n",
                        wall_time_hms().c_str());
        }
    }

    std::printf("[%s] swarm_node v%s started | node_id=%s role=%s platform=%s hal=%s ui=%s bind=%s(%s)\n",
                wall_time_hms().c_str(), kFwVersion, node_id.c_str(),
                role.c_str(), kPlatform, hal->backend_name(),
                eye_ui.is_running() ? "lvgl-fb0" : "off",
                bus.bound_iface().c_str(), bus.bound_ip().c_str());
    if (is_master && auto_demo_rounds > 0) {
        std::printf("[%s] [AUTO-DEMO] enabled: waiting for workers to sync, will run %d rounds\n",
                    wall_time_hms().c_str(), auto_demo_rounds);
    } else if (stdin_open) {
        print_master_help();
    }

    auto send_heartbeat = [&](const std::string& detail) {
        swarm_Heartbeat hb;
        std::memset(&hb, 0, sizeof(hb));
        copy_cstr(hb.node_id, node_id);
        copy_cstr(hb.role, role);
        copy_cstr(hb.platform, kPlatform);
        copy_cstr(hb.fw_version, kFwVersion);
        hb.state = static_cast<int32_t>(fsm.state());
        hb.expression = fsm.expression();
        hb.seq = ++hb_seq;
        hb.mono_ms = monotonic_ms();
        hb.clock_offset_us = my_clock_offset_us;
        hb.rtt_us = my_rtt_us;
        hb.last_sync_err_us = my_last_sched_err_us;
        hb.als = last_sensor.als;
        hb.ps = last_sensor.ps;
        hb.imu_g_delta = last_sensor.imu_g_delta;
        hb.ui_fps = eye_ui.real_fps();
        copy_cstr(hb.detail, detail);
        bus.publish_heartbeat(hb);
    };

    auto enter_estop_hardware_safe = [&]() {
        trigger.cancel();
        timeline.abort();
        interact_led_off_us = 0;
        hal->set_alarm(true, true);
        estop_beep_off_us = monotonic_us() + 200000LL;
        push_ui_snapshot();
    };

    auto broadcast_estop = [&](const std::string& reason) {
        swarm_SwarmEstop es;
        std::memset(&es, 0, sizeof(es));
        copy_cstr(es.source_id, node_id);
        es.estop_seq = ++estop_seq;
        es.active = 1;
        copy_cstr(es.reason, reason);
        bus.publish_estop(es);

        FsmDecision dec = fsm.trigger_estop(node_id, reason);
        enter_estop_hardware_safe();
        std::printf("[%s] [ESTOP LOCAL+BCAST] source=%s reason=%s | %s -> ESTOP\n",
                    wall_time_hms().c_str(), node_id.c_str(), reason.c_str(),
                    state_name(dec.prev_state));
        send_heartbeat("ESTOP:" + reason);
    };

    auto handle_command = [&](const CommandInput& cmd) {
        FsmDecision dec = fsm.apply_command(cmd);
        if (dec.cancel_scheduled) {
            trigger.cancel();
            timeline.abort();
            estop_beep_off_us = 0;
            interact_led_off_us = 0;
            current_joint_pose = "STAND_IDLE";
            current_joint_angle = 0;
            hal->set_alarm(false, false);
        }
        if (dec.accepted && cmd.cmd_type == CMD_LOAD_SCRIPT) {
            std::string parse_err;
            if (timeline.load_json(cmd.payload, &parse_err)) {
                std::printf("[%s] [SCRIPT HOT-LOADED] id=%u name='%s' events=%zu duration=%lldms\n",
                            wall_time_hms().c_str(), cmd.cmd_id,
                            timeline.script().name.c_str(),
                            timeline.script().events.size(),
                            static_cast<long long>(timeline.script().duration_ms));
            } else {
                std::printf("[%s] [SCRIPT ERROR] id=%u invalid JSON: %s (keeping '%s')\n",
                            wall_time_hms().c_str(), cmd.cmd_id,
                            parse_err.c_str(), timeline.script().name.c_str());
            }
            push_ui_snapshot();
            return;
        }
        if (dec.accepted && dec.schedule_start) {
            trigger.arm(cmd.cmd_id, cmd.exec_master_us, my_clock_offset_us);
            int64_t rem_ms = trigger.remaining_us(monotonic_us()) / 1000LL;
            std::printf("[%s] [CMD ACCEPTED] id=%u type=%s prio=%d | armed in %lld ms (offset=%lld us, synced=%s)\n",
                        wall_time_hms().c_str(), cmd.cmd_id,
                        cmd_type_name(cmd.cmd_type), cmd.priority,
                        static_cast<long long>(rem_ms),
                        static_cast<long long>(my_clock_offset_us),
                        my_synced ? "yes" : "no");
        } else if (dec.accepted) {
            std::printf("[%s] [CMD ACCEPTED] id=%u type=%s prio=%d | %s -> %s (expr=%s, reason=%s)\n",
                        wall_time_hms().c_str(), cmd.cmd_id,
                        cmd_type_name(cmd.cmd_type), cmd.priority,
                        state_name(dec.prev_state), state_name(dec.new_state),
                        expr_name(fsm.expression()), dec.reason.c_str());
        } else {
            std::printf("[%s] [CMD REJECTED] id=%u type=%s prio=%d | state=%s reason=%s\n",
                        wall_time_hms().c_str(), cmd.cmd_id,
                        cmd_type_name(cmd.cmd_type), cmd.priority,
                        state_name(fsm.state()), dec.reason.c_str());
        }
        push_ui_snapshot();
    };

    auto broadcast_cmd_all = [&](int32_t type, int32_t prio,
                                 int64_t exec_master_us,
                                 const std::string& payload) -> uint32_t {
        swarm_SwarmCmd msg;
        std::memset(&msg, 0, sizeof(msg));
        copy_cstr(msg.target_id, "ALL");
        copy_cstr(msg.sender_id, node_id);
        msg.cmd_id = ++cmd_seq;
        msg.cmd_type = type;
        msg.priority = prio;
        msg.exec_master_us = exec_master_us;
        copy_cstr(msg.payload, payload);
        bus.publish_cmd(msg);

        CommandInput local_in;
        local_in.sender_id = node_id;
        local_in.cmd_id = msg.cmd_id;
        local_in.cmd_type = type;
        local_in.priority = prio;
        local_in.exec_master_us = exec_master_us;
        local_in.payload = payload;
        handle_command(local_in);
        return msg.cmd_id;
    };

    auto print_status_table = [&]() {
        std::printf("\n[%s] === Swarm Status (self=%s state=%s expr=%s script='%s') ===\n",
                    wall_time_hms().c_str(), node_id.c_str(),
                    state_name(fsm.state()), expr_name(fsm.expression()),
                    timeline.script().name.c_str());
        for (std::map<std::string, PeerState>::const_iterator it = peers.begin();
             it != peers.end(); ++it) {
            const PeerState& p = it->second;
            std::printf("  %-10s (%-11s) %-7s state=%-10s expr=%-5s rtt=%.2fms | ALS=%u PS=%u dG=%.2fg FPS=%.1f\n",
                        p.node_id.c_str(), p.platform.c_str(),
                        p.online ? "ONLINE" : "OFFLINE",
                        state_name(p.state), expr_name(p.expression),
                        p.rtt_filter.has_estimate() ? (p.rtt_filter.min_rtt_us() / 1000.0) : -1.0,
                        p.als, p.ps, p.imu_g_delta, p.ui_fps);
        }
        std::printf("===================================================================================\n");
    };

    auto print_auto_demo_summary = [&]() {
        std::printf("\n==================== SYNC BENCHMARK SUMMARY (%d rounds) ====================\n",
                    auto_demo_rounds);
        for (std::map<std::string, PeerState>::const_iterator it = peers.begin();
             it != peers.end(); ++it) {
            const PeerState& p = it->second;
            if (p.role != "worker") {
                continue;
            }
            double avg_obs = (p.sync_rounds > 0) ? (p.sum_abs_obs_skew_ms / p.sync_rounds) : -1.0;
            std::printf("  peer=%-10s (%-11s) | rounds=%d | min_rtt=%.2fms | max_sched_err=%.2fms | avg_obs_skew=%.2fms | max_obs_skew=%.2fms | max_theory_bound=%.2fms\n",
                        p.node_id.c_str(), p.platform.c_str(), p.sync_rounds,
                        p.rtt_filter.has_estimate() ? (p.rtt_filter.min_rtt_us() / 1000.0) : -1.0,
                        p.max_abs_sched_err_ms, avg_obs, p.max_abs_obs_skew_ms,
                        p.max_theory_bound_ms);
        }
        std::printf("=============================================================================\n");
    };

    while (g_running) {
        const int64_t now_us = monotonic_us();

        // 0a. 本地物理按键 KEY0 急停扫描
        if (hal->poll_key_pressed()) {
            if (now_us - last_hw_estop_us >= 500000LL) {
                last_hw_estop_us = now_us;
                demo_phase = 0;
                broadcast_estop("HW_KEY0_ESTOP");
            }
        }

        // 0b. 触摸屏按钮动作处理（ESTOP / RESET / EXIT）
        UiAction ui_act = eye_ui.poll_action();
        if (ui_act == UI_ACT_ESTOP) {
            demo_phase = 0;
            broadcast_estop("TOUCH_SCREEN_ESTOP");
        } else if (ui_act == UI_ACT_RESET) {
            broadcast_cmd_all(CMD_RESET_ESTOP, PRIO_ESTOP, 0, "touch_reset");
        } else if (ui_act == UI_ACT_EXIT) {
            std::printf("[%s] [EYE-UI] EXIT tapped on touchscreen, shutting down cleanly...\n",
                        wall_time_hms().c_str());
            g_running = 0;
            break;
        }

        // 1. 远端全群急停广播
        std::vector<swarm_SwarmEstop> estops = bus.take_estops();
        for (size_t i = 0; i < estops.size(); ++i) {
            const swarm_SwarmEstop& es = estops[i];
            if (node_id == es.source_id) {
                continue;
            }
            if (es.active == 1) {
                demo_phase = 0;
                FsmDecision dec = fsm.trigger_estop(es.source_id, es.reason);
                enter_estop_hardware_safe();
                std::printf("[%s] [RX ESTOP] from=%s seq=%u reason=%s | %s -> ESTOP\n",
                            wall_time_hms().c_str(), es.source_id, es.estop_seq,
                            es.reason, state_name(dec.prev_state));
                send_heartbeat("ESTOP_ACK");
            }
        }

        // 2. 四时间戳 TimeSync
        std::vector<swarm_TimeSync> syncs = bus.take_time_syncs();
        for (size_t i = 0; i < syncs.size(); ++i) {
            const swarm_TimeSync& ts = syncs[i];
            if (node_id != ts.target_id) {
                continue;
            }

            if (!is_master && ts.kind == 0) {
                const int64_t t2 = monotonic_us();
                swarm_TimeSync pong;
                std::memset(&pong, 0, sizeof(pong));
                copy_cstr(pong.target_id, ts.sender_id);
                copy_cstr(pong.sender_id, node_id);
                pong.sync_seq = ts.sync_seq;
                pong.kind = 1;
                pong.t1_master_us = ts.t1_master_us;
                pong.t2_worker_rx_us = t2;
                pong.t3_worker_tx_us = monotonic_us();
                bus.publish_time_sync(pong);
            } else if (!is_master && ts.kind == 2) {
                my_clock_offset_us = ts.offset_us;
                my_rtt_us = ts.rtt_us;
                my_synced = true;
                if (trigger.is_armed()) {
                    trigger.update_offset(my_clock_offset_us);
                }
            } else if (is_master && ts.kind == 1) {
                const int64_t t4 = monotonic_us();
                std::map<std::string, PeerState>::iterator it = peers.find(ts.sender_id);
                if (it != peers.end()) {
                    FourTimestampResult res = compute_four_timestamp_sync(
                        ts.t1_master_us, ts.t2_worker_rx_us, ts.t3_worker_tx_us, t4);
                    if (res.valid) {
                        it->second.rtt_filter.add_sample(res.rtt_us, res.offset_us, t4);

                        swarm_TimeSync apply;
                        std::memset(&apply, 0, sizeof(apply));
                        copy_cstr(apply.target_id, ts.sender_id);
                        copy_cstr(apply.sender_id, node_id);
                        apply.sync_seq = ts.sync_seq;
                        apply.kind = 2;
                        apply.offset_us = it->second.rtt_filter.best_offset_us();
                        apply.rtt_us = static_cast<int32_t>(it->second.rtt_filter.min_rtt_us());
                        bus.publish_time_sync(apply);
                    }
                }
            }
        }

        // 3. 群控命令 SwarmCmd
        std::vector<swarm_SwarmCmd> cmds = bus.take_cmds();
        for (size_t i = 0; i < cmds.size(); ++i) {
            const swarm_SwarmCmd& c = cmds[i];
            if (node_id == c.sender_id) {
                continue;
            }
            if (std::strcmp(c.target_id, "ALL") != 0 && node_id != c.target_id) {
                continue;
            }
            CommandInput in;
            in.sender_id = c.sender_id;
            in.cmd_id = c.cmd_id;
            in.cmd_type = c.cmd_type;
            in.priority = c.priority;
            in.exec_master_us = c.exec_master_us;
            in.payload = c.payload;
            handle_command(in);
        }

        // 4. 心跳与同步观测
        std::vector<swarm_Heartbeat> hbs = bus.take_heartbeats();
        for (size_t i = 0; i < hbs.size(); ++i) {
            const swarm_Heartbeat& hb = hbs[i];
            const int64_t rx_now_us = monotonic_us();
            if (node_id == hb.node_id) {
                continue;
            }

            std::map<std::string, PeerState>::iterator it = peers.find(hb.node_id);
            bool newly_discovered = (it == peers.end());
            bool reconnected = (!newly_discovered && !it->second.online);

            PeerState& p = peers[hb.node_id];
            p.node_id = hb.node_id;
            p.role = hb.role;
            p.platform = hb.platform;
            p.fw_version = hb.fw_version;
            p.state = hb.state;
            p.expression = hb.expression;
            p.last_seq = hb.seq;
            p.last_seen_us = rx_now_us;
            p.online = true;
            p.als = hb.als;
            p.ps = hb.ps;
            p.imu_g_delta = hb.imu_g_delta;
            p.ui_fps = hb.ui_fps;
            p.reported_sched_err_us = hb.last_sync_err_us;

            if (newly_discovered || reconnected) {
                fsm.reset_sender_seq(p.node_id);
                if (reconnected) {
                    p.rtt_filter.reset();
                }
                std::printf("[%s] [%s] peer=%s role=%s platform=%s fw=%s (total_peers=%zu)\n",
                            wall_time_hms().c_str(),
                            newly_discovered ? "DISCOVERED" : "RECONNECTED",
                            p.node_id.c_str(), p.role.c_str(), p.platform.c_str(),
                            p.fw_version.c_str(), peers.size());
            }

            if (is_master && std::strncmp(hb.detail, "FIRED:", 6) == 0) {
                uint32_t fired_cmd = static_cast<uint32_t>(std::strtoul(hb.detail + 6, NULL, 10));
                if (fired_cmd != 0 && fired_cmd == active_round_cmd_id &&
                    fired_cmd != p.last_reported_cmd) {
                    p.last_reported_cmd = fired_cmd;
                    const int64_t min_rtt = p.rtt_filter.has_estimate()
                                                ? p.rtt_filter.min_rtt_us()
                                                : 0LL;
                    const int64_t one_way_us = min_rtt / 2LL;
                    const int64_t est_fire_master_us = rx_now_us - one_way_us;
                    const int64_t obs_skew_us = est_fire_master_us - active_round_exec_master_us;
                    const int64_t vs_master_us = (active_round_master_fire_us > 0)
                                                     ? (est_fire_master_us - active_round_master_fire_us)
                                                     : obs_skew_us;
                    const double sched_err_ms = hb.last_sync_err_us / 1000.0;
                    const double obs_skew_ms = obs_skew_us / 1000.0;
                    const double vs_master_ms = vs_master_us / 1000.0;
                    const double min_rtt_ms = min_rtt / 1000.0;
                    const double theory_bound_ms = (min_rtt / 2000.0) + std::fabs(sched_err_ms);

                    p.sync_rounds += 1;
                    p.sum_abs_obs_skew_ms += std::fabs(obs_skew_ms);
                    if (std::fabs(obs_skew_ms) > p.max_abs_obs_skew_ms) {
                        p.max_abs_obs_skew_ms = std::fabs(obs_skew_ms);
                    }
                    if (std::fabs(sched_err_ms) > p.max_abs_sched_err_ms) {
                        p.max_abs_sched_err_ms = std::fabs(sched_err_ms);
                    }
                    if (theory_bound_ms > p.max_theory_bound_ms) {
                        p.max_theory_bound_ms = theory_bound_ms;
                    }

                    std::printf("[%s] [SYNC-REPORT] round=%d cmd=%u peer=%-8s (%s) | min_rtt=%.2fms | worker_sched=%+.2fms | master_obs_skew=%+.2fms | vs_master=%+.2fms | theory_bound=%.2fms\n",
                                wall_time_hms().c_str(),
                                current_demo_round, fired_cmd,
                                p.node_id.c_str(), p.platform.c_str(),
                                min_rtt_ms, sched_err_ms, obs_skew_ms,
                                vs_master_ms, theory_bound_ms);
                }
            }
        }

        // 5. 未来绝对时间戳触发 -> 启动三轨时间轴
        if (trigger.is_armed()) {
            int64_t sched_err_us = 0;
            const uint32_t armed_cmd = trigger.cmd_id();
            const int64_t anchor_local_us = trigger.target_local_us();
            const int64_t now_fire_us = monotonic_us();
            if (trigger.poll_fire(now_fire_us, &sched_err_us)) {
                if (fsm.on_scheduled_start_fired()) {
                    my_last_sched_err_us = static_cast<int32_t>(sched_err_us);
                    if (is_master) {
                        active_round_master_fire_us = now_fire_us;
                    }
                    char detail_buf[64];
                    std::snprintf(detail_buf, sizeof(detail_buf), "FIRED:%u", armed_cmd);
                    send_heartbeat(detail_buf);
                    std::printf("[%s] [TRIGGER FIRED!] cmd=%u script='%s' | local_sched_err=%+.2fms (min_rtt=%.2fms)\n",
                                wall_time_hms().c_str(), armed_cmd,
                                timeline.script().name.c_str(),
                                sched_err_us / 1000.0, my_rtt_us / 1000.0);
                    timeline.start(anchor_local_us);
                    push_ui_snapshot();
                }
            }
        }

        // 6. 推进三轨时间轴并实时驱动声光与眼屏节拍脉冲
        if (timeline.is_running()) {
            const int64_t tick_now_us = monotonic_us();
            TimelineTickResult tr = timeline.poll(tick_now_us);
            if (tr.beat_auto_off && fsm.state() == STATE_PERFORMING) {
                hal->set_alarm(false, false);
            }
            bool ui_dirty = false;
            for (size_t i = 0; i < tr.fired_events.size(); ++i) {
                const TimelineEvent& ev = tr.fired_events[i].ev;
                const double err_ms = tr.fired_events[i].dispatch_err_us / 1000.0;
                if (ev.track == TRACK_EXPR) {
                    CommandInput expr_cmd;
                    expr_cmd.sender_id = "timeline";
                    expr_cmd.cmd_id = 0;
                    expr_cmd.cmd_type = CMD_SET_EXPR;
                    expr_cmd.priority = PRIO_CHOREOGRAPHY;
                    expr_cmd.payload = expr_name(ev.expr);
                    fsm.apply_command(expr_cmd);
                    ui_dirty = true;
                    std::printf("[%s] [TIMELINE +%4lldms err=%+.2fms] [EXPR ] -> %s\n",
                                wall_time_hms().c_str(),
                                static_cast<long long>(ev.at_ms), err_ms,
                                expr_name(ev.expr));
                } else if (ev.track == TRACK_BEAT) {
                    hal->set_alarm(ev.led, ev.beep);
                    ++beat_flash_seq;
                    ui_dirty = true;
                    std::printf("[%s] [TIMELINE +%4lldms err=%+.2fms] [BEAT ] led=%d beep=%d hold=%dms\n",
                                wall_time_hms().c_str(),
                                static_cast<long long>(ev.at_ms), err_ms,
                                ev.led ? 1 : 0, ev.beep ? 1 : 0, ev.hold_ms);
                } else if (ev.track == TRACK_JOINT) {
                    current_joint_pose = ev.pose;
                    current_joint_angle = ev.angle_deg;
                    ui_dirty = true;
                    std::printf("[%s] [TIMELINE +%4lldms err=%+.2fms] [JOINT] pose=%-12s angle=%+ddeg\n",
                                wall_time_hms().c_str(),
                                static_cast<long long>(ev.at_ms), err_ms,
                                ev.pose.c_str(), ev.angle_deg);
                }
            }
            if (tr.finished) {
                hal->set_alarm(false, false);
                fsm.on_performance_finished();
                current_joint_pose = "STAND_IDLE";
                current_joint_angle = 0;
                ui_dirty = true;
                std::printf("[%s] [TIMELINE] choreography '%s' completed -> IDLE\n",
                            wall_time_hms().c_str(), timeline.script().name.c_str());
                send_heartbeat("SHOW_DONE");
            }
            if (ui_dirty) {
                push_ui_snapshot();
            }
        }

        // 7. 急停短鸣自动静音 & 交互短闪自动熄灭
        if (estop_beep_off_us > 0 && now_us >= estop_beep_off_us) {
            estop_beep_off_us = 0;
            if (fsm.state() == STATE_ESTOP) {
                hal->set_alarm(true, false);
            }
        }
        if (interact_led_off_us > 0 && now_us >= interact_led_off_us) {
            interact_led_off_us = 0;
            if (fsm.state() == STATE_IDLE || fsm.state() == STATE_READY) {
                hal->set_alarm(false, false);
            }
        }

        // 8. 50ms 传感器采样（AP3216C 靠近笑眼 + ICM-20608 冲击急停）
        if (now_us - last_sensor_poll_us >= 50000LL) {
            last_sensor_poll_us = now_us;
            SensorSnapshot snap;
            if (hal->read_sensors(&snap)) {
                last_sensor = snap;

                if (snap.icm20608_ok) {
                    if (snap.imu_g_delta >= imu_impact_thresh) {
                        ++imu_spike_streak;
                    } else {
                        imu_spike_streak = 0;
                    }
                    const bool hard_hit = (snap.imu_g_delta >= imu_impact_thresh + 0.45f);
                    if ((imu_spike_streak >= 2 || hard_hit) &&
                        (now_us - last_hw_estop_us >= 1000000LL)) {
                        imu_spike_streak = 0;
                        last_hw_estop_us = now_us;
                        demo_phase = 0;
                        char rbuf[64];
                        std::snprintf(rbuf, sizeof(rbuf), "HW_IMU_IMPACT_%.2fg",
                                      snap.imu_g_delta);
                        broadcast_estop(rbuf);
                    }
                }

                if (snap.ap3216c_ok) {
                    const uint16_t release_thresh = static_cast<uint16_t>(ps_near_thresh / 2);
                    if (!ps_near_latched && snap.ps >= ps_near_thresh) {
                        ps_near_latched = true;
                        CommandInput icmd;
                        icmd.sender_id = "ap3216c";
                        icmd.cmd_id = 0;
                        icmd.cmd_type = CMD_SET_EXPR;
                        icmd.priority = PRIO_INTERACT;
                        icmd.payload = "HAPPY";
                        FsmDecision dec = fsm.apply_command(icmd);
                        if (dec.accepted) {
                            hal->set_alarm(true, false);
                            interact_led_off_us = monotonic_us() + 150000LL;
                            std::printf("[%s] [HW-INTERACT] AP3216C near (ps=%u als=%u) -> EXPR=HAPPY\n",
                                        wall_time_hms().c_str(), snap.ps, snap.als);
                            push_ui_snapshot();
                            send_heartbeat("INTERACT_NEAR");
                        } else {
                            std::printf("[%s] [HW-INTERACT] AP3216C near (ps=%u) ignored: state=%s reason=%s\n",
                                        wall_time_hms().c_str(), snap.ps,
                                        state_name(fsm.state()), dec.reason.c_str());
                        }
                    } else if (ps_near_latched && snap.ps < release_thresh) {
                        ps_near_latched = false;
                        if (fsm.state() == STATE_IDLE) {
                            CommandInput rcmd;
                            rcmd.sender_id = "ap3216c";
                            rcmd.cmd_id = 0;
                            rcmd.cmd_type = CMD_SET_EXPR;
                            rcmd.priority = PRIO_INTERACT;
                            rcmd.payload = "IDLE";
                            fsm.apply_command(rcmd);
                            std::printf("[%s] [HW-INTERACT] AP3216C away (ps=%u) -> EXPR=IDLE\n",
                                        wall_time_hms().c_str(), snap.ps);
                            push_ui_snapshot();
                        }
                    }
                }
            }
        }

        // 8b. 100ms 定期刷新眼屏遥测快照 & 每 5 秒打印实测 FPS
        if (eye_ui.is_running() && (now_us - last_ui_push_us >= 100000LL)) {
            last_ui_push_us = now_us;
            push_ui_snapshot();
        }
        if (eye_ui.is_running() && (now_us - last_fps_log_us >= 5000000LL)) {
            last_fps_log_us = now_us;
            std::printf("[%s] [EYE-UI] real_fps=%.1f state=%s expr=%s rtt=%.2fms\n",
                        wall_time_hms().c_str(), eye_ui.real_fps(),
                        state_name(fsm.state()), expr_name(fsm.expression()),
                        my_rtt_us / 1000.0);
        }

        // 9. 定期心跳（1000 ms）
        if (now_us - last_hb_tx_us >= 1000000LL) {
            last_hb_tx_us = now_us;
            send_heartbeat("hb");
        }

        // 10. 节点离线检测（4s 超时）
        if (now_us - last_peer_check_us >= 1000000LL) {
            last_peer_check_us = now_us;
            for (std::map<std::string, PeerState>::iterator it = peers.begin();
                 it != peers.end(); ++it) {
                if (it->second.online && (now_us - it->second.last_seen_us > 4000000LL)) {
                    it->second.online = false;
                    std::printf("[%s] [PEER OFFLINE] peer=%s\n",
                                wall_time_hms().c_str(), it->second.node_id.c_str());
                }
            }
        }

        // 11. Master 周期四时间戳对时（500 ms）
        if (is_master && (now_us - last_sync_ping_us >= 500000LL)) {
            last_sync_ping_us = now_us;
            for (std::map<std::string, PeerState>::iterator it = peers.begin();
                 it != peers.end(); ++it) {
                if (!it->second.online || it->second.role != "worker") {
                    continue;
                }
                swarm_TimeSync ping;
                std::memset(&ping, 0, sizeof(ping));
                copy_cstr(ping.target_id, it->second.node_id);
                copy_cstr(ping.sender_id, node_id);
                ping.sync_seq = ++sync_seq;
                ping.kind = 0;
                ping.t1_master_us = monotonic_us();
                it->second.pending_sync_seq = ping.sync_seq;
                bus.publish_time_sync(ping);
            }
        }

        // 12. Master 演练流程
        if (is_master) {
            bool need_demo = single_demo_requested ||
                             (auto_demo_rounds > 0 && current_demo_round < auto_demo_rounds);
            if (demo_phase == 0 && need_demo) {
                int online_workers = 0;
                int synced_workers = 0;
                for (std::map<std::string, PeerState>::const_iterator it = peers.begin();
                     it != peers.end(); ++it) {
                    if (it->second.online && it->second.role == "worker") {
                        ++online_workers;
                        if (it->second.rtt_filter.sample_count() >= 4) {
                            ++synced_workers;
                        }
                    }
                }
                if (online_workers > 0 && synced_workers == online_workers &&
                    (single_demo_requested || (now_us - start_us >= 3500000LL)) &&
                    fsm.state() == STATE_IDLE) {
                    ++current_demo_round;
                    single_demo_requested = false;
                    std::printf("\n[%s] >>> [DEMO ROUND %d] PREPARE -> START_AT (+1.5s, script='%s') <<<\n",
                                wall_time_hms().c_str(), current_demo_round,
                                timeline.script().name.c_str());
                    broadcast_cmd_all(CMD_PREPARE, PRIO_CHOREOGRAPHY, 0, "demo");
                    demo_phase = 1;
                    demo_phase_ts_us = monotonic_us();
                }
            } else if (demo_phase == 1 && (now_us - demo_phase_ts_us >= 300000LL)) {
                active_round_exec_master_us = monotonic_us() + 1500000LL;
                active_round_master_fire_us = 0;
                active_round_cmd_id = broadcast_cmd_all(
                    CMD_START_AT, PRIO_CHOREOGRAPHY, active_round_exec_master_us, "demo");
                demo_phase = 2;
                demo_phase_ts_us = active_round_exec_master_us;
            } else if (demo_phase == 2 &&
                       (now_us >= active_round_exec_master_us + 200000LL) &&
                       !timeline.is_running() && !trigger.is_armed()) {
                demo_phase = 3;
                demo_phase_ts_us = monotonic_us();
            } else if (demo_phase == 3 && (now_us - demo_phase_ts_us >= 800000LL)) {
                demo_phase = 0;
                if (auto_demo_rounds > 0 && current_demo_round >= auto_demo_rounds &&
                    !auto_demo_summary_printed) {
                    auto_demo_summary_printed = true;
                    print_auto_demo_summary();
                }
            }
        }

        // 13. Master 交互终端命令
        if (stdin_open && stdin_has_line()) {
            char line[256];
            if (std::fgets(line, sizeof(line), stdin) == NULL) {
                stdin_open = false;
            } else {
                std::string cmd_str(line);
                while (!cmd_str.empty() &&
                       (cmd_str[cmd_str.size() - 1] == '\n' ||
                        cmd_str[cmd_str.size() - 1] == '\r' ||
                        cmd_str[cmd_str.size() - 1] == ' ')) {
                    cmd_str.erase(cmd_str.size() - 1);
                }
                if (cmd_str == "status" || cmd_str == "s") {
                    print_status_table();
                } else if (cmd_str == "demo") {
                    if (fsm.state() != STATE_IDLE) {
                        std::printf("[WARN] current state=%s, run 'stop' or 'reset' first\n",
                                    state_name(fsm.state()));
                    } else {
                        single_demo_requested = true;
                    }
                } else if (cmd_str.compare(0, 5, "load ") == 0) {
                    std::string path = cmd_str.substr(5);
                    std::string text;
                    if (!read_file_text(path, &text)) {
                        std::printf("[ERR] cannot read script file: %s\n", path.c_str());
                    } else if (text.size() >= 2048U) {
                        std::printf("[ERR] script too large (%zu >= 2048 bytes)\n", text.size());
                    } else {
                        broadcast_cmd_all(CMD_LOAD_SCRIPT, PRIO_CHOREOGRAPHY, 0, text);
                    }
                } else if (cmd_str == "prep") {
                    broadcast_cmd_all(CMD_PREPARE, PRIO_CHOREOGRAPHY, 0, "manual");
                } else if (cmd_str == "start") {
                    active_round_exec_master_us = monotonic_us() + 1500000LL;
                    active_round_master_fire_us = 0;
                    ++current_demo_round;
                    active_round_cmd_id = broadcast_cmd_all(
                        CMD_START_AT, PRIO_CHOREOGRAPHY, active_round_exec_master_us, "manual");
                } else if (cmd_str == "conflict") {
                    broadcast_cmd_all(CMD_SET_EXPR, PRIO_INTERACT, 0, "HAPPY");
                } else if (cmd_str == "stop") {
                    demo_phase = 0;
                    broadcast_cmd_all(CMD_STOP, PRIO_CONSOLE_STOP, 0, "manual");
                } else if (cmd_str == "estop") {
                    demo_phase = 0;
                    broadcast_estop("MANUAL_CONSOLE_ESTOP");
                } else if (cmd_str == "reset") {
                    broadcast_cmd_all(CMD_RESET_ESTOP, PRIO_ESTOP, 0, "manual");
                } else if (cmd_str == "help" || cmd_str == "h") {
                    print_master_help();
                } else if (cmd_str == "quit" || cmd_str == "q") {
                    g_running = 0;
                }
            }
        }

        // 14. 统一高精度事件等待
        int64_t next_deadline = -1LL;
        if (trigger.is_armed()) {
            next_deadline = trigger.target_local_us();
        }
        const int64_t tl_dl = timeline.next_deadline_us();
        if (tl_dl > 0 && (next_deadline < 0 || tl_dl < next_deadline)) {
            next_deadline = tl_dl;
        }
        if (estop_beep_off_us > 0 && (next_deadline < 0 || estop_beep_off_us < next_deadline)) {
            next_deadline = estop_beep_off_us;
        }

        int64_t wait_us = 15000LL;
        if (next_deadline > 0) {
            const int64_t rem_us = next_deadline - monotonic_us();
            if (rem_us <= 0) {
                continue;
            }
            if (rem_us <= 2000LL) {
                sleep_until_mono_us(next_deadline);
                continue;
            }
            if (rem_us - 1500LL < wait_us) {
                wait_us = rem_us - 1500LL;
            }
        }
        bus.wait_events(wait_us);
    }

    std::printf("[%s] swarm_node %s shutting down cleanly.\n",
                wall_time_hms().c_str(), node_id.c_str());
    eye_ui.stop();
    hal->shutdown();
    bus.shutdown();
    return EXIT_SUCCESS;
}