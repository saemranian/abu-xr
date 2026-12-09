#pragma once

#include "abuxr/types.h"
#include <atomic>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

namespace abuxr {

class PoseRingBuffer {
public:
    explicit PoseRingBuffer(size_t max_capacity = 1024);

    void push(const CameraPose6DoF& pose);
    void clear();
    size_t size() const;
    CameraPose6DoF latest() const;

    // Interpolate pose at (target_tai_ns - delay_ms * 1e6) using linear position + Quaternion SLERP
    bool sampleAtTai(uint64_t target_tai_ns, double delay_ms, CameraPose6DoF& out_pose, double* out_dt_ms = nullptr) const;

private:
    size_t max_capacity_;
    mutable std::mutex mutex_;
    std::deque<CameraPose6DoF> buffer_;
};

class AbuClockClient;

class TrackingReceiver {
public:
    TrackingReceiver(PoseRingBuffer& ring_buffer, const AbuClockClient& clock);
    ~TrackingReceiver();

    TrackingReceiver(const TrackingReceiver&) = delete;
    TrackingReceiver& operator=(const TrackingReceiver&) = delete;

    bool start(uint16_t udp_port = 8080);
    void stop();

    bool isRunning() const { return running_.load(); }
    uint16_t port() const { return port_; }
    uint64_t packetsReceived() const { return packets_rx_.load(); }
    uint64_t packetsInvalid() const { return packets_err_.load(); }
    std::string lastError() const;

    // Injects an in-process synthetic packet for quick diagnostics without external tracker
    void injectTestPacket(bool use_d2_41b = true);

private:
    void receiverLoop();

    PoseRingBuffer& ring_;
    const AbuClockClient& clock_;
    uint16_t port_ = 8080;
    std::atomic<bool> running_{false};
    std::atomic<uint64_t> packets_rx_{0};
    std::atomic<uint64_t> packets_err_{0};

    uintptr_t socket_handle_ = ~uintptr_t(0);
    std::thread worker_;
    mutable std::mutex err_mutex_;
    std::string last_error_;
};

} // namespace abuxr
