#include "abuxr/sdi_device.h"

#include <windows.h>
#include <algorithm>
#include <chrono>

namespace abuxr {

SyntheticSdiDevice::SyntheticSdiDevice(AbuClockClient& clock)
    : clock_(clock) {}

bool SyntheticSdiDevice::start(uint32_t width, uint32_t height, uint32_t fps_num, uint32_t fps_den) {
    width_ = width;
    height_ = height;
    fps_num_ = std::max<uint32_t>(1, fps_num);
    fps_den_ = std::max<uint32_t>(1, fps_den);
    frame_counter_ = 0;
    last_frame_qpc_ = 0;
    measured_fps_ = 0.0;
    active_.store(true);
    return true;
}

void SyntheticSdiDevice::stop() {
    active_.store(false);
}

bool SyntheticSdiDevice::acquireNextFrame(
    SharedGpuFrame& target_gpu_frame,
    const PoseRingBuffer& pose_ring,
    double tracking_delay_ms,
    FrameMetadata& out_meta
) {
    if (!active_.load() || !target_gpu_frame.isValid()) {
        return false;
    }

    const auto frame_start = std::chrono::steady_clock::now();

    const TimecodeSMPTE tc = pace_to_clock_
        ? clock_.waitNextFrameBoundary()
        : clock_.nowSnapshot();

    CameraPose6DoF aligned_pose{};
    double interp_dt_ms = 0.0;
    const bool has_pose = pose_ring.sampleAtTai(tc.tai_ns, tracking_delay_ms, aligned_pose, &interp_dt_ms);

    const float pan_norm = has_pose ? static_cast<float>(std::clamp(aligned_pose.yaw_deg / 45.0, -1.0, 1.0)) : 0.0f;
    const float tilt_norm = has_pose ? static_cast<float>(std::clamp(aligned_pose.pitch_deg / 35.0, -1.0, 1.0)) : 0.0f;

    double kernel_ms = 0.0;
    double blit_ms = 0.0;
    if (!target_gpu_frame.renderSyntheticPlateAndBlit(
            frame_counter_, pan_norm, tilt_norm, &kernel_ms, &blit_ms)) {
        return false;
    }

    const auto frame_end = std::chrono::steady_clock::now();

    LARGE_INTEGER now_qpc{}, freq_qpc{};
    QueryPerformanceCounter(&now_qpc);
    QueryPerformanceFrequency(&freq_qpc);
    if (last_frame_qpc_ > 0 && now_qpc.QuadPart > static_cast<LONGLONG>(last_frame_qpc_)) {
        const double dt_s = static_cast<double>(now_qpc.QuadPart - last_frame_qpc_) /
                            static_cast<double>(freq_qpc.QuadPart);
        const double inst_fps = (dt_s > 1e-6) ? (1.0 / dt_s) : 0.0;
        measured_fps_ = (measured_fps_ <= 0.0) ? inst_fps : (0.85 * measured_fps_ + 0.15 * inst_fps);
    }
    last_frame_qpc_ = static_cast<uint64_t>(now_qpc.QuadPart);

    out_meta.frame_index = frame_counter_++;
    out_meta.width = width_;
    out_meta.height = height_;
    out_meta.fps_num = fps_num_;
    out_meta.fps_den = fps_den_;
    out_meta.tai_ns = tc.tai_ns;
    out_meta.bcd_timecode = tc.bcd_timecode;
    out_meta.smpte_str = tc.toString(true);
    out_meta.genlock_locked = true;
    out_meta.gpu_kernel_ms = kernel_ms;
    out_meta.gpu_blit_ms = blit_ms;
    out_meta.total_frame_ms = std::chrono::duration<double, std::milli>(frame_end - frame_start).count();
    out_meta.tracking_interp_dt_ms = interp_dt_ms;
    out_meta.aligned_pose = aligned_pose;
    return true;
}

SdiDeviceStatus SyntheticSdiDevice::status() const {
    SdiDeviceStatus s{};
    s.active = active_.load();
    s.hardware_detected = true;
    s.genlock_locked = true;
    s.gpudirect_active = true;
    s.backend_name = "Synthetic 4K24 CUDA->Vulkan Zero-Copy";
    s.device_model = "GPU Virtual Cinema Camera (12G-SDI Sim)";
    s.video_mode_label = (fps_den_ == 1001) ? "4K UHD 2160p23.976" : "4K UHD 2160p24";
    s.width = width_;
    s.height = height_;
    s.target_fps = static_cast<double>(fps_num_) / static_cast<double>(fps_den_);
    s.measured_fps = measured_fps_;
    s.frames_captured = frame_counter_;
    s.dropped_frames = 0;
    return s;
}

} // namespace abuxr
