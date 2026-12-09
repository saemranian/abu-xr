#pragma once

#include "abuxr/types.h"
#include "abuxr/vulkan_cuda_interop.h"
#include "abuxr/abu_clock_client.h"
#include "abuxr/pose_ring_buffer.h"
#include <atomic>
#include <memory>
#include <string>

namespace abuxr {

struct SdiDeviceStatus {
    bool active = false;
    bool hardware_detected = false;
    bool genlock_locked = false;
    bool gpudirect_active = false;
    std::string backend_name;
    std::string device_model;
    std::string video_mode_label = "4K UHD 2160p24";
    uint32_t width = 3840;
    uint32_t height = 2160;
    double target_fps = 24.0;
    double measured_fps = 0.0;
    uint64_t frames_captured = 0;
    uint64_t dropped_frames = 0;
    std::string last_error;
};

class ISdiCaptureDevice {
public:
    virtual ~ISdiCaptureDevice() = default;
    virtual bool start(uint32_t width, uint32_t height, uint32_t fps_num, uint32_t fps_den) = 0;
    virtual void stop() = 0;
    virtual bool acquireNextFrame(
        SharedGpuFrame& target_gpu_frame,
        const PoseRingBuffer& pose_ring,
        double tracking_delay_ms,
        FrameMetadata& out_meta
    ) = 0;
    virtual SdiDeviceStatus status() const = 0;
};

class SyntheticSdiDevice : public ISdiCaptureDevice {
public:
    explicit SyntheticSdiDevice(AbuClockClient& clock);
    ~SyntheticSdiDevice() override { stop(); }

    bool start(uint32_t width, uint32_t height, uint32_t fps_num, uint32_t fps_den) override;
    void stop() override;
    bool acquireNextFrame(
        SharedGpuFrame& target_gpu_frame,
        const PoseRingBuffer& pose_ring,
        double tracking_delay_ms,
        FrameMetadata& out_meta
    ) override;
    SdiDeviceStatus status() const override;

    void setPaceToClock(bool pace) { pace_to_clock_ = pace; }

private:
    AbuClockClient& clock_;
    std::atomic<bool> active_{false};
    bool pace_to_clock_ = true;
    uint32_t width_ = 3840;
    uint32_t height_ = 2160;
    uint32_t fps_num_ = 24;
    uint32_t fps_den_ = 1;
    uint64_t frame_counter_ = 0;
    uint64_t last_frame_qpc_ = 0;
    double measured_fps_ = 0.0;
};

class DeckLinkBackend : public ISdiCaptureDevice {
public:
    explicit DeckLinkBackend(AbuClockClient& clock);
    ~DeckLinkBackend() override;

    static bool isSdkCompiled();
    static bool probeDeckLinkHardware(std::string& out_model_name);

    bool start(uint32_t width, uint32_t height, uint32_t fps_num, uint32_t fps_den) override;
    void stop() override;
    bool acquireNextFrame(
        SharedGpuFrame& target_gpu_frame,
        const PoseRingBuffer& pose_ring,
        double tracking_delay_ms,
        FrameMetadata& out_meta
    ) override;
    SdiDeviceStatus status() const override;

private:
    AbuClockClient& clock_;
    SdiDeviceStatus status_{};
    void* decklink_impl_ = nullptr;
};

} // namespace abuxr
