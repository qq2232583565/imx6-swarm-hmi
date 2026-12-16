#include "core/timeline.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace swarm_app {

namespace {

bool parse_expr_token(const std::string& s, int32_t* out_expr) {
    if (s == "IDLE"  || s == "0") { *out_expr = EXPR_IDLE;  return true; }
    if (s == "BLINK" || s == "1") { *out_expr = EXPR_BLINK; return true; }
    if (s == "HAPPY" || s == "2") { *out_expr = EXPR_HAPPY; return true; }
    if (s == "DANCE" || s == "3") { *out_expr = EXPR_DANCE; return true; }
    if (s == "ALERT" || s == "4") { *out_expr = EXPR_ALERT; return true; }
    if (s == "ESTOP" || s == "5") { *out_expr = EXPR_ESTOP; return true; }
    return false;
}

bool compare_event_at_ms(const TimelineEvent& a, const TimelineEvent& b) {
    return a.at_ms < b.at_ms;
}

// 轻量严格 JSON 递归下降解析器（仅面向编排剧本对象结构，零动态 AST 分配）
class JsonCursor {
public:
    explicit JsonCursor(const std::string& src) : src_(src), pos_(0) {}

    void skip_ws() {
        while (pos_ < src_.size() &&
               std::isspace(static_cast<unsigned char>(src_[pos_]))) {
            ++pos_;
        }
    }

    bool eof() {
        skip_ws();
        return pos_ >= src_.size();
    }

    char peek() {
        skip_ws();
        return (pos_ < src_.size()) ? src_[pos_] : '\0';
    }

    bool consume(char ch) {
        skip_ws();
        if (pos_ < src_.size() && src_[pos_] == ch) {
            ++pos_;
            return true;
        }
        return false;
    }

    bool parse_string(std::string* out) {
        if (!consume('"')) {
            return false;
        }
        std::string res;
        while (pos_ < src_.size()) {
            char c = src_[pos_++];
            if (c == '"') {
                if (out != NULL) {
                    *out = res;
                }
                return true;
            }
            if (c == '\\') {
                if (pos_ >= src_.size()) {
                    return false;
                }
                char esc = src_[pos_++];
                switch (esc) {
                    case '"':  res.push_back('"');  break;
                    case '\\': res.push_back('\\'); break;
                    case '/':  res.push_back('/');  break;
                    case 'n':  res.push_back('\n'); break;
                    case 'r':  res.push_back('\r'); break;
                    case 't':  res.push_back('\t'); break;
                    default:   res.push_back(esc);  break;
                }
            } else {
                res.push_back(c);
            }
        }
        return false;
    }

    bool parse_int64(int64_t* out) {
        skip_ws();
        if (pos_ >= src_.size()) {
            return false;
        }
        const char* start = src_.c_str() + pos_;
        char* endptr = NULL;
        errno = 0;
        long long val = std::strtoll(start, &endptr, 10);
        if (errno != 0 || endptr == start) {
            return false;
        }
        pos_ += static_cast<size_t>(endptr - start);
        if (out != NULL) {
            *out = static_cast<int64_t>(val);
        }
        return true;
    }

    bool parse_bool_or_int(bool* out) {
        skip_ws();
        if (src_.compare(pos_, 4, "true") == 0) {
            pos_ += 4;
            if (out != NULL) *out = true;
            return true;
        }
        if (src_.compare(pos_, 5, "false") == 0) {
            pos_ += 5;
            if (out != NULL) *out = false;
            return true;
        }
        int64_t v = 0;
        if (parse_int64(&v)) {
            if (out != NULL) *out = (v != 0);
            return true;
        }
        return false;
    }

