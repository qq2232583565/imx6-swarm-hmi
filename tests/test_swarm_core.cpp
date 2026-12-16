#include "core/swarm_fsm.h"
#include "core/time_sync.h"
#include "core/timeline.h"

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

    CommandInput start;
    start.sender_id = "sim-02";
    start.cmd_id = 1;
    start.cmd_type = CMD_START_AT;
    start.priority = PRIO_CHOREOGRAPHY;
    start.exec_master_us = 5000000LL;
    FsmDecision d1 = fsm.apply_command(start);
    EXPECT_TRUE(!d1.accepted);
    EXPECT_EQ(fsm.state(), STATE_IDLE);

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

    CommandInput interact;
    interact.sender_id = "board-01";
    interact.cmd_id = 1;
    interact.cmd_type = CMD_SET_EXPR;
    interact.priority = PRIO_INTERACT;
    interact.payload = "HAPPY";
    FsmDecision d_low = fsm.apply_command(interact);
    EXPECT_TRUE(!d_low.accepted);
    EXPECT_EQ(fsm.expression(), EXPR_DANCE);

    CommandInput stop;
    stop.sender_id = "console";
    stop.cmd_id = 1;
    stop.cmd_type = CMD_STOP;
    stop.priority = PRIO_CONSOLE_STOP;
    FsmDecision d_hi = fsm.apply_command(stop);
    EXPECT_TRUE(d_hi.accepted);
    EXPECT_EQ(fsm.state(), STATE_IDLE);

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

    FsmDecision d_es = fsm.trigger_estop("board-01", "KEY0_PRESSED");
    EXPECT_TRUE(d_es.accepted);
    EXPECT_TRUE(d_es.cancel_scheduled);
    EXPECT_EQ(fsm.state(), STATE_ESTOP);
    EXPECT_EQ(fsm.expression(), EXPR_ESTOP);

    EXPECT_TRUE(!fsm.on_scheduled_start_fired());
    EXPECT_EQ(fsm.state(), STATE_ESTOP);

    CommandInput cmd;
    cmd.sender_id = "sim-02";
    cmd.cmd_id = 2;
    cmd.cmd_type = CMD_PREPARE;
    cmd.priority = PRIO_CHOREOGRAPHY;
    EXPECT_TRUE(!fsm.apply_command(cmd).accepted);

    cmd.cmd_id = 3;
    cmd.cmd_type = CMD_RESET_ESTOP;
    cmd.priority = PRIO_INTERACT;
    EXPECT_TRUE(!fsm.apply_command(cmd).accepted);
    EXPECT_EQ(fsm.state(), STATE_ESTOP);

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

    EXPECT_TRUE(!fsm.apply_command(c1).accepted);
    c1.cmd_id = 4;
    EXPECT_TRUE(!fsm.apply_command(c1).accepted);

    fsm.reset_sender_seq("sim-02");
    c1.cmd_id = 1;
    EXPECT_TRUE(fsm.apply_command(c1).accepted);
}

static void test_four_timestamp_math() {
    FourTimestampResult r1 = compute_four_timestamp_sync(
        1000000LL, 5000500LL, 5000600LL, 1001100LL);
    EXPECT_TRUE(r1.valid);
    EXPECT_EQ(r1.rtt_us, 1000LL);
    EXPECT_EQ(r1.offset_us, -4000000LL);

    FourTimestampResult r2 = compute_four_timestamp_sync(
        20000000LL, 10000300LL, 10000350LL, 20000650LL);
    EXPECT_TRUE(r2.valid);
    EXPECT_EQ(r2.rtt_us, 600LL);
    EXPECT_EQ(r2.offset_us, 10000000LL);

    FourTimestampResult r_bad1 = compute_four_timestamp_sync(
        1000LL, 2000LL, 2500LL, 1200LL);
    EXPECT_TRUE(!r_bad1.valid);

    FourTimestampResult r_bad2 = compute_four_timestamp_sync(
        1000000LL, 1000000LL, 1000000LL, 2000000LL);
    EXPECT_TRUE(!r_bad2.valid);
}

