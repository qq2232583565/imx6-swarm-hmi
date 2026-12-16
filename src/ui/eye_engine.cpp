#include "ui/eye_engine.h"
#include "common/clock_util.h"
#include "core/swarm_fsm.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <unistd.h>

#ifdef SWARM_HAS_LVGL
#include "lvgl.h"
#include "ui/fb_evdev_hal.h"
#include "ui/lv_tick_custom.h"

extern "C" uint32_t swarm_lv_tick_get(void) {
    return static_cast<uint32_t>(swarm_app::monotonic_ms());
}
#endif

namespace swarm_app {

#ifdef SWARM_HAS_LVGL
namespace {

struct EyeWidgets {
    lv_obj_t* eye_l;
    lv_obj_t* eye_r;
    lv_obj_t* pupil_l;
    lv_obj_t* pupil_r;
    lv_obj_t* cheek_l;
    lv_obj_t* cheek_r;
    lv_obj_t* x_l;
    lv_obj_t* x_r;

    lv_obj_t* banner;
    lv_obj_t* lbl_banner;

    lv_obj_t* lbl_title;
    lv_obj_t* lbl_metrics;
    lv_obj_t* lbl_pose;
    lv_obj_t* lbl_sensor;

    std::atomic<int>* action_slot;
};

void on_estop_btn(lv_event_t* e) {
    EyeWidgets* w = static_cast<EyeWidgets*>(lv_event_get_user_data(e));
    if (w && w->action_slot) {
        w->action_slot->store(UI_ACT_ESTOP);
    }
}

void on_reset_btn(lv_event_t* e) {
    EyeWidgets* w = static_cast<EyeWidgets*>(lv_event_get_user_data(e));
    if (w && w->action_slot) {
        w->action_slot->store(UI_ACT_RESET);
    }
}

void on_exit_btn(lv_event_t* e) {
    EyeWidgets* w = static_cast<EyeWidgets*>(lv_event_get_user_data(e));
    if (w && w->action_slot) {
        w->action_slot->store(UI_ACT_EXIT);
    }
}

lv_obj_t* make_btn(lv_obj_t* parent, int x, int y, int w, int h,
                   const char* text, uint32_t hex_color,
                   lv_event_cb_t cb, void* ud) {
    lv_obj_t* btn = lv_btn_create(parent);
    lv_obj_set_pos(btn, x, y);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_style_bg_color(btn, lv_color_hex(hex_color), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(btn, 10, 0);
    lv_obj_set_style_border_width(btn, 0, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, ud);

    lv_obj_t* lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_color(lbl, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_16, 0);
    lv_obj_center(lbl);
    return btn;
}

lv_obj_t* make_eye_box(lv_obj_t* parent, int cx, int cy, int w, int h) {
    lv_obj_t* obj = lv_obj_create(parent);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(obj, cx - w / 2, cy - h / 2);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_bg_color(obj, lv_color_hex(0x00E5FF), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(obj, 44, 0);
    lv_obj_set_style_border_width(obj, 0, 0);
    lv_obj_set_style_shadow_width(obj, 0, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    return obj;
}

lv_obj_t* make_pupil(lv_obj_t* parent) {
    lv_obj_t* p = lv_obj_create(parent);
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(p, 42, 42);
    lv_obj_set_style_bg_color(p, lv_color_hex(0xE0F2FE), 0);
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(p, 21, 0);
    lv_obj_set_style_border_width(p, 0, 0);
    lv_obj_set_style_shadow_width(p, 0, 0);
    return p;
}

lv_obj_t* make_cheek_mask(lv_obj_t* parent) {
    lv_obj_t* c = lv_obj_create(parent);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(c, 224, 130);
    lv_obj_set_style_bg_color(c, lv_color_hex(0x070B14), 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(c, 90, 0);
    lv_obj_set_style_border_width(c, 0, 0);
    lv_obj_set_style_shadow_width(c, 0, 0);
    lv_obj_add_flag(c, LV_OBJ_FLAG_HIDDEN);
    return c;
}

void build_eye_screen(EyeWidgets& w) {
    lv_obj_t* scr = lv_scr_act();
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x070B14), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    // 1. 顶部状态栏 (0..46)
    lv_obj_t* top_bar = lv_obj_create(scr);
    lv_obj_clear_flag(top_bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(top_bar, 0, 0);
    lv_obj_set_size(top_bar, 800, 46);
    lv_obj_set_style_bg_color(top_bar, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_bg_opa(top_bar, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(top_bar, 0, 0);
    lv_obj_set_style_border_width(top_bar, 0, 0);
    lv_obj_set_style_pad_all(top_bar, 0, 0);

    w.lbl_title = lv_label_create(top_bar);
    lv_obj_set_pos(w.lbl_title, 14, 11);
    lv_obj_set_style_text_color(w.lbl_title, lv_color_hex(0x38BDF8), 0);
    lv_obj_set_style_text_font(w.lbl_title, &lv_font_montserrat_20, 0);
    lv_label_set_text(w.lbl_title, "board-01 | IDLE");

    w.lbl_metrics = lv_label_create(top_bar);
    lv_obj_set_pos(w.lbl_metrics, 420, 14);
    lv_obj_set_style_text_color(w.lbl_metrics, lv_color_hex(0xCBD5E1), 0);
    lv_obj_set_style_text_font(w.lbl_metrics, &lv_font_montserrat_16, 0);
    lv_label_set_text(w.lbl_metrics, "RTT: --ms  FPS: --.-");

    make_btn(top_bar, 712, 7, 76, 32, "EXIT", 0x334155, on_exit_btn, &w);

    // 2. 中央机器人大眼区 (48..410)
    w.eye_l = make_eye_box(scr, 245, 215, 200, 170);
    w.eye_r = make_eye_box(scr, 555, 215, 200, 170);

    w.pupil_l = make_pupil(scr);
    w.pupil_r = make_pupil(scr);

    w.cheek_l = make_cheek_mask(scr);
    w.cheek_r = make_cheek_mask(scr);

    w.x_l = lv_label_create(scr);
    lv_label_set_text(w.x_l, "X");
    lv_obj_set_style_text_color(w.x_l, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(w.x_l, &lv_font_montserrat_48, 0);
    lv_obj_add_flag(w.x_l, LV_OBJ_FLAG_HIDDEN);

    w.x_r = lv_label_create(scr);
    lv_label_set_text(w.x_r, "X");
    lv_obj_set_style_text_color(w.x_r, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(w.x_r, &lv_font_montserrat_48, 0);
    lv_obj_add_flag(w.x_r, LV_OBJ_FLAG_HIDDEN);

    // 居中状态横幅（演出提示 / ESTOP 红色锁定警示）
    w.banner = lv_obj_create(scr);
    lv_obj_clear_flag(w.banner, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(w.banner, 80, 348);
    lv_obj_set_size(w.banner, 640, 42);
    lv_obj_set_style_bg_color(w.banner, lv_color_hex(0x1E293B), 0);
    lv_obj_set_style_bg_opa(w.banner, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(w.banner, 12, 0);
    lv_obj_set_style_border_width(w.banner, 0, 0);
    lv_obj_set_style_shadow_width(w.banner, 0, 0);

    w.lbl_banner = lv_label_create(w.banner);
    lv_obj_set_style_text_color(w.lbl_banner, lv_color_hex(0xE2E8F0), 0);
    lv_obj_set_style_text_font(w.lbl_banner, &lv_font_montserrat_20, 0);
    lv_label_set_text(w.lbl_banner, "SWARM READY - WAITING FOR CHOREOGRAPHY");
    lv_obj_center(w.lbl_banner);

    // 3. 底部遥测与触控急停栏 (412..480)
    lv_obj_t* bot_bar = lv_obj_create(scr);
    lv_obj_clear_flag(bot_bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(bot_bar, 0, 412);
    lv_obj_set_size(bot_bar, 800, 68);
    lv_obj_set_style_bg_color(bot_bar, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_bg_opa(bot_bar, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(bot_bar, 0, 0);
    lv_obj_set_style_border_width(bot_bar, 0, 0);
    lv_obj_set_style_pad_all(bot_bar, 0, 0);

    w.lbl_pose = lv_label_create(bot_bar);
    lv_obj_set_pos(w.lbl_pose, 14, 10);
    lv_obj_set_style_text_color(w.lbl_pose, lv_color_hex(0x93C5FD), 0);
    lv_obj_set_style_text_font(w.lbl_pose, &lv_font_montserrat_16, 0);
    lv_label_set_text(w.lbl_pose, "POSE: STAND_IDLE (+0deg)");

    w.lbl_sensor = lv_label_create(bot_bar);
    lv_obj_set_pos(w.lbl_sensor, 14, 36);
    lv_obj_set_style_text_color(w.lbl_sensor, lv_color_hex(0x94A3B8), 0);
    lv_obj_set_style_text_font(w.lbl_sensor, &lv_font_montserrat_14, 0);
    lv_label_set_text(w.lbl_sensor, "ALS: 0   PS: 0   IMU dG: 0.00g   PEERS: 0");

    make_btn(bot_bar, 556, 11, 112, 46, "ESTOP", 0xDC2626, on_estop_btn, &w);
    make_btn(bot_bar, 678, 11, 108, 46, "RESET", 0x059669, on_reset_btn, &w);
}

void update_eye_frame(EyeWidgets& w,
                      const UiSnapshot& snap,
                      double t_sec,
                      float beat_pulse,
                      float fps,
                      bool update_text) {
    int eye_w = 200;
    int eye_h = 170;
    int radius = 44;
    int cx_l = 245;
    int cx_r = 555;
    int cy = 212;
    int gaze_x = 0;
    int gaze_y = 0;
    uint32_t eye_color = 0x00E5FF;
    bool show_pupil = true;
    bool show_cheek = false;
    bool show_x = false;

    const int32_t expr = (snap.state == STATE_ESTOP) ? EXPR_ESTOP : snap.expression;

    if (expr == EXPR_IDLE) {
        // 待机呼吸起伏 + 每 3.6s 自动眨眼 + 瞳孔缓慢左右环视
        const double breath = std::sin(t_sec * 2.4);
        eye_h = 166 + static_cast<int>(breath * 10.0);
        eye_w = 200 - static_cast<int>(breath * 4.0);
        const double blink_mod = std::fmod(t_sec, 3.6);
        if (blink_mod > 3.42) {
            eye_h = 18;
            radius = 9;
            show_pupil = false;
        }
        gaze_x = static_cast<int>(std::sin(t_sec * 0.9) * 34.0);
        gaze_y = static_cast<int>(std::cos(t_sec * 0.7) * 14.0);
        eye_color = 0x00E5FF;
    } else if (expr == EXPR_BLINK) {
        // READY 蓄力状态：快速双眨眼准备起演
        const double pulse = std::sin(t_sec * 9.0);
        eye_h = 95 + static_cast<int>(pulse * 45.0);
        if (eye_h < 22) {
            eye_h = 22;
            show_pupil = false;
        }
        eye_w = 212;
        radius = 30;
        eye_color = 0x22D3EE;
    } else if (expr == EXPR_HAPPY) {
        // 开心笑眼：祖母绿弯弯月牙 ^ ^ + 轻快上下弹跳
        const double bounce = std::fabs(std::sin(t_sec * 5.2));
        eye_w = 212;
        eye_h = 162;
        cy = 224 - static_cast<int>(bounce * 22.0);
        radius = 80;
        eye_color = 0x34D399;
        show_pupil = false;
        show_cheek = true;
    } else if (expr == EXPR_DANCE) {
        // 演出律动：左右摇摆 + 随节拍 beat_pulse 瞬间放大并高亮闪变
        const double sway = std::sin(t_sec * 5.8);
        const int boost = static_cast<int>(beat_pulse * 28.0f);
        cx_l = 245 + static_cast<int>(sway * 26.0);
        cx_r = 555 + static_cast<int>(sway * 26.0);
        cy = 212 - static_cast<int>(std::fabs(sway) * 16.0);
        eye_w = 198 + boost;
        eye_h = 166 + boost;
        radius = 48;
        gaze_x = static_cast<int>(sway * 38.0);
        gaze_y = static_cast<int>(std::sin(t_sec * 11.6) * 14.0);
        eye_color = (beat_pulse > 0.35f) ? 0xE879F9 : 0x38BDF8;
    } else if (expr == EXPR_ALERT) {
        // 告警锐利琥珀眼
        const bool flash = (static_cast<int>(t_sec * 6.0) % 2) == 0;
        eye_w = 216;
        eye_h = 84;
        radius = 18;
        eye_color = flash ? 0xF59E0B : 0xB45309;
        gaze_x = static_cast<int>(std::sin(t_sec * 8.0) * 28.0);
    } else {
        // ESTOP 全群急停锁死：醒目红眼 + 粗大白色 X 闪烁
        const bool flash = (static_cast<int>(t_sec * 5.0) % 2) == 0;
        eye_w = 210;
        eye_h = 166;
        radius = 30;
        eye_color = flash ? 0xEF4444 : 0x991B1B;
        show_pupil = false;
        show_x = true;
    }

    lv_obj_set_pos(w.eye_l, cx_l - eye_w / 2, cy - eye_h / 2);
    lv_obj_set_size(w.eye_l, eye_w, eye_h);
    lv_obj_set_style_radius(w.eye_l, radius, 0);
    lv_obj_set_style_bg_color(w.eye_l, lv_color_hex(eye_color), 0);

    lv_obj_set_pos(w.eye_r, cx_r - eye_w / 2, cy - eye_h / 2);
    lv_obj_set_size(w.eye_r, eye_w, eye_h);
    lv_obj_set_style_radius(w.eye_r, radius, 0);
    lv_obj_set_style_bg_color(w.eye_r, lv_color_hex(eye_color), 0);

    if (show_pupil) {
        lv_obj_clear_flag(w.pupil_l, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(w.pupil_r, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_pos(w.pupil_l, cx_l + gaze_x - 21, cy + gaze_y - 21);
        lv_obj_set_pos(w.pupil_r, cx_r + gaze_x - 21, cy + gaze_y - 21);
    } else {
        lv_obj_add_flag(w.pupil_l, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(w.pupil_r, LV_OBJ_FLAG_HIDDEN);
    }

    if (show_cheek) {
        lv_obj_clear_flag(w.cheek_l, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(w.cheek_r, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_pos(w.cheek_l, cx_l - 112, cy - 8);
        lv_obj_set_pos(w.cheek_r, cx_r - 112, cy - 8);
    } else {
        lv_obj_add_flag(w.cheek_l, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(w.cheek_r, LV_OBJ_FLAG_HIDDEN);
    }

    if (show_x) {
        lv_obj_clear_flag(w.x_l, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(w.x_r, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_pos(w.x_l, cx_l - 18, cy - 26);
        lv_obj_set_pos(w.x_r, cx_r - 18, cy - 26);
    } else {
        lv_obj_add_flag(w.x_l, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(w.x_r, LV_OBJ_FLAG_HIDDEN);
    }

    // 文字遥测 5Hz 更新，节省字形重绘开销以维持高 FPS
    if (update_text) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "%s | %s | EXPR:%s",
                      snap.node_id.c_str(), state_name(snap.state), expr_name(expr));
        lv_label_set_text(w.lbl_title, buf);

        std::snprintf(buf, sizeof(buf), "RTT:%.2fms  ERR:%+.2fms  FPS:%.1f",
                      snap.min_rtt_ms, snap.sched_err_ms, fps);
        lv_label_set_text(w.lbl_metrics, buf);

        std::snprintf(buf, sizeof(buf), "POSE: %s (%+ddeg)  |  SCRIPT: %s",
                      snap.joint_pose.c_str(), snap.joint_angle,
                      snap.script_name.c_str());
        lv_label_set_text(w.lbl_pose, buf);

        std::snprintf(buf, sizeof(buf), "ALS:%u   PS:%u   IMU dG:%.2fg   PEERS:%d",
                      snap.als, snap.ps, snap.imu_g_delta, snap.peers_online);
        lv_label_set_text(w.lbl_sensor, buf);

        if (snap.state == STATE_ESTOP) {
            lv_obj_set_style_bg_color(w.banner, lv_color_hex(0xDC2626), 0);
            std::snprintf(buf, sizeof(buf), "ESTOP LOCKED: %s",
                          snap.estop_reason.empty() ? "SAFETY HALT" : snap.estop_reason.c_str());
            lv_label_set_text(w.lbl_banner, buf);
        } else if (snap.state == STATE_PERFORMING) {
            lv_obj_set_style_bg_color(w.banner, lv_color_hex(0x0369A1), 0);
            std::snprintf(buf, sizeof(buf), "PERFORMING: %s (%s %+ddeg)",
                          snap.script_name.c_str(), snap.joint_pose.c_str(), snap.joint_angle);
            lv_label_set_text(w.lbl_banner, buf);
        } else if (snap.state == STATE_READY) {
            lv_obj_set_style_bg_color(w.banner, lv_color_hex(0x0F766E), 0);
            lv_label_set_text(w.lbl_banner, "ARMED & SYNCED - COUNTDOWN TO START");
        } else if (expr == EXPR_HAPPY) {
            lv_obj_set_style_bg_color(w.banner, lv_color_hex(0x065F46), 0);
            lv_label_set_text(w.lbl_banner, "HELLO HUMAN! (AP3216C PROXIMITY INTERACT)");
        } else {
            lv_obj_set_style_bg_color(w.banner, lv_color_hex(0x1E293B), 0);
            lv_label_set_text(w.lbl_banner, "SWARM ONLINE - STANDBY");
        }
    }
}

}  // namespace
#endif  // SWARM_HAS_LVGL

EyeEngine::EyeEngine()
    : running_(false),
      pending_action_(UI_ACT_NONE),
      real_fps_(0.0f) {}

EyeEngine::~EyeEngine() {
    stop();
}

bool EyeEngine::start() {
#ifdef SWARM_HAS_LVGL
    if (running_.load()) {
        return true;
    }
    running_.store(true);
    worker_ = std::thread(&EyeEngine::render_loop, this);
    return true;
#else
    return false;
#endif
}

void EyeEngine::stop() {
    if (!running_.exchange(false)) {
        return;
    }
    if (worker_.joinable()) {
        worker_.join();
    }
    real_fps_.store(0.0f);
}

void EyeEngine::update_snapshot(const UiSnapshot& snap) {
    std::lock_guard<std::mutex> lock(snap_mutex_);
    snapshot_ = snap;
}

UiAction EyeEngine::poll_action() {
    return static_cast<UiAction>(pending_action_.exchange(UI_ACT_NONE));
}

void EyeEngine::render_loop() {
#ifdef SWARM_HAS_LVGL
    lv_init();
    FbEvdevHal fb;
    if (!fb.init()) {
        std::fprintf(stderr, "[EYE-UI] WARN: /dev/fb0 unavailable, running headless\n");
        running_.store(false);
        return;
    }

    EyeWidgets widgets;
    std::memset(&widgets, 0, sizeof(widgets));
    widgets.action_slot = &pending_action_;
    build_eye_screen(widgets);

    const int64_t t_start_us = monotonic_us();
    int64_t last_fps_us = t_start_us;
    int64_t last_text_us = 0;
    uint32_t last_beat_seq = 0;
    float beat_pulse = 0.0f;

    while (running_.load()) {
        const int64_t now_us = monotonic_us();
        UiSnapshot snap;
        {
            std::lock_guard<std::mutex> lock(snap_mutex_);
            snap = snapshot_;
        }

        if (snap.beat_flash_seq != last_beat_seq) {
            last_beat_seq = snap.beat_flash_seq;
            beat_pulse = 1.0f;
        } else if (beat_pulse > 0.0f) {
            beat_pulse -= 0.14f;
            if (beat_pulse < 0.0f) {
                beat_pulse = 0.0f;
            }
        }

        // 每 1000ms 用 FbEvdevHal 真实显存刷新次数计算实测 FPS
        if (now_us - last_fps_us >= 1000000LL) {
            const uint32_t frames = fb.consume_frame_count();
            const double dt_s = static_cast<double>(now_us - last_fps_us) / 1000000.0;
            if (dt_s > 0.0) {
                real_fps_.store(static_cast<float>(frames / dt_s));
            }
            last_fps_us = now_us;
        }

        const bool update_text = (now_us - last_text_us >= 200000LL);
        if (update_text) {
            last_text_us = now_us;
        }

        const double t_sec = static_cast<double>(now_us - t_start_us) / 1000000.0;
        update_eye_frame(widgets, snap, t_sec, beat_pulse, real_fps_.load(), update_text);

        lv_timer_handler();
        usleep(14000);
    }

    fb.shutdown();
#endif
}

}  // namespace swarm_app