    // 跳过未知扩展字段，保持剧本向后兼容
    bool skip_value(int depth = 0) {
        if (depth > 8) {
            return false;
        }
        char c = peek();
        if (c == '"') {
            return parse_string(NULL);
        }
        if (c == '{') {
            consume('{');
            if (consume('}')) return true;
            while (true) {
                if (!parse_string(NULL) || !consume(':') || !skip_value(depth + 1)) {
                    return false;
                }
                if (consume('}')) return true;
                if (!consume(',')) return false;
            }
        }
        if (c == '[') {
            consume('[');
            if (consume(']')) return true;
            while (true) {
                if (!skip_value(depth + 1)) return false;
                if (consume(']')) return true;
                if (!consume(',')) return false;
            }
        }
        if (src_.compare(pos_, 4, "true") == 0)  { pos_ += 4; return true; }
        if (src_.compare(pos_, 5, "false") == 0) { pos_ += 5; return true; }
        if (src_.compare(pos_, 4, "null") == 0)  { pos_ += 4; return true; }

        // 数字（含整数或小数）
        const char* start = src_.c_str() + pos_;
        char* endptr = NULL;
        errno = 0;
        (void)std::strtod(start, &endptr);
        if (errno != 0 || endptr == start) {
            return false;
        }
        pos_ += static_cast<size_t>(endptr - start);
        return true;
    }

private:
    const std::string& src_;
    size_t pos_;
};

bool parse_event_obj(JsonCursor& cur, TimelineEvent* out_ev, std::string* err) {
    if (!cur.consume('{')) {
        *err = "event must be JSON object";
        return false;
    }

    bool has_at = false;
    bool has_track = false;
    bool has_expr = false;
    std::string track_str;
    std::string expr_str;
    TimelineEvent ev;

    if (cur.consume('}')) {
        *err = "empty event object";
        return false;
    }

    while (true) {
        std::string key;
        if (!cur.parse_string(&key) || !cur.consume(':')) {
            *err = "malformed key/colon in event";
            return false;
        }

        if (key == "at_ms") {
            if (!cur.parse_int64(&ev.at_ms) || ev.at_ms < 0) {
                *err = "invalid at_ms (must be >= 0)";
                return false;
            }
            has_at = true;
        } else if (key == "track") {
            if (!cur.parse_string(&track_str)) {
                *err = "track must be string";
                return false;
            }
            has_track = true;
        } else if (key == "expr") {
            if (cur.peek() == '"') {
                if (!cur.parse_string(&expr_str)) {
                    *err = "invalid expr string";
                    return false;
                }
            } else {
                int64_t code = -1;
                if (!cur.parse_int64(&code)) {
                    *err = "invalid expr integer";
                    return false;
                }
                std::ostringstream oss;
                oss << code;
                expr_str = oss.str();
            }
            has_expr = true;
        } else if (key == "led") {
            if (!cur.parse_bool_or_int(&ev.led)) {
                *err = "invalid led value";
                return false;
            }
        } else if (key == "beep") {
            if (!cur.parse_bool_or_int(&ev.beep)) {
                *err = "invalid beep value";
                return false;
            }
        } else if (key == "hold_ms") {
            int64_t h = 0;
            if (!cur.parse_int64(&h) || h < 0 || h > 5000) {
                *err = "invalid hold_ms (must be 0..5000)";
                return false;
            }
            ev.hold_ms = static_cast<int32_t>(h);
        } else if (key == "pose") {
            if (!cur.parse_string(&ev.pose)) {
                *err = "pose must be string";
                return false;
            }
        } else if (key == "angle") {
            int64_t deg = 0;
            if (!cur.parse_int64(&deg) || deg < -360 || deg > 360) {
                *err = "invalid angle (must be -360..360)";
                return false;
            }
            ev.angle_deg = static_cast<int32_t>(deg);
        } else {
            if (!cur.skip_value()) {
                *err = "failed to skip unknown event field: " + key;
                return false;
            }
        }

        if (cur.consume('}')) {
            break;
        }
        if (!cur.consume(',')) {
            *err = "expected ',' or '}' in event object";
            return false;
        }
    }

    if (!has_at || !has_track) {
        *err = "event missing required 'at_ms' or 'track'";
        return false;
    }

    if (track_str == "expr") {
        ev.track = TRACK_EXPR;
        if (!has_expr || !parse_expr_token(expr_str, &ev.expr)) {
            *err = "expr track missing/invalid 'expr' field";
            return false;
        }
    } else if (track_str == "beat") {
        ev.track = TRACK_BEAT;
    } else if (track_str == "joint") {
        ev.track = TRACK_JOINT;
        if (ev.pose.empty()) {
            ev.pose = "POSE";
        }
    } else {
        *err = "unknown track type: " + track_str;
        return false;
    }

    *out_ev = ev;
    return true;
}

}  // namespace

