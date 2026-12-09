#pragma once

#include "abuxr/scene/scene_types.h"
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace abuxr {

enum class BlenderSyncMsgType : uint32_t {
    FullSceneSync  = 1,
    ObjectUpsert   = 2,
    TransformDelta = 3,
    ClearScene     = 4,
    Ping           = 5,
};

class BlenderSyncServer {
public:
    explicit BlenderSyncServer(SceneManager& scene);
    ~BlenderSyncServer();

    BlenderSyncServer(const BlenderSyncServer&) = delete;
    BlenderSyncServer& operator=(const BlenderSyncServer&) = delete;

    bool start(uint16_t tcp_port = 8090);
    void stop();

    bool isRunning() const { return running_.load(); }
    uint16_t port() const { return port_; }
    uint64_t packetsReceived() const { return packets_rx_.load(); }
    uint32_t activeClients() const { return active_clients_.load(); }
    std::string lastError() const;

    // Builds an ABUXR_SCENE_V1 binary packet (used by unit tests & diagnostics)
    static std::vector<uint8_t> packObjectPacket(BlenderSyncMsgType msg_type, const SceneObject& obj);
    static std::vector<uint8_t> packClearPacket();

private:
    void acceptLoop();
    void handleClient(uintptr_t client_sock);
    bool processPacket(uint32_t msg_type, const uint8_t* payload, size_t payload_bytes);

    SceneManager& scene_;
    uint16_t port_ = 8090;
    std::atomic<bool> running_{false};
    std::atomic<uint64_t> packets_rx_{0};
    std::atomic<uint32_t> active_clients_{0};
    uintptr_t listen_sock_ = ~uintptr_t(0);
    std::thread accept_thread_;

    mutable std::mutex err_mutex_;
    std::string last_error_;
};

} // namespace abuxr
