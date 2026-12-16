#include "core/swarm_fsm.h"
#include "core/time_sync.h"

#include <cstdio>
#include <cstdlib>

using namespace swarm_app;

static int g_tests_run = 0;
static int g_tests_failed = 0;

#define EXPECT_TRUE(cond)                                                     \
    do {                                                                      \
        if (!(cond)) {                                                        \
            std::fprintf(stderr, "[FAIL] %s:%d: %s\n", __FILE__, __LINE__,    \
                         #cond);                                              \
            ++g_tests_failed;                                                 \
            return;                                                           \
        }                                                                     \
    } while (0)

#define EXPECT_EQ(a, b)                                                       \
    do {                                                                      \
        if ((a) != (b)) {                                                     \
            std::fprintf(stderr, "[FAIL] %s:%d: %s != %s (%lld vs %lld)\n",   \
                         __FILE__, __LINE__, #a, #b,                          \
                         static_cast<long long>(a),                           \
                         static_cast<long long>(b));                          \
            ++g_tests_failed;                                                 \
            return;                                                           \
        }                                                                     \
    } while (0)

#define RUN_TEST(fn)                                                          \
    do {                                                                      \
        int before = g_tests_failed;                                          \
        ++g_tests_run;                                                        \
        fn();                                                                 \
        if (g_tests_failed == before) {                                       \
            std::printf("[PASS] %s\n", #fn);                                  \
        }                                                                     \
    } while (0)

static void test_fsm_normal_lifecycle() {
    SwarmFsm fsm;
    EXPECT_EQ(fsm.state(), STATE_IDLE);

    CommandInput prep;
    prep.sender_id = "sim-02";
    prep.cmd_id = 1;
    prep.cmd_type = CMD_PREPARE;
    prep.priority = PRIO_CHOREOGRAPHY;
    FsmDecision d1 = fsm.apply_command(prep);
    EXPECT_TRUE(d1.accepted);
    EXPECT_EQ(d1.new_state, STATE_READY);

    CommandInput start;
    start.sender_id = "sim-02";
    start.cmd_id = 2;
    start.cmd_type = CMD_START_AT;
    start.priority = PRIO_CHOREOGRAPHY;
    start.exec_master_us = 10000000LL;
    FsmDecision d2 = fsm.apply_command(start);
    EXPECT_TRUE(d2.accepted);
    EXPECT_TRUE(d2.schedule_start);
    EXPECT_EQ(fsm.state(), STATE_READY);

    EXPECT_TRUE(fsm.on_scheduled_start_fired());
    EXPECT_EQ(fsm.state(), STATE_PERFORMING);
    EXPECT_EQ(fsm.expression(), EXPR_DANCE);

    CommandInput stop;
    stop.sender_id = "sim-02";
    stop.cmd_id = 3;
    stop.cmd_type = CMD_STOP;
    stop.priority = PRIO_CONSOLE_STOP;
    FsmDecision d3 = fsm.apply_command(stop);
    EXPECT_TRUE(d3.accepted);
    EXPECT_TRUE(d3.cancel_scheduled);
    EXPECT_EQ(fsm.state(), STATE_IDLE);
}

static void test_fsm_guards_and_invalid_inputs() {
    SwarmFsm fsm;

    // 未 PREPARE 直接 START_AT 必须拒绝
    CommandInput start;
    start.sender_id = "sim-02";
    start.cmd_id = 1;
    start.cmd_type = CMD_START_AT;
    start.priority = PRIO_CHOREOGRAPHY;
    start.exec_master_us = 5000000LL;
    FsmDecision d1 = fsm.apply_command(start);
    EXPECT_TRUE(!d1.accepted);
    EXPECT_EQ(fsm.state(), STATE_IDLE);

    // PREPARE 后传入非法的 exec_master_us <= 0 必须拒绝
    CommandInput prep;
    prep.sender_id = "sim-02";
    prep.cmd_id = 2;
    prep.cmd_type = CMD_PREPARE;
    prep.priority = PRIO_CHOREOGRAPHY;
    EXPECT_TRUE(fsm.apply_command(prep).accepted);

    start.cmd_id = 3;
    start.exec_master_us = 0;
    EXPECT_TRUE(!fsm.apply_command(start).accepted);
}

static void test_fsm_priority_conflict_resolution() {
    SwarmFsm fsm;

    CommandInput prep;
    prep.sender_id = "sim-02";
    prep.cmd_id = 10;
    prep.cmd_type = CMD_PREPARE;
    prep.priority = PRIO_CHOREOGRAPHY;
    EXPECT_TRUE(fsm.apply_command(prep).accepted);
    EXPECT_TRUE(fsm.on_scheduled_start_fired());
    EXPECT_EQ(fsm.state(), STATE_PERFORMING);

    // 演出中低优先级手势/接近表情（20）不可抢占演出（50）
    CommandInput interact;
    interact.sender_id = "board-01";
    interact.cmd_id = 1;
    interact.cmd_type = CMD_SET_EXPR;
    interact.priority = PRIO_INTERACT;
    interact.payload = "HAPPY";
    FsmDecision d_low = fsm.apply_command(interact);
    EXPECT_TRUE(!d_low.accepted);
    EXPECT_EQ(fsm.expression(), EXPR_DANCE);

    // 高优先级控制台 STOP（80）可以立即抢占演出（50）
    CommandInput stop;
    stop.sender_id = "console";
    stop.cmd_id = 1;
    stop.cmd_type = CMD_STOP;
    stop.priority = PRIO_CONSOLE_STOP;
    FsmDecision d_hi = fsm.apply_command(stop);
    EXPECT_TRUE(d_hi.accepted);
    EXPECT_EQ(fsm.state(), STATE_IDLE);

    // 回到 IDLE 后低优先级表情交互恢复可用
    interact.cmd_id = 2;
    FsmDecision d_idle = fsm.apply_command(interact);
    EXPECT_TRUE(d_idle.accepted);
    EXPECT_EQ(fsm.expression(), EXPR_HAPPY);
}

static void test_fsm_estop_preemption_and_hard_lock() {
    SwarmFsm fsm;

    CommandInput prep;
    prep.sender_id = "sim-02";
    prep.cmd_id = 1;
    prep.cmd_type = CMD_PREPARE;
    prep.priority = PRIO_CHOREOGRAPHY;
    EXPECT_TRUE(fsm.apply_command(prep).accepted);

    // 准备倒计时期间触发急停：强制锁入 ESTOP 且取消调度
    FsmDecision d_es = fsm.trigger_estop("board-01", "KEY0_PRESSED");
    EXPECT_TRUE(d_es.accepted);
    EXPECT_TRUE(d_es.cancel_scheduled);
    EXPECT_EQ(fsm.state(), STATE_ESTOP);
    EXPECT_EQ(fsm.expression(), EXPR_ESTOP);

    // 竞态防护：即使旧定时器意外触发，ESTOP 态也绝不能进入 PERFORMING
    EXPECT_TRUE(!fsm.on_scheduled_start_fired());
    EXPECT_EQ(fsm.state(), STATE_ESTOP);

    // ESTOP 态下普通命令全部被锁死
    CommandInput cmd;
    cmd.sender_id = "sim-02";
    cmd.cmd_id = 2;
    cmd.cmd_type = CMD_PREPARE;
    cmd.priority = PRIO_CHOREOGRAPHY;
    EXPECT_TRUE(!fsm.apply_command(cmd).accepted);

    // 低优先级 RESET_ESTOP 也拒绝
    cmd.cmd_id = 3;
    cmd.cmd_type = CMD_RESET_ESTOP;
    cmd.priority = PRIO_INTERACT;
    EXPECT_TRUE(!fsm.apply_command(cmd).accepted);
    EXPECT_EQ(fsm.state(), STATE_ESTOP);

    // 高优先级 RESET_ESTOP 才允许解锁回 IDLE
    cmd.cmd_id = 4;
    cmd.cmd_type = CMD_RESET_ESTOP;
    cmd.priority = PRIO_ESTOP;
    FsmDecision d_rst = fsm.apply_command(cmd);
    EXPECT_TRUE(d_rst.accepted);
    EXPECT_EQ(fsm.state(), STATE_IDLE);
    EXPECT_EQ(fsm.expression(), EXPR_IDLE);
}

static void test_fsm_cmd_id_dedup() {
    SwarmFsm fsm;

    CommandInput c1;
    c1.sender_id = "sim-02";
    c1.cmd_id = 5;
    c1.cmd_type = CMD_SET_EXPR;
    c1.priority = PRIO_INTERACT;
    c1.payload = "HAPPY";
    EXPECT_TRUE(fsm.apply_command(c1).accepted);

    // 同 sender 重复 cmd_id 或更小 cmd_id 拒绝
    EXPECT_TRUE(!fsm.apply_command(c1).accepted);
    c1.cmd_id = 4;
    EXPECT_TRUE(!fsm.apply_command(c1).accepted);

    // 重置该 sender 序号（模拟对端重启重连）后可重新接收
    fsm.reset_sender_seq("sim-02");
    c1.cmd_id = 1;
    EXPECT_TRUE(fsm.apply_command(c1).accepted);
}

static void test_four_timestamp_math() {
    // 场景 1：Worker 单调时钟比 Master 快 4 秒（offset = M - W = -4,000,000 us）
    // 单程延迟 500 us，Worker 处理耗时 100 us
    FourTimestampResult r1 = compute_four_timestamp_sync(
        1000000LL, 5000500LL, 5000600LL, 1001100LL);
    EXPECT_TRUE(r1.valid);
    EXPECT_EQ(r1.rtt_us, 1000LL);
    EXPECT_EQ(r1.offset_us, -4000000LL);

    // 场景 2：Worker 单调时钟比 Master 慢 10 秒（offset = +10,000,000 us）
    // 单程延迟 300 us，Worker 处理耗时 50 us
    FourTimestampResult r2 = compute_four_timestamp_sync(
        20000000LL, 10000300LL, 10000350LL, 20000650LL);
    EXPECT_TRUE(r2.valid);
    EXPECT_EQ(r2.rtt_us, 600LL);
    EXPECT_EQ(r2.offset_us, 10000000LL);

    // 场景 3：非法时间倒退或超大 RTT 必须判为无效
    FourTimestampResult r_bad1 = compute_four_timestamp_sync(
        1000LL, 2000LL, 2500LL, 1200LL);  // rtt = 200 - 500 = -300 < 0
    EXPECT_TRUE(!r_bad1.valid);

    FourTimestampResult r_bad2 = compute_four_timestamp_sync(
        1000000LL, 1000000LL, 1000000LL, 2000000LL);  // rtt = 1,000,000 > 500,000
    EXPECT_TRUE(!r_bad2.valid);
}

static void test_min_rtt_sliding_window() {
    MinRttFilter filter(4, 500000LL);
    EXPECT_TRUE(!filter.has_estimate());

    // 注入 2 个正常低抖动样本 + 1 个 20ms 非对称拥塞毛刺样本
    EXPECT_TRUE(filter.add_sample(800LL, -4000000LL, 1000LL));
    EXPECT_TRUE(filter.add_sample(600LL, -4000010LL, 2000LL));
    EXPECT_TRUE(filter.add_sample(20600LL, -3990000LL, 3000LL));  // 毛刺！
    EXPECT_EQ(filter.min_rtt_us(), 600LL);
    EXPECT_EQ(filter.best_offset_us(), -4000010LL);
    EXPECT_EQ(filter.theoretical_err_bound_us(), 300LL);

    // 再写入 4 个较新样本（晶振缓慢漂移 +100us），旧样本自然滑出窗口
    EXPECT_TRUE(filter.add_sample(700LL, -3999900LL, 4000LL));
    EXPECT_TRUE(filter.add_sample(680LL, -3999910LL, 5000LL));
    EXPECT_TRUE(filter.add_sample(650LL, -3999905LL, 6000LL));
    EXPECT_TRUE(filter.add_sample(720LL, -3999895LL, 7000LL));
    EXPECT_EQ(filter.sample_count(), 4U);
    EXPECT_EQ(filter.min_rtt_us(), 650LL);
    EXPECT_EQ(filter.best_offset_us(), -3999905LL);
}

static void test_future_trigger_conversion_and_fire() {
    FutureTrigger trig;
    // offset = M - W = -4,000,000 => Master 3,000,000 对应 Worker 7,000,000
    trig.arm(42, 3000000LL, -4000000LL);
    EXPECT_TRUE(trig.is_armed());
    EXPECT_EQ(trig.target_local_us(), 7000000LL);

    // 倒计时中途收到更精确的新偏移，自动修正本地触发目标
    trig.update_offset(-4000100LL);
    EXPECT_EQ(trig.target_local_us(), 7000100LL);

    int64_t err_us = -1;
    EXPECT_TRUE(!trig.poll_fire(7000099LL, &err_us));
    EXPECT_TRUE(trig.is_armed());

    EXPECT_TRUE(trig.poll_fire(7000250LL, &err_us));
    EXPECT_TRUE(!trig.is_armed());
    EXPECT_EQ(err_us, 150LL);  // 晚醒了 150 us
}

int main() {
    RUN_TEST(test_fsm_normal_lifecycle);
    RUN_TEST(test_fsm_guards_and_invalid_inputs);
    RUN_TEST(test_fsm_priority_conflict_resolution);
    RUN_TEST(test_fsm_estop_preemption_and_hard_lock);
    RUN_TEST(test_fsm_cmd_id_dedup);
    RUN_TEST(test_four_timestamp_math);
    RUN_TEST(test_min_rtt_sliding_window);
    RUN_TEST(test_future_trigger_conversion_and_fire);

    std::printf("\n=== Summary: %d run, %d failed ===\n", g_tests_run, g_tests_failed);
    return (g_tests_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}