bool parse_choreography_json(const std::string& json_text,
                             TimelineScript* out_script,
                             std::string* out_err) {
    std::string local_err;
    std::string* err = (out_err != NULL) ? out_err : &local_err;

    if (out_script == NULL) {
        *err = "null out_script";
        return false;
    }
    if (json_text.empty()) {
        *err = "empty JSON text";
        return false;
    }

    JsonCursor cur(json_text);
    if (!cur.consume('{')) {
        *err = "root must be JSON object";
        return false;
    }

    TimelineScript script;
    bool has_events = false;
    int64_t max_event_ms = 0;

    if (cur.consume('}')) {
        *err = "empty root JSON object";
        return false;
    }

    while (true) {
        std::string key;
        if (!cur.parse_string(&key) || !cur.consume(':')) {
            *err = "malformed key/colon in root object";
            return false;
        }

        if (key == "name") {
            if (!cur.parse_string(&script.name)) {
                *err = "name must be string";
                return false;
            }
        } else if (key == "duration_ms") {
            if (!cur.parse_int64(&script.duration_ms) || script.duration_ms <= 0) {
                *err = "duration_ms must be > 0";
                return false;
            }
        } else if (key == "events") {
            if (!cur.consume('[')) {
                *err = "events must be JSON array";
                return false;
            }
            has_events = true;
            if (!cur.consume(']')) {
                while (true) {
                    TimelineEvent ev;
                    if (!parse_event_obj(cur, &ev, err)) {
                        return false;
                    }
                    if (ev.at_ms > max_event_ms) {
                        max_event_ms = ev.at_ms;
                    }
                    script.events.push_back(ev);
                    if (cur.consume(']')) {
                        break;
                    }
                    if (!cur.consume(',')) {
                        *err = "expected ',' or ']' in events array";
                        return false;
                    }
                }
            }
        } else {
            if (!cur.skip_value()) {
                *err = "failed to skip unknown root field: " + key;
                return false;
            }
        }

        if (cur.consume('}')) {
            break;
        }
        if (!cur.consume(',')) {
            *err = "expected ',' or '}' in root object";
            return false;
        }
    }

    if (!cur.eof()) {
        *err = "unexpected trailing characters after JSON root";
        return false;
    }
    if (!has_events || script.events.empty()) {
        *err = "script must contain at least one event";
        return false;
    }
    if (script.name.empty()) {
        script.name = "unnamed_script";
    }
    if (script.duration_ms < max_event_ms + 200LL) {
        script.duration_ms = max_event_ms + 500LL;
    }

    // 稳定排序：相同 at_ms 保持原声明顺序（例如先切表情再打节拍再动关节）
    std::stable_sort(script.events.begin(), script.events.end(), compare_event_at_ms);

    *out_script = script;
    err->clear();
    return true;
}

