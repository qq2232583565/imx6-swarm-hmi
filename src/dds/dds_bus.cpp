#include "dds/dds_bus.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace swarm_app {

namespace {

template <typename T>
std::vector<T> take_samples_impl(dds_entity_t reader) {
    std::vector<T> result;
    if (reader <= 0) {
        return result;
    }

    static const size_t kBatch = 16;
    T storage[kBatch];
    void* ptrs[kBatch];
    dds_sample_info_t infos[kBatch];

    while (true) {
        std::memset(storage, 0, sizeof(storage));
        for (size_t i = 0; i < kBatch; ++i) {
            ptrs[i] = &storage[i];
        }
        dds_return_t n = dds_take(reader, ptrs, infos, kBatch, kBatch);
        if (n <= 0) {
            break;
        }
        for (dds_return_t i = 0; i < n; ++i) {
            if (infos[i].valid_data) {
                result.push_back(storage[i]);
            }
        }
        if (static_cast<size_t>(n) < kBatch) {
            break;
        }
    }
    return result;
}

bool create_pubsub_pair(dds_entity_t participant,
                        const dds_topic_descriptor_t* desc,
                        const char* topic_name,
                        dds_qos_t* qos,
                        dds_entity_t* out_topic,
                        dds_entity_t* out_writer,
                        dds_entity_t* out_reader) {
    *out_topic = dds_create_topic(participant, desc, topic_name, NULL, NULL);
    if (*out_topic < 0) {
        std::fprintf(stderr, "[DDS] create topic %s failed: %s\n",
                     topic_name, dds_strretcode(*out_topic));
        return false;
    }
    *out_writer = dds_create_writer(participant, *out_topic, qos, NULL);
    if (*out_writer < 0) {
        std::fprintf(stderr, "[DDS] create writer %s failed: %s\n",
                     topic_name, dds_strretcode(*out_writer));
        return false;
    }
    *out_reader = dds_create_reader(participant, *out_topic, qos, NULL);
    if (*out_reader < 0) {
        std::fprintf(stderr, "[DDS] create reader %s failed: %s\n",
                     topic_name, dds_strretcode(*out_reader));
        return false;
    }
    return true;
}

}  // namespace

DdsBus::DdsBus()
    : participant_(0),
      waitset_(0),
      topic_hb_(0),
      topic_ts_(0),
      topic_cmd_(0),
      topic_estop_(0),
      writer_hb_(0),
      reader_hb_(0),
      writer_ts_(0),
      reader_ts_(0),
      writer_cmd_(0),
      reader_cmd_(0),
      writer_estop_(0),
      reader_estop_(0),
      rc_hb_(0),
      rc_ts_(0),
      rc_cmd_(0),
      rc_estop_(0) {}

DdsBus::~DdsBus() {
    shutdown();
}

bool DdsBus::detect_interface(const std::string& preferred_iface,
                              const std::string& subnet_prefix,
                              std::string* out_iface,
                              std::string* out_ip) {
    struct ifaddrs* ifaddr = NULL;
    if (getifaddrs(&ifaddr) != 0 || ifaddr == NULL) {
        return false;
    }

    std::string fallback_iface;
    std::string fallback_ip;
    bool found = false;

    for (struct ifaddrs* ifa = ifaddr; ifa != NULL; ifa = ifa->ifa_next) {
        if (ifa->ifa_addr == NULL || ifa->ifa_addr->sa_family != AF_INET) {
            continue;
        }
        if ((ifa->ifa_flags & IFF_LOOPBACK) != 0) {
            continue;
        }
        if ((ifa->ifa_flags & IFF_UP) == 0) {
            continue;
        }

        char ip_buf[INET_ADDRSTRLEN];
        const struct sockaddr_in* sin =
            reinterpret_cast<const struct sockaddr_in*>(ifa->ifa_addr);
        if (inet_ntop(AF_INET, &sin->sin_addr, ip_buf, sizeof(ip_buf)) == NULL) {
            continue;
        }

        std::string if_name(ifa->ifa_name);
        std::string ip_str(ip_buf);

        if (!preferred_iface.empty()) {
            if (if_name == preferred_iface) {
                *out_iface = if_name;
                *out_ip = ip_str;
                found = true;
                break;
            }
            continue;
        }

        if (!subnet_prefix.empty() && ip_str.compare(0, subnet_prefix.size(), subnet_prefix) == 0) {
            *out_iface = if_name;
            *out_ip = ip_str;
            found = true;
            break;
        }

        if (fallback_iface.empty() && (ifa->ifa_flags & IFF_RUNNING) != 0) {
            fallback_iface = if_name;
            fallback_ip = ip_str;
        }
    }

    freeifaddrs(ifaddr);

    if (!found && !fallback_iface.empty()) {
        *out_iface = fallback_iface;
        *out_ip = fallback_ip;
        found = true;
    }
    return found;
}

