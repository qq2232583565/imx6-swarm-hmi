#ifndef SWARM_DDS_BUS_H
#define SWARM_DDS_BUS_H

#include "SwarmMsg.h"
#include <dds/dds.h>

#include <cstdint>
#include <string>
#include <vector>

namespace swarm_app {

struct DdsConfig {
    std::string subnet_prefix;
    std::string preferred_iface;
    std::vector<std::string> peers;

    DdsConfig() : subnet_prefix("192.168.5.") {
        peers.push_back("192.168.5.11");
        peers.push_back("192.168.5.12");
        peers.push_back("192.168.5.10");
    }
};

class DdsBus {
public:
    DdsBus();
    ~DdsBus();

    bool init(const DdsConfig& cfg);
    void shutdown();

    bool publish_heartbeat(const swarm_Heartbeat& msg);
    bool publish_time_sync(const swarm_TimeSync& msg);
    bool publish_cmd(const swarm_SwarmCmd& msg);
    bool publish_estop(const swarm_SwarmEstop& msg);

    std::vector<swarm_Heartbeat> take_heartbeats();
    std::vector<swarm_TimeSync> take_time_syncs();
    std::vector<swarm_SwarmCmd> take_cmds();
    std::vector<swarm_SwarmEstop> take_estops();

    // 事件驱动阻塞等待：任一 Reader 有新样本时微秒级唤醒，超时则返回
    void wait_events(int64_t timeout_us);

    const std::string& bound_iface() const { return bound_iface_; }
    const std::string& bound_ip() const { return bound_ip_; }

private:
    DdsBus(const DdsBus&);
    DdsBus& operator=(const DdsBus&);

    bool detect_interface(const std::string& preferred_iface,
                          const std::string& subnet_prefix,
                          std::string* out_iface,
                          std::string* out_ip);

    dds_entity_t participant_;
    dds_entity_t waitset_;

    dds_entity_t topic_hb_;
    dds_entity_t topic_ts_;
    dds_entity_t topic_cmd_;
    dds_entity_t topic_estop_;

    dds_entity_t writer_hb_;
    dds_entity_t reader_hb_;
    dds_entity_t writer_ts_;
    dds_entity_t reader_ts_;
    dds_entity_t writer_cmd_;
    dds_entity_t reader_cmd_;
    dds_entity_t writer_estop_;
    dds_entity_t reader_estop_;

    dds_entity_t rc_hb_;
    dds_entity_t rc_ts_;
    dds_entity_t rc_cmd_;
    dds_entity_t rc_estop_;

    std::string bound_iface_;
    std::string bound_ip_;
};

}  // namespace swarm_app

#endif  // SWARM_DDS_BUS_H