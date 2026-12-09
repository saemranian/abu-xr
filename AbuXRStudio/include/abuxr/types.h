#pragma once

#include <cstdint>
#include <string>
#include <array>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace abuxr {

enum class PipelineMode : int {
    ThreeLayerAI = 0,
    SinglePassAI = 1,
    PostProduction = 2,
};

enum class TrackingProtocolKind : uint8_t {
    Unknown = 0,
    FreeD_D1_29B,
    FreeD_D1_37B,
    FreeD_TC_D2_41B,
    LiveLink_JSON,
    OpenTrackIO,
};

inline const char* protocolName(TrackingProtocolKind kind) {
    switch (kind) {
        case TrackingProtocolKind::FreeD_D1_29B:    return "FreeD 0xD1 (29B)";
        case TrackingProtocolKind::FreeD_D1_37B:    return "FreeD 0xD1 (37B)";
        case TrackingProtocolKind::FreeD_TC_D2_41B: return "FreeD-TC 0xD2 (41B)";
        case TrackingProtocolKind::LiveLink_JSON:   return "LiveLink JSON";
        case TrackingProtocolKind::OpenTrackIO:     return "OpenTrackIO (OTrk)";
        default:                                    return "Unknown";
    }
}

struct TimecodeSMPTE {
    uint64_t tai_ns = 0;
    uint64_t frame_index = 0;
    double subframe_phase = 0.0;
    uint32_t bcd_timecode = 0;
    uint8_t hours = 0;
    uint8_t minutes = 0;
    uint8_t seconds = 0;
    uint8_t frames = 0;
    uint32_t fps_num = 24;
    uint32_t fps_den = 1;
    bool drop_frame = false;

    std::string toString(bool with_subframe = true) const {
        char buf[32];
        const char sep = drop_frame ? ';' : ':';
        if (with_subframe) {
            int sub = static_cast<int>(subframe_phase * 100.0);
            if (sub < 0) sub = 0;
            if (sub > 99) sub = 99;
            snprintf(buf, sizeof(buf), "%02u:%02u:%02u%c%02u.%02d",
                     hours, minutes, seconds, sep, frames, sub);
        } else {
            snprintf(buf, sizeof(buf), "%02u:%02u:%02u%c%02u",
                     hours, minutes, seconds, sep, frames);
        }
        return std::string(buf);
    }
};

struct CameraPose6DoF {
    uint8_t camera_id = 1;
    glm::dvec3 position_m{0.0, 1.5, 3.0};
    double pitch_deg = 0.0;
    double yaw_deg = 0.0;
    double roll_deg = 0.0;
    glm::dquat orientation{1.0, 0.0, 0.0, 0.0}; // w, x, y, z

    double focal_length_mm = 35.0;
    double focus_distance_m = 3.0;
    double zoom_norm = 0.0;
    double k1 = 0.0;
    double k2 = 0.0;

    uint64_t tai_ns = 0;
    uint32_t bcd_timecode = 0;
    uint64_t arrival_mono_ns = 0;
    TrackingProtocolKind protocol = TrackingProtocolKind::Unknown;
    bool valid = false;
};

struct FrameMetadata {
    uint64_t frame_index = 0;
    uint32_t width = 3840;
    uint32_t height = 2160;
    uint32_t fps_num = 24;
    uint32_t fps_den = 1;

    uint64_t tai_ns = 0;
    uint32_t bcd_timecode = 0;
    std::string smpte_str = "00:00:00:00.00";
    bool genlock_locked = false;

    double gpu_kernel_ms = 0.0;
    double gpu_blit_ms = 0.0;
    double total_frame_ms = 0.0;
    double tracking_interp_dt_ms = 0.0;

    CameraPose6DoF aligned_pose{};
};

} // namespace abuxr
