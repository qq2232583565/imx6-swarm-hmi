#ifndef SWARM_CLOCK_UTIL_H
#define SWARM_CLOCK_UTIL_H

#include <cstdint>
#include <cstdio>
#include <ctime>
#include <string>

namespace swarm_app {

inline int64_t monotonic_us() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000LL +
           static_cast<int64_t>(ts.tv_nsec) / 1000LL;
}

inline int64_t monotonic_ms() {
    return monotonic_us() / 1000LL;
}

inline void sleep_us(int64_t us) {
    if (us <= 0) {
        return;
    }
    struct timespec req;
    req.tv_sec = static_cast<time_t>(us / 1000000LL);
    req.tv_nsec = static_cast<long>((us % 1000000LL) * 1000LL);
    nanosleep(&req, NULL);
}

inline void sleep_until_mono_us(int64_t target_mono_us) {
    if (target_mono_us <= 0) {
        return;
    }
    struct timespec ts;
    ts.tv_sec = static_cast<time_t>(target_mono_us / 1000000LL);
    ts.tv_nsec = static_cast<long>((target_mono_us % 1000000LL) * 1000LL);
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
}

inline std::string wall_time_hms() {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm tm_buf;
    localtime_r(&ts.tv_sec, &tm_buf);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d.%03d",
                  tm_buf.tm_hour, tm_buf.tm_min, tm_buf.tm_sec,
                  static_cast<int>(ts.tv_nsec / 1000000L));
    return std::string(buf);
}

inline const char* state_name(int32_t s) {
    switch (s) {
        case 0: return "IDLE";
        case 1: return "READY";
        case 2: return "PERFORMING";
        case 3: return "ESTOP";
        default: return "UNKNOWN";
    }
}

inline const char* expr_name(int32_t e) {
    switch (e) {
        case 0: return "IDLE";
        case 1: return "BLINK";
        case 2: return "HAPPY";
        case 3: return "DANCE";
        case 4: return "ALERT";
        case 5: return "ESTOP";
        default: return "UNKNOWN";
    }
}

inline const char* cmd_type_name(int32_t c) {
    switch (c) {
        case 0: return "NOP";
        case 1: return "PREPARE";
        case 2: return "START_AT";
        case 3: return "STOP";
        case 4: return "SET_EXPR";
        case 5: return "LOAD_SCRIPT";
        case 6: return "RESET_ESTOP";
        default: return "UNKNOWN";
    }
}

}  // namespace swarm_app

#endif  // SWARM_CLOCK_UTIL_H