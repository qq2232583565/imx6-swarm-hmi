#ifndef SWARM_CORE_TIME_SYNC_H
#define SWARM_CORE_TIME_SYNC_H

#include <cstddef>
#include <cstdint>

namespace swarm_app {

// 四时间戳（NTP 风格）单次测算结果
// 符号约定（严格统一）：
//   offset_us = Master_clock - Worker_clock
//   => Master_time = Worker_time + offset_us
//   => Worker_time = Master_time - offset_us
struct FourTimestampResult {
    bool valid;
    int64_t rtt_us;
    int64_t offset_us;

    FourTimestampResult() : valid(false), rtt_us(0), offset_us(0) {}
};

FourTimestampResult compute_four_timestamp_sync(int64_t t1_master_tx_us,
                                                int64_t t2_worker_rx_us,
                                                int64_t t3_worker_tx_us,
                                                int64_t t4_master_rx_us,
                                                int64_t max_valid_rtt_us = 500000LL);

// 零堆分配定长 Min-RTT 滑动窗口滤波器：
// 取最近窗口内 RTT 最小样本对应的时钟偏移，有效滤除网络排队抖动与不对称毛刺，
// 同时随着新样本覆盖旧样本自动跟踪两台设备晶振漂移。
class MinRttFilter {
public:
    static const size_t kMaxWindow = 16;

    explicit MinRttFilter(size_t window_size = 8,
                          int64_t max_valid_rtt_us = 500000LL);

    void reset();
    bool add_sample(int64_t rtt_us, int64_t offset_us, int64_t sample_time_us);

    bool has_estimate() const { return count_ > 0; }
    size_t sample_count() const { return count_; }
    size_t window_size() const { return window_size_; }

    int64_t best_offset_us() const;
    int64_t min_rtt_us() const;
    int64_t last_rtt_us() const { return last_rtt_us_; }

    // 物理对称链路下的时钟估计理论误差上界（min_rtt / 2）
    int64_t theoretical_err_bound_us() const {
        return has_estimate() ? (min_rtt_us() / 2LL) : -1LL;
    }

private:
    struct Sample {
        int64_t rtt_us;
        int64_t offset_us;
        int64_t sample_time_us;
    };

    size_t window_size_;
    int64_t max_valid_rtt_us_;
    Sample buf_[kMaxWindow];
    size_t write_idx_;
    size_t count_;
    int64_t last_rtt_us_;
};

// 未来绝对时间戳触发器：将 Master 绝对单调时间映射为本地单调时间并在到期瞬间触发
class FutureTrigger {
public:
    FutureTrigger();

    static int64_t master_to_local_us(int64_t master_us, int64_t clock_offset_us) {
        return master_us - clock_offset_us;
    }

    static int64_t local_to_master_us(int64_t local_us, int64_t clock_offset_us) {
        return local_us + clock_offset_us;
    }

    void arm(uint32_t cmd_id, int64_t exec_master_us, int64_t clock_offset_us);
    void update_offset(int64_t new_clock_offset_us);
    void cancel();

    bool is_armed() const { return armed_; }
    uint32_t cmd_id() const { return cmd_id_; }
    int64_t exec_master_us() const { return exec_master_us_; }
    int64_t target_local_us() const { return target_local_us_; }

    int64_t remaining_us(int64_t now_local_us) const {
        return armed_ ? (target_local_us_ - now_local_us) : -1LL;
    }

    // 检查是否已到期：若到期返回 true，并输出本地调度唤醒误差 (now_local_us - target_local_us)
    bool poll_fire(int64_t now_local_us, int64_t* out_sched_err_us);

private:
    bool armed_;
    uint32_t cmd_id_;
    int64_t exec_master_us_;
    int64_t target_local_us_;
};

}  // namespace swarm_app

#endif  // SWARM_CORE_TIME_SYNC_H