static void test_min_rtt_sliding_window() {
    MinRttFilter filter(4, 500000LL);
    EXPECT_TRUE(!filter.has_estimate());

    EXPECT_TRUE(filter.add_sample(800LL, -4000000LL, 1000LL));
    EXPECT_TRUE(filter.add_sample(600LL, -4000010LL, 2000LL));
    EXPECT_TRUE(filter.add_sample(20600LL, -3990000LL, 3000LL));
    EXPECT_EQ(filter.min_rtt_us(), 600LL);
    EXPECT_EQ(filter.best_offset_us(), -4000010LL);
    EXPECT_EQ(filter.theoretical_err_bound_us(), 300LL);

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
    trig.arm(42, 3000000LL, -4000000LL);
    EXPECT_TRUE(trig.is_armed());
    EXPECT_EQ(trig.target_local_us(), 7000000LL);

    trig.update_offset(-4000100LL);
    EXPECT_EQ(trig.target_local_us(), 7000100LL);

    int64_t err_us = -1;
    EXPECT_TRUE(!trig.poll_fire(7000099LL, &err_us));
    EXPECT_TRUE(trig.is_armed());

    EXPECT_TRUE(trig.poll_fire(7000250LL, &err_us));
    EXPECT_TRUE(!trig.is_armed());
    EXPECT_EQ(err_us, 150LL);
}

static void test_timeline_parse_default_json() {
    TimelineScript script;
    std::string err;
    std::string json = default_choreography_json();
    // 必须小于 SwarmCmd.payload 的 2048 字节上限以便 DDS 热下发
    EXPECT_TRUE(json.size() < 2048U);
    EXPECT_TRUE(parse_choreography_json(json, &script, &err));
    EXPECT_EQ(script.duration_ms, 6000LL);
    EXPECT_EQ(script.events.size(), 16U);
    EXPECT_EQ(script.events[0].track, TRACK_EXPR);
    EXPECT_EQ(script.events[0].expr, EXPR_DANCE);
    EXPECT_EQ(script.events[1].track, TRACK_BEAT);
    EXPECT_EQ(script.events[2].track, TRACK_JOINT);
    EXPECT_EQ(script.events[7].angle_deg, -35);
}

static void test_timeline_parse_sorts_and_ignores_extra_fields() {
    const std::string json =
        "{"
        "\"name\":\"unsorted_test\","
        "\"duration_ms\":2000,"
        "\"author\":\"test\","
        "\"events\":["
        "{\"at_ms\":500,\"track\":\"joint\",\"pose\":\"WAVE\",\"angle\":-45,\"extra\":123},"
        "{\"at_ms\":0,\"track\":\"expr\",\"expr\":\"HAPPY\"},"
        "{\"at_ms\":0,\"track\":\"beat\",\"led\":true,\"beep\":false,\"hold_ms\":100}"
        "]"
        "}";
    TimelineScript script;
    std::string err;
    EXPECT_TRUE(parse_choreography_json(json, &script, &err));
    EXPECT_EQ(script.events.size(), 3U);
    EXPECT_EQ(script.events[0].at_ms, 0LL);
    EXPECT_EQ(script.events[0].track, TRACK_EXPR);
    EXPECT_EQ(script.events[1].at_ms, 0LL);
    EXPECT_EQ(script.events[1].track, TRACK_BEAT);
    EXPECT_EQ(script.events[2].at_ms, 500LL);
    EXPECT_EQ(script.events[2].angle_deg, -45);
}

static void test_timeline_rejects_malformed_json() {
    TimelineScript script;
    std::string err;
    EXPECT_TRUE(!parse_choreography_json("", &script, &err));
    EXPECT_TRUE(!parse_choreography_json("{}", &script, &err));
    EXPECT_TRUE(!parse_choreography_json("{\"events\":[]}", &script, &err));
    EXPECT_TRUE(!parse_choreography_json(
        "{\"events\":[{\"at_ms\":-5,\"track\":\"expr\",\"expr\":\"HAPPY\"}]}",
        &script, &err));
    EXPECT_TRUE(!parse_choreography_json(
        "{\"events\":[{\"at_ms\":0,\"track\":\"unknown_track\"}]}",
        &script, &err));
    EXPECT_TRUE(!parse_choreography_json(
        "{\"events\":[{\"at_ms\":0,\"track\":\"expr\",\"expr\":\"BAD_EXPR\"}]}",
        &script, &err));
}

