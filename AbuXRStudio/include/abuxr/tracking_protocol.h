#pragma once

#include "abuxr/types.h"
#include <cstdint>
#include <vector>

namespace abuxr {

class TrackingProtocol {
public:
    static bool decodePacket(
        const uint8_t* data,
        size_t len,
        uint64_t fallback_tai_ns,
        CameraPose6DoF& out_pose
    );

    static bool decodeFreeD(
        const uint8_t* data,
        size_t len,
        uint64_t fallback_tai_ns,
        CameraPose6DoF& out_pose
    );

    static bool decodeJson(
        const char* json_str,
        size_t len,
        uint64_t fallback_tai_ns,
        CameraPose6DoF& out_pose
    );

    // Encoders for diagnostics & unit testing
    static std::vector<uint8_t> encodeFreeDD1_29B(const CameraPose6DoF& pose);
    static std::vector<uint8_t> encodeFreeDD2_41B(const CameraPose6DoF& pose);

    static glm::dquat eulerDegToQuat(double pitch_deg, double yaw_deg, double roll_deg);
    static void quatToEulerDeg(const glm::dquat& q, double& pitch_deg, double& yaw_deg, double& roll_deg);
};

} // namespace abuxr