bool load_choreography_file(const std::string& path,
                            TimelineScript* out_script,
                            std::string* out_err) {
    std::ifstream ifs(path.c_str());
    if (!ifs.is_open()) {
        if (out_err != NULL) {
            *out_err = "cannot open file: " + path;
        }
        return false;
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return parse_choreography_json(oss.str(), out_script, out_err);
}

std::string default_choreography_json() {
    return
        "{"
        "\"name\":\"cyber_wave_v1\","
        "\"duration_ms\":6000,"
        "\"events\":["
        "{\"at_ms\":0,\"track\":\"expr\",\"expr\":\"DANCE\"},"
        "{\"at_ms\":0,\"track\":\"beat\",\"led\":1,\"beep\":1,\"hold_ms\":120},"
        "{\"at_ms\":0,\"track\":\"joint\",\"pose\":\"STAND_READY\",\"angle\":0},"
        "{\"at_ms\":1000,\"track\":\"beat\",\"led\":1,\"beep\":0,\"hold_ms\":180},"
        "{\"at_ms\":1000,\"track\":\"joint\",\"pose\":\"WAVE_LEFT\",\"angle\":35},"
        "{\"at_ms\":2000,\"track\":\"expr\",\"expr\":\"HAPPY\"},"
        "{\"at_ms\":2000,\"track\":\"beat\",\"led\":1,\"beep\":1,\"hold_ms\":120},"
        "{\"at_ms\":2000,\"track\":\"joint\",\"pose\":\"WAVE_RIGHT\",\"angle\":-35},"
        "{\"at_ms\":3000,\"track\":\"beat\",\"led\":1,\"beep\":0,\"hold_ms\":180},"
        "{\"at_ms\":3000,\"track\":\"joint\",\"pose\":\"JUMP_CROUCH\",\"angle\":20},"
        "{\"at_ms\":4000,\"track\":\"expr\",\"expr\":\"DANCE\"},"
        "{\"at_ms\":4000,\"track\":\"beat\",\"led\":1,\"beep\":1,\"hold_ms\":140},"
        "{\"at_ms\":4000,\"track\":\"joint\",\"pose\":\"SPIN_SALUTE\",\"angle\":90},"
        "{\"at_ms\":5000,\"track\":\"expr\",\"expr\":\"BLINK\"},"
        "{\"at_ms\":5000,\"track\":\"beat\",\"led\":1,\"beep\":0,\"hold_ms\":180},"
        "{\"at_ms\":5000,\"track\":\"joint\",\"pose\":\"STAND_IDLE\",\"angle\":0}"
        "]"
        "}";
}

TimelineScheduler::TimelineScheduler()
    : has_script_(false),
      running_(false),
      start_local_us_(0),
      next_idx_(0),
      beat_active_(false),
      beat_off_us_(0) {}

bool TimelineScheduler::load_script(const TimelineScript& script) {
    if (script.events.empty() || script.duration_ms <= 0) {
        return false;
    }
    script_ = script;
    has_script_ = true;
    return true;
}

bool TimelineScheduler::load_json(const std::string& json_text, std::string* out_err) {
    TimelineScript parsed;
    if (!parse_choreography_json(json_text, &parsed, out_err)) {
        return false;
    }
    return load_script(parsed);
}

bool TimelineScheduler::start(int64_t start_local_us) {
    if (!has_script_ || start_local_us <= 0) {
        return false;
    }
    start_local_us_ = start_local_us;
    next_idx_ = 0;
    running_ = true;
    beat_active_ = false;
    beat_off_us_ = 0;
    return true;
}

void TimelineScheduler::abort() {
    running_ = false;
    next_idx_ = 0;
    beat_active_ = false;
    beat_off_us_ = 0;
}

TimelineTickResult TimelineScheduler::poll(int64_t now_local_us) {
    TimelineTickResult res;
    if (!running_) {
        return res;
    }

    // 1. 先检查上一拍声光脉冲是否到期关断
    if (beat_active_ && now_local_us >= beat_off_us_) {
        beat_active_ = false;
        beat_off_us_ = 0;
        res.beat_auto_off = true;
    }

    // 2. 派发所有已到达绝对单调时间戳的剧本事件
    while (next_idx_ < script_.events.size()) {
        const TimelineEvent& ev = script_.events[next_idx_];
        const int64_t scheduled_us = start_local_us_ + ev.at_ms * 1000LL;
        if (now_local_us < scheduled_us) {
            break;
        }
        DispatchedEvent disp;
        disp.ev = ev;
        disp.dispatch_err_us = now_local_us - scheduled_us;
        res.fired_events.push_back(disp);

        if (ev.track == TRACK_BEAT) {
            if ((ev.led || ev.beep) && ev.hold_ms > 0) {
                beat_active_ = true;
                beat_off_us_ = scheduled_us + static_cast<int64_t>(ev.hold_ms) * 1000LL;
                // 若本拍重新点亮，覆盖之前的 auto-off
                res.beat_auto_off = false;
            } else {
                beat_active_ = false;
                beat_off_us_ = 0;
            }
        }
        ++next_idx_;
    }

    // 3. 检查整场演出是否达到 duration_ms 自然结束
    const int64_t end_us = start_local_us_ + script_.duration_ms * 1000LL;
    if (next_idx_ >= script_.events.size() && now_local_us >= end_us) {
        if (beat_active_) {
            beat_active_ = false;
            beat_off_us_ = 0;
            res.beat_auto_off = true;
        }
        running_ = false;
        res.finished = true;
    }

    return res;
}

int64_t TimelineScheduler::next_deadline_us() const {
    if (!running_) {
        return -1LL;
    }
    int64_t deadline = start_local_us_ + script_.duration_ms * 1000LL;
    if (next_idx_ < script_.events.size()) {
        const int64_t next_ev_us =
            start_local_us_ + script_.events[next_idx_].at_ms * 1000LL;
        if (next_ev_us < deadline) {
            deadline = next_ev_us;
        }
    }
    if (beat_active_ && beat_off_us_ < deadline) {
        deadline = beat_off_us_;
    }
    return deadline;
}

}  // namespace swarm_app