bool DdsBus::init(const DdsConfig& cfg) {
    shutdown();

    std::string iface;
    std::string ip;
    if (detect_interface(cfg.preferred_iface, cfg.subnet_prefix, &iface, &ip)) {
        bound_iface_ = iface;
        bound_ip_ = ip;

        // 仅在外部未显式指定 CYCLONEDDS_URI 时自动生成按网卡名锁定的配置，
        // 彻底根治双网卡主机下默认路由干扰 SPDP 源地址的问题。
        if (std::getenv("CYCLONEDDS_URI") == NULL) {
            std::ostringstream oss;
            oss << "<CycloneDDS><Domain id=\"any\">"
                << "<General>"
                << "<Interfaces><NetworkInterface name=\"" << iface << "\"/></Interfaces>"
                << "<AllowMulticast>spdp</AllowMulticast>"
                << "</General>"
                << "<Discovery>"
                << "<ParticipantIndex>auto</ParticipantIndex>"
                << "<MaxAutoParticipantIndex>32</MaxAutoParticipantIndex>"
                << "<Peers>";
            bool self_included = false;
            for (size_t i = 0; i < cfg.peers.size(); ++i) {
                oss << "<Peer address=\"" << cfg.peers[i] << "\"/>";
                if (cfg.peers[i] == ip) {
                    self_included = true;
                }
            }
            if (!self_included && !ip.empty()) {
                oss << "<Peer address=\"" << ip << "\"/>";
            }
            oss << "</Peers></Discovery></Domain></CycloneDDS>";

            std::string xml = oss.str();
            setenv("CYCLONEDDS_URI", xml.c_str(), 0);
        }
    } else {
        bound_iface_ = "auto";
        bound_ip_ = "0.0.0.0";
        std::fprintf(stderr, "[DDS] WARN: no matching IPv4 interface for prefix '%s', using default DDS config\n",
                     cfg.subnet_prefix.c_str());
    }

    participant_ = dds_create_participant(DDS_DOMAIN_DEFAULT, NULL, NULL);
    if (participant_ < 0) {
        std::fprintf(stderr, "[DDS] dds_create_participant failed: %s\n",
                     dds_strretcode(participant_));
        participant_ = 0;
        return false;
    }

    dds_qos_t* qos = dds_create_qos();
    dds_qset_reliability(qos, DDS_RELIABILITY_RELIABLE, DDS_MSECS(100));
    dds_qset_history(qos, DDS_HISTORY_KEEP_LAST, 16);

    bool ok = true;
    ok = ok && create_pubsub_pair(participant_, &swarm_Heartbeat_desc,
                                  "SwarmHeartbeat", qos,
                                  &topic_hb_, &writer_hb_, &reader_hb_);
    ok = ok && create_pubsub_pair(participant_, &swarm_TimeSync_desc,
                                  "SwarmTimeSync", qos,
                                  &topic_ts_, &writer_ts_, &reader_ts_);
    ok = ok && create_pubsub_pair(participant_, &swarm_SwarmCmd_desc,
                                  "SwarmCmd", qos,
                                  &topic_cmd_, &writer_cmd_, &reader_cmd_);
    ok = ok && create_pubsub_pair(participant_, &swarm_SwarmEstop_desc,
                                  "SwarmEstop", qos,
                                  &topic_estop_, &writer_estop_, &reader_estop_);
    dds_delete_qos(qos);

    if (!ok) {
        shutdown();
        return false;
    }

    waitset_ = dds_create_waitset(participant_);
    if (waitset_ > 0) {
        const uint32_t mask = DDS_NOT_READ_SAMPLE_STATE |
                              DDS_ANY_VIEW_STATE |
                              DDS_ANY_INSTANCE_STATE;
        rc_hb_ = dds_create_readcondition(reader_hb_, mask);
        rc_ts_ = dds_create_readcondition(reader_ts_, mask);
        rc_cmd_ = dds_create_readcondition(reader_cmd_, mask);
        rc_estop_ = dds_create_readcondition(reader_estop_, mask);

        if (rc_hb_ > 0)    dds_waitset_attach(waitset_, rc_hb_, 1);
        if (rc_ts_ > 0)    dds_waitset_attach(waitset_, rc_ts_, 2);
        if (rc_cmd_ > 0)   dds_waitset_attach(waitset_, rc_cmd_, 3);
        if (rc_estop_ > 0) dds_waitset_attach(waitset_, rc_estop_, 4);
    }

    return true;
}

