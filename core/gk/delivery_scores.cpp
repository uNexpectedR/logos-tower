#include "delivery_scores.h"
#include "delivery_node.h"
#include <cstdlib>

namespace gk {

namespace {
// One board's or the lobby's topic on the process's Delivery node (delivery_node.h).
struct Delivery : ScoreTransport {
    DeliveryNode& node;
    std::string topic;
    uint64_t handle = 0;
    explicit Delivery(const std::string& me) : node(DeliveryNode::get(me)) {}
    ~Delivery() override { if (handle) node.leave(handle); }

    bool up(const std::string& t, OnMessage on, std::string& status) override {
        if (!handle) { topic = t; handle = node.join(t, std::move(on)); }
        return node.up(t, status);
    }
    bool send(const std::string& t, const std::vector<unsigned char>& bytes, std::string& why) override { return node.send(t, bytes, why); }
    std::string outcome(const std::string& id) override { return node.outcome(id); }
    bool history(const std::string& t, int64_t sinceMs, OnMessage on) override { return node.history(t, sinceMs, on); }
    std::string rln() override { return node.rln(); }
    nlohmann::json health() override { return node.health(); }
    void reconnect() override { node.reconnect(); }
};
}

std::unique_ptr<ScoreTransport> deliveryTransport(const std::string& callerModule) { return std::make_unique<Delivery>(callerModule); }

}
