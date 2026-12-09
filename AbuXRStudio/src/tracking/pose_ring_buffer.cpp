#include "abuxr/pose_ring_buffer.h"
#include "abuxr/abu_clock_client.h"
#include "abuxr/tracking_protocol.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

namespace abuxr {

namespace {

uint64_t monoNsNow() {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
}

struct WinsockInit {
    WinsockInit() {
        WSADATA wsa{};
        WSAStartup(MAKEWORD(2, 2), &wsa);
    }
};

void ensureWinsock() {
    static WinsockInit s_init;
    (void)s_init;
}

} // namespace

PoseRingBuffer::PoseRingBuffer(size_t max_capacity)
    : max_capacity_(std::max<size_t>(16, max_capacity)) {}

void PoseRingBuffer::push(const CameraPose6DoF& pose) {
    if (!pose.valid) return;
    std::lock_guard<std::mutex> lock(mutex_);
    // Maintain ascending TAI order (fast path: push_back when monotonic)
    if (buffer_.empty() || pose.tai_ns >= buffer_.back().tai_ns) {
        buffer_.push_back(pose);
    } else {
        auto it = std::upper_bound(
            buffer_.begin(), buffer_.end(), pose.tai_ns,
            [](uint64_t t, const CameraPose6DoF& p) { return t < p.tai_ns; }
        );
        buffer_.insert(it, pose);
    }
    while (buffer_.size() > max_capacity_) {
        buffer_.pop_front();
    }
}

void PoseRingBuffer::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    buffer_.clear();
}

size_t PoseRingBuffer::size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return buffer_.size();
}

CameraPose6DoF PoseRingBuffer::latest() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (buffer_.empty()) return CameraPose6DoF{};
    return buffer_.back();
}

bool PoseRingBuffer::sampleAtTai(
    uint64_t target_tai_ns,
    double delay_ms,
    CameraPose6DoF& out_pose,
    double* out_dt_ms
) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (buffer_.empty()) return false;

    const int64_t delay_ns = static_cast<int64_t>(std::llround(delay_ms * 1e6));
    const uint64_t query_tai = (delay_ns >= 0 && target_tai_ns > static_cast<uint64_t>(delay_ns))
        ? (target_tai_ns - static_cast<uint64_t>(delay_ns))
        : (delay_ns < 0 ? target_tai_ns + static_cast<uint64_t>(-delay_ns) : 0ULL);

    if (buffer_.size() == 1 || query_tai <= buffer_.front().tai_ns) {
        out_pose = buffer_.front();
        if (out_dt_ms) {
            *out_dt_ms = static_cast<double>(
                static_cast<int64_t>(query_tai) - static_cast<int64_t>(buffer_.front().tai_ns)) * 1e-6;
        }
        return true;
    }

    if (query_tai >= buffer_.back().tai_ns) {
        out_pose = buffer_.back();
        if (out_dt_ms) {
            *out_dt_ms = static_cast<double>(
                static_cast<int64_t>(query_tai) - static_cast<int64_t>(buffer_.back().tai_ns)) * 1e-6;
        }
        return true;
    }

    auto upper = std::lower_bound(
        buffer_.begin(), buffer_.end(), query_tai,
        [](const CameraPose6DoF& p, uint64_t t) { return p.tai_ns < t; }
    );
    if (upper == buffer_.begin()) {
        out_pose = *upper;
        if (out_dt_ms) *out_dt_ms = 0.0;
        return true;
    }

    const auto& p1 = *upper;
    const auto& p0 = *(upper - 1);
    const uint64_t span = (p1.tai_ns > p0.tai_ns) ? (p1.tai_ns - p0.tai_ns) : 1ULL;
    const double alpha = std::clamp(
        static_cast<double>(query_tai - p0.tai_ns) / static_cast<double>(span),
        0.0, 1.0
    );

    CameraPose6DoF interp = p0;
    interp.position_m = glm::mix(p0.position_m, p1.position_m, alpha);

    // Ensure shortest-path Quaternion SLERP (double-cover sign handling)
    glm::dquat q0 = glm::normalize(p0.orientation);
    glm::dquat q1 = glm::normalize(p1.orientation);
    if (glm::dot(q0, q1) < 0.0) {
        q1 = -q1;
    }
    interp.orientation = glm::normalize(glm::slerp(q0, q1, alpha));
    TrackingProtocol::quatToEulerDeg(
        interp.orientation, interp.pitch_deg, interp.yaw_deg, interp.roll_deg);

    interp.focal_length_mm = p0.focal_length_mm + (p1.focal_length_mm - p0.focal_length_mm) * alpha;
    interp.focus_distance_m = p0.focus_distance_m + (p1.focus_distance_m - p0.focus_distance_m) * alpha;
    interp.zoom_norm = p0.zoom_norm + (p1.zoom_norm - p0.zoom_norm) * alpha;
    interp.k1 = p0.k1 + (p1.k1 - p0.k1) * alpha;
    interp.k2 = p0.k2 + (p1.k2 - p0.k2) * alpha;
    interp.tai_ns = query_tai;
    interp.valid = true;

    out_pose = interp;
    if (out_dt_ms) *out_dt_ms = 0.0;
    return true;
}

