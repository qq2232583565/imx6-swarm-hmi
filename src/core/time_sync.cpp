#include "core/time_sync.h"

#include <limits>

namespace swarm_app {

FourTimestampResult compute_four_timestamp_sync(int64_t t1_master_tx_us,
                                                int64_t t2_worker_rx_us,
                                                int64_t t3_worker_tx_us,
                                                int64_t t4_master_rx_us,
                                                int64_t max_valid_rtt_us) {
    FourTimestampResult res;
    if (t4_master_rx_us < t1_master_tx_us || t3_worker_tx_us < t2_worker_rx_us) {
        return res;
    }

    const int64_t total_elapsed = t4_master_rx_us - t1_master_tx_us;
    const int64_t worker_proc = t3_worker_tx_us - t2_worker_rx_us;
    const int64_t rtt = total_elapsed - worker_proc;

    if (rtt < 0 || rtt > max_valid_rtt_us) {
        return res;
    }

    // offset = M - W = ((t1 - t2) + (t4 - t3)) / 2（防大整数相加溢出写法）
    const int64_t d1 = t1_master_tx_us - t2_worker_rx_us;
    const int64_t d2 = t4_master_rx_us - t3_worker_tx_us;
    const int64_t offset = (d1 / 2LL) + (d2 / 2LL) + ((d1 % 2LL) + (d2 % 2LL)) / 2LL;

    res.valid = true;
    res.rtt_us = rtt;
    res.offset_us = offset;
    return res;
}

MinRttFilter::MinRttFilter(size_t window_size, int64_t max_valid_rtt_us)
    : window_size_(window_size),
      max_valid_rtt_us_(max_valid_rtt_us),
      write_idx_(0),
      count_(0),
      last_rtt_us_(0) {
    if (window_size_ == 0) {
        window_size_ = 1;
    }
    if (window_size_ > kMaxWindow) {
        window_size_ = kMaxWindow;
    }
}

void MinRttFilter::reset() {
    write_idx_ = 0;
    count_ = 0;
    last_rtt_us_ = 0;
}

bool MinRttFilter::add_sample(int64_t rtt_us,
                              int64_t offset_us,
                              int64_t sample_time_us) {
    if (rtt_us < 0 || rtt_us > max_valid_rtt_us_) {
        return false;
    }
    buf_[write_idx_].rtt_us = rtt_us;
    buf_[write_idx_].offset_us = offset_us;
    buf_[write_idx_].sample_time_us = sample_time_us;

    write_idx_ = (write_idx_ + 1) % window_size_;
    if (count_ < window_size_) {
        ++count_;
    }
    last_rtt_us_ = rtt_us;
    return true;
}

int64_t MinRttFilter::best_offset_us() const {
    if (count_ == 0) {
        return 0;
    }
    size_t best_idx = 0;
    for (size_t i = 1; i < count_; ++i) {
        if (buf_[i].rtt_us < buf_[best_idx].rtt_us ||
            (buf_[i].rtt_us == buf_[best_idx].rtt_us &&
             buf_[i].sample_time_us > buf_[best_idx].sample_time_us)) {
            best_idx = i;
        }
    }
    return buf_[best_idx].offset_us;
}

int64_t MinRttFilter::min_rtt_us() const {
    if (count_ == 0) {
        return -1LL;
    }
    int64_t best = std::numeric_limits<int64_t>::max();
    for (size_t i = 0; i < count_; ++i) {
        if (buf_[i].rtt_us < best) {
            best = buf_[i].rtt_us;
        }
    }
    return best;
}

FutureTrigger::FutureTrigger()
    : armed_(false),
      cmd_id_(0),
      exec_master_us_(0),
      target_local_us_(0) {}

void FutureTrigger::arm(uint32_t cmd_id,
                        int64_t exec_master_us,
                        int64_t clock_offset_us) {
    armed_ = true;
    cmd_id_ = cmd_id;
    exec_master_us_ = exec_master_us;
    target_local_us_ = master_to_local_us(exec_master_us, clock_offset_us);
}

void FutureTrigger::update_offset(int64_t new_clock_offset_us) {
    if (!armed_) {
        return;
    }
    target_local_us_ = master_to_local_us(exec_master_us_, new_clock_offset_us);
}

void FutureTrigger::cancel() {
    armed_ = false;
    cmd_id_ = 0;
    exec_master_us_ = 0;
    target_local_us_ = 0;
}

bool FutureTrigger::poll_fire(int64_t now_local_us, int64_t* out_sched_err_us) {
    if (!armed_) {
        return false;
    }
    if (now_local_us < target_local_us_) {
        return false;
    }
    if (out_sched_err_us != NULL) {
        *out_sched_err_us = now_local_us - target_local_us_;
    }
    armed_ = false;
    return true;
}

}  // namespace swarm_app