static void test_timeline_three_track_dispatch_and_beat_auto_off() {
    TimelineScheduler sched;
    std::string err;
    const std::string json =
        "{"
        "\"name\":\"mini_show\","
        "\"duration_ms\":1000,"
        "\"events\":["
        "{\"at_ms\":0,\"track\":\"expr\",\"expr\":\"DANCE\"},"
        "{\"at_ms\":0,\"track\":\"beat\",\"led\":1,\"beep\":1,\"hold_ms\":100},"
        "{\"at_ms\":500,\"track\":\"joint\",\"pose\":\"SALUTE\",\"angle\":90}"
        "]"
        "}";
    EXPECT_TRUE(sched.load_json(json, &err));

    const int64_t t0 = 10000000LL;
    EXPECT_TRUE(sched.start(t0));
    EXPECT_EQ(sched.next_deadline_us(), t0);

    // t0 + 200us：第 0ms 的 expr 和 beat 一起触发，误差精确报告 +200us
    TimelineTickResult r0 = sched.poll(t0 + 200LL);
    EXPECT_EQ(r0.fired_events.size(), 2U);
    EXPECT_EQ(r0.fired_events[0].dispatch_err_us, 200LL);
    EXPECT_TRUE(sched.beat_active());
    EXPECT_TRUE(!r0.beat_auto_off);
    // 下一个截止点应为 100ms 的声光自动关断（早于 500ms 的关节事件）
    EXPECT_EQ(sched.next_deadline_us(), t0 + 100000LL);

    // t0 + 100ms：声光脉冲自动关断，下一截止点推进到 500ms
    TimelineTickResult r1 = sched.poll(t0 + 100000LL);
    EXPECT_EQ(r1.fired_events.size(), 0U);
    EXPECT_TRUE(r1.beat_auto_off);
    EXPECT_TRUE(!sched.beat_active());
    EXPECT_EQ(sched.next_deadline_us(), t0 + 500000LL);

    // t0 + 500.5ms：关节事件触发（锚定 t0，无累计漂移）
    TimelineTickResult r2 = sched.poll(t0 + 500500LL);
    EXPECT_EQ(r2.fired_events.size(), 1U);
    EXPECT_EQ(r2.fired_events[0].ev.track, TRACK_JOINT);
    EXPECT_EQ(r2.fired_events[0].dispatch_err_us, 500LL);
    EXPECT_TRUE(!r2.finished);

    // t0 + 1000ms：演出自然结束
    TimelineTickResult r3 = sched.poll(t0 + 1000000LL);
    EXPECT_TRUE(r3.finished);
    EXPECT_TRUE(!sched.is_running());
}

static void test_timeline_abort_on_estop() {
    TimelineScheduler sched;
    std::string err;
    EXPECT_TRUE(sched.load_json(default_choreography_json(), &err));
    EXPECT_TRUE(sched.start(5000000LL));
    TimelineTickResult r0 = sched.poll(5000000LL);
    EXPECT_EQ(r0.fired_events.size(), 3U);

    // 模拟中途 ESTOP 抢占
    sched.abort();
    EXPECT_TRUE(!sched.is_running());
    EXPECT_EQ(sched.next_deadline_us(), -1LL);

    TimelineTickResult r1 = sched.poll(9000000LL);
    EXPECT_EQ(r1.fired_events.size(), 0U);
    EXPECT_TRUE(!r1.finished);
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
    RUN_TEST(test_timeline_parse_default_json);
    RUN_TEST(test_timeline_parse_sorts_and_ignores_extra_fields);
    RUN_TEST(test_timeline_rejects_malformed_json);
    RUN_TEST(test_timeline_three_track_dispatch_and_beat_auto_off);
    RUN_TEST(test_timeline_abort_on_estop);

    std::printf("\n=== Summary: %d run, %d failed ===\n", g_tests_run, g_tests_failed);
    return (g_tests_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}