TrackingReceiver::TrackingReceiver(PoseRingBuffer& ring_buffer, const AbuClockClient& clock)
    : ring_(ring_buffer), clock_(clock) {
    ensureWinsock();
}

TrackingReceiver::~TrackingReceiver() {
    stop();
}

bool TrackingReceiver::start(uint16_t udp_port) {
    stop();
    ensureWinsock();

    SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == INVALID_SOCKET) {
        std::lock_guard<std::mutex> lock(err_mutex_);
        last_error_ = "Failed to create UDP socket (" + std::to_string(WSAGetLastError()) + ")";
        return false;
    }

    BOOL reuse = TRUE;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));

    DWORD timeout_ms = 50;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(udp_port);

    if (bind(sock, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
        const int err = WSAGetLastError();
        closesocket(sock);
        std::lock_guard<std::mutex> lock(err_mutex_);
        last_error_ = "Failed to bind UDP port " + std::to_string(udp_port) + " (WSA " + std::to_string(err) + ")";
        return false;
    }

    port_ = udp_port;
    socket_handle_ = static_cast<uintptr_t>(sock);
    running_.store(true);
    {
        std::lock_guard<std::mutex> lock(err_mutex_);
        last_error_.clear();
    }
    worker_ = std::thread(&TrackingReceiver::receiverLoop, this);
    return true;
}

void TrackingReceiver::stop() {
    running_.store(false);
    if (socket_handle_ != ~uintptr_t(0)) {
        closesocket(static_cast<SOCKET>(socket_handle_));
        socket_handle_ = ~uintptr_t(0);
    }
    if (worker_.joinable()) {
        worker_.join();
    }
}

std::string TrackingReceiver::lastError() const {
    std::lock_guard<std::mutex> lock(err_mutex_);
    return last_error_;
}

void TrackingReceiver::injectTestPacket(bool use_d2_41b) {
    const auto snap = clock_.nowSnapshot();
    const double t = static_cast<double>(snap.tai_ns) * 1e-9;

    CameraPose6DoF synth{};
    synth.camera_id = 1;
    synth.position_m = glm::dvec3(0.8 * std::sin(t * 0.7), 1.55 + 0.08 * std::sin(t * 1.3), 3.4 + 0.35 * std::cos(t * 0.5));
    synth.yaw_deg = 12.0 * std::sin(t * 0.6);
    synth.pitch_deg = -4.0 + 2.5 * std::cos(t * 0.8);
    synth.roll_deg = 0.8 * std::sin(t * 0.9);
    synth.focal_length_mm = 35.0;
    synth.focus_distance_m = 3.4;
    synth.tai_ns = snap.tai_ns;
    synth.bcd_timecode = snap.bcd_timecode;

    const auto bytes = use_d2_41b
        ? TrackingProtocol::encodeFreeDD2_41B(synth)
        : TrackingProtocol::encodeFreeDD1_29B(synth);

    CameraPose6DoF decoded{};
    if (TrackingProtocol::decodePacket(bytes.data(), bytes.size(), snap.tai_ns, decoded)) {
        decoded.arrival_mono_ns = monoNsNow();
        ring_.push(decoded);
        packets_rx_.fetch_add(1);
    }
}

void TrackingReceiver::receiverLoop() {
    std::vector<uint8_t> buf(4096);
    SOCKET sock = static_cast<SOCKET>(socket_handle_);

    while (running_.load()) {
        sockaddr_in sender{};
        int sender_len = sizeof(sender);
        const int n = recvfrom(sock, reinterpret_cast<char*>(buf.data()), static_cast<int>(buf.size()),
                               0, reinterpret_cast<sockaddr*>(&sender), &sender_len);
        if (n <= 0) {
            continue;
        }
        const uint64_t fallback_tai = clock_.nowTaiNs();
        CameraPose6DoF pose{};
        if (TrackingProtocol::decodePacket(buf.data(), static_cast<size_t>(n), fallback_tai, pose)) {
            pose.arrival_mono_ns = monoNsNow();
            ring_.push(pose);
            packets_rx_.fetch_add(1);
        } else {
            packets_err_.fetch_add(1);
        }
    }
}

} // namespace abuxr