void DdsBus::shutdown() {
    if (waitset_ > 0) {
        dds_delete(waitset_);
        waitset_ = 0;
    }
    if (participant_ > 0) {
        dds_delete(participant_);
        participant_ = 0;
    }
    topic_hb_ = topic_ts_ = topic_cmd_ = topic_estop_ = 0;
    writer_hb_ = reader_hb_ = 0;
    writer_ts_ = reader_ts_ = 0;
    writer_cmd_ = reader_cmd_ = 0;
    writer_estop_ = reader_estop_ = 0;
    rc_hb_ = rc_ts_ = rc_cmd_ = rc_estop_ = 0;
}

bool DdsBus::publish_heartbeat(const swarm_Heartbeat& msg) {
    return (writer_hb_ > 0) && (dds_write(writer_hb_, &msg) == DDS_RETCODE_OK);
}

bool DdsBus::publish_time_sync(const swarm_TimeSync& msg) {
    return (writer_ts_ > 0) && (dds_write(writer_ts_, &msg) == DDS_RETCODE_OK);
}

bool DdsBus::publish_cmd(const swarm_SwarmCmd& msg) {
    return (writer_cmd_ > 0) && (dds_write(writer_cmd_, &msg) == DDS_RETCODE_OK);
}

bool DdsBus::publish_estop(const swarm_SwarmEstop& msg) {
    return (writer_estop_ > 0) && (dds_write(writer_estop_, &msg) == DDS_RETCODE_OK);
}

std::vector<swarm_Heartbeat> DdsBus::take_heartbeats() {
    return take_samples_impl<swarm_Heartbeat>(reader_hb_);
}

std::vector<swarm_TimeSync> DdsBus::take_time_syncs() {
    return take_samples_impl<swarm_TimeSync>(reader_ts_);
}

std::vector<swarm_SwarmCmd> DdsBus::take_cmds() {
    return take_samples_impl<swarm_SwarmCmd>(reader_cmd_);
}

std::vector<swarm_SwarmEstop> DdsBus::take_estops() {
    return take_samples_impl<swarm_SwarmEstop>(reader_estop_);
}

void DdsBus::wait_events(int64_t timeout_us) {
    if (waitset_ <= 0 || timeout_us <= 0) {
        return;
    }
    dds_attach_t triggered[8];
    dds_waitset_wait(waitset_, triggered, 8, DDS_USECS(timeout_us));
}

}  // namespace swarm_app