#include "abuxr/tracking_protocol.h"
#include "abuxr/abu_clock_client.h"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace abuxr {

namespace {

constexpr uint64_t kTaiUtcOffsetNs = 37ULL * 1000000000ULL;

int32_t unpackFreeD24(uint8_t b0, uint8_t b1, uint8_t b2) {
    int32_t val = (static_cast<int32_t>(b0) << 16) |
                  (static_cast<int32_t>(b1) << 8) |
                  static_cast<int32_t>(b2);
    if (val & 0x800000) {
        val -= 0x1000000;
    }
    return val;
}

void packFreeD24(double val, uint8_t out[3]) {
    int64_t ival = static_cast<int64_t>(std::llround(val));
    if (ival < 0) ival += 0x1000000LL;
    const uint32_t u = static_cast<uint32_t>(ival) & 0xFFFFFFU;
    out[0] = static_cast<uint8_t>((u >> 16) & 0xFFU);
    out[1] = static_cast<uint8_t>((u >> 8) & 0xFFU);
    out[2] = static_cast<uint8_t>(u & 0xFFU);
}

uint32_t readU32BE(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

uint64_t readU64BE(const uint8_t* p) {
    return (static_cast<uint64_t>(readU32BE(p)) << 32) |
           static_cast<uint64_t>(readU32BE(p + 4));
}

void writeU32BE(uint32_t v, uint8_t* p) {
    p[0] = static_cast<uint8_t>((v >> 24) & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[3] = static_cast<uint8_t>(v & 0xFF);
}

void writeU64BE(uint64_t v, uint8_t* p) {
    writeU32BE(static_cast<uint32_t>(v >> 32), p);
    writeU32BE(static_cast<uint32_t>(v & 0xFFFFFFFFULL), p + 4);
}

uint8_t computeFreeDChecksum(const uint8_t* data28) {
    uint32_t sum = 0;
    for (int i = 0; i < 28; ++i) {
        sum += data28[i];
    }
    return static_cast<uint8_t>((0x40U - (sum & 0xFFU)) & 0xFFU);
}

} // namespace

glm::dquat TrackingProtocol::eulerDegToQuat(double pitch_deg, double yaw_deg, double roll_deg) {
    const double rx = glm::radians(pitch_deg);
    const double ry = glm::radians(yaw_deg);
    const double rz = glm::radians(roll_deg);
    // Intrinsic YXZ (yaw around Y, pitch around X, roll around Z)
    const glm::dquat qy = glm::angleAxis(ry, glm::dvec3(0.0, 1.0, 0.0));
    const glm::dquat qx = glm::angleAxis(rx, glm::dvec3(1.0, 0.0, 0.0));
    const glm::dquat qz = glm::angleAxis(rz, glm::dvec3(0.0, 0.0, 1.0));
    return glm::normalize(qy * qx * qz);
}

void TrackingProtocol::quatToEulerDeg(const glm::dquat& q_in, double& pitch_deg, double& yaw_deg, double& roll_deg) {
    const glm::dquat q = glm::normalize(q_in);
    const glm::dmat3 m = glm::mat3_cast(q);
    // Extract intrinsic YXZ Euler angles matching qy * qx * qz
    const double sin_x = std::clamp(-m[2][1], -1.0, 1.0);
    const double rx = std::asin(sin_x);
    double ry = 0.0;
    double rz = 0.0;
    if (std::abs(std::cos(rx)) > 1e-6) {
        ry = std::atan2(m[2][0], m[2][2]);
        rz = std::atan2(m[0][1], m[1][1]);
    } else {
        ry = std::atan2(-m[0][2], m[0][0]);
        rz = 0.0;
    }
    pitch_deg = glm::degrees(rx);
    yaw_deg = glm::degrees(ry);
    roll_deg = glm::degrees(rz);
}

bool TrackingProtocol::decodePacket(
    const uint8_t* data,
    size_t len,
    uint64_t fallback_tai_ns,
    CameraPose6DoF& out_pose
) {
    if (!data || len == 0) return false;

    if (data[0] == 0xD1 || data[0] == 0xD2) {
        return decodeFreeD(data, len, fallback_tai_ns, out_pose);
    }

    if (len > 17 && data[0] == 'O' && data[1] == 'T' && data[2] == 'r' && data[3] == 'k') {
        const uint32_t payload_len = readU32BE(data + 9);
        const size_t safe_len = std::min<size_t>(len - 17, payload_len);
        if (safe_len == 0) return false;
        return decodeJson(reinterpret_cast<const char*>(data + 17), safe_len, fallback_tai_ns, out_pose);
    }

    // Attempt UTF-8 JSON (LiveLink JSON or raw OpenTrackIO JSON)
    if (data[0] == '{' || data[0] == ' ' || data[0] == '\n' || data[0] == '\r' || data[0] == '\t') {
        return decodeJson(reinterpret_cast<const char*>(data), len, fallback_tai_ns, out_pose);
    }

    return false;
}

bool TrackingProtocol::decodeFreeD(
    const uint8_t* data,
    size_t len,
    uint64_t fallback_tai_ns,
    CameraPose6DoF& out_pose
) {
    if (!data || len < 29 || (data[0] != 0xD1 && data[0] != 0xD2)) {
        return false;
    }

    const uint8_t expected_chk = computeFreeDChecksum(data);
    if (data[28] != expected_chk) {
        return false;
    }

    CameraPose6DoF pose{};
    pose.camera_id = data[1];
    pose.pitch_deg = static_cast<double>(unpackFreeD24(data[2], data[3], data[4])) / 32768.0;
    pose.yaw_deg = static_cast<double>(unpackFreeD24(data[5], data[6], data[7])) / 32768.0;
    pose.roll_deg = static_cast<double>(unpackFreeD24(data[8], data[9], data[10])) / 32768.0;
    pose.orientation = eulerDegToQuat(pose.pitch_deg, pose.yaw_deg, pose.roll_deg);

    const double pz_m = static_cast<double>(unpackFreeD24(data[11], data[12], data[13])) / (1000.0 * 64.0);
    const double px_m = static_cast<double>(unpackFreeD24(data[14], data[15], data[16])) / (1000.0 * 64.0);
    const double py_m = static_cast<double>(unpackFreeD24(data[17], data[18], data[19])) / (1000.0 * 64.0);
    pose.position_m = glm::dvec3(px_m, py_m, pz_m);

    const int32_t zoom_raw = unpackFreeD24(data[20], data[21], data[22]);
    const int32_t focus_raw = unpackFreeD24(data[23], data[24], data[25]);
    pose.focal_length_mm = (zoom_raw > 0) ? (static_cast<double>(zoom_raw) / 100.0) : 35.0;
    pose.focus_distance_m = (focus_raw > 0) ? (static_cast<double>(focus_raw) / 1000.0) : 3.0;
    pose.zoom_norm = std::clamp(static_cast<double>(zoom_raw) / 16777215.0, 0.0, 1.0);

    if (data[0] == 0xD2 && len >= 41) {
        pose.bcd_timecode = readU32BE(data + 29);
        pose.tai_ns = readU64BE(data + 33);
        pose.protocol = TrackingProtocolKind::FreeD_TC_D2_41B;
    } else if (len >= 37) {
        const int64_t utc_ms = static_cast<int64_t>(readU64BE(data + 29));
        pose.tai_ns = (utc_ms > 0)
            ? (static_cast<uint64_t>(utc_ms) * 1000000ULL + kTaiUtcOffsetNs)
            : fallback_tai_ns;
        pose.protocol = TrackingProtocolKind::FreeD_D1_37B;
    } else {
        pose.tai_ns = fallback_tai_ns;
        pose.protocol = TrackingProtocolKind::FreeD_D1_29B;
    }

    pose.valid = true;
    out_pose = pose;
    return true;
}

bool TrackingProtocol::decodeJson(
    const char* json_str,
    size_t len,
    uint64_t fallback_tai_ns,
    CameraPose6DoF& out_pose
) {
    if (!json_str || len == 0) return false;
    try {
        const auto j = nlohmann::json::parse(json_str, json_str + len);
        if (!j.is_object()) return false;

        CameraPose6DoF pose{};
        pose.tai_ns = fallback_tai_ns;

        // OpenTrackIO schema ("transforms" array)
        if (j.contains("transforms") && j["transforms"].is_array() && !j["transforms"].empty()) {
            const auto& t0 = j["transforms"][0];
            if (t0.contains("translation") && t0["translation"].is_object()) {
                const auto& tr = t0["translation"];
                pose.position_m.x = tr.value("x", 0.0);
                pose.position_m.y = tr.value("y", 0.0);
                pose.position_m.z = tr.value("z", 0.0);
            }
            if (t0.contains("rotation") && t0["rotation"].is_object()) {
                const auto& rot = t0["rotation"];
                pose.pitch_deg = rot.value("pitch", 0.0);
                pose.yaw_deg = rot.value("yaw", 0.0);
                pose.roll_deg = rot.value("roll", 0.0);
                pose.orientation = eulerDegToQuat(pose.pitch_deg, pose.yaw_deg, pose.roll_deg);
            }
            if (j.contains("lens") && j["lens"].is_object()) {
                const auto& lens = j["lens"];
                pose.focal_length_mm = lens.value("focalLength", 35.0);
                pose.focus_distance_m = lens.value("focusDistance", 3.0);
                pose.k1 = lens.value("k1", 0.0);
                pose.k2 = lens.value("k2", 0.0);
            }
            if (j.contains("timing") && j["timing"].is_object()) {
                const auto& tim = j["timing"];
                if (tim.contains("taiNsStr") && tim["taiNsStr"].is_string()) {
                    pose.tai_ns = std::stoull(tim["taiNsStr"].get<std::string>());
                } else if (tim.contains("taiNs") && tim["taiNs"].is_number_unsigned()) {
                    pose.tai_ns = tim["taiNs"].get<uint64_t>();
                }
                pose.bcd_timecode = tim.value("bcdTimecode", 0U);
            }
            pose.protocol = TrackingProtocolKind::OpenTrackIO;
            pose.valid = true;
            out_pose = pose;
            return true;
        }

        // Enriched LiveLink JSON schema ("translation": [x,y,z], "rotation": [pitch,yaw,roll])
        if (j.contains("translation") && j["translation"].is_array() && j["translation"].size() >= 3 &&
            j.contains("rotation") && j["rotation"].is_array() && j["rotation"].size() >= 3) {
            pose.position_m.x = j["translation"][0].get<double>();
            pose.position_m.y = j["translation"][1].get<double>();
            pose.position_m.z = j["translation"][2].get<double>();
            pose.pitch_deg = j["rotation"][0].get<double>();
            pose.yaw_deg = j["rotation"][1].get<double>();
            pose.roll_deg = j["rotation"][2].get<double>();
            pose.orientation = eulerDegToQuat(pose.pitch_deg, pose.yaw_deg, pose.roll_deg);

            pose.camera_id = static_cast<uint8_t>(j.value("cameraId", 1));
            pose.focal_length_mm = j.value("focalLength", 35.0);
            pose.focus_distance_m = j.value("focusDistance", 3.0);
            pose.k1 = j.value("k1", 0.0);
            pose.k2 = j.value("k2", 0.0);

            if (j.contains("taiNsStr") && j["taiNsStr"].is_string()) {
                pose.tai_ns = std::stoull(j["taiNsStr"].get<std::string>());
            } else if (j.contains("taiNs") && j["taiNs"].is_number_unsigned()) {
                pose.tai_ns = j["taiNs"].get<uint64_t>();
            }
            pose.bcd_timecode = j.value("bcdTimecode", 0U);
            pose.protocol = TrackingProtocolKind::LiveLink_JSON;
            pose.valid = true;
            out_pose = pose;
            return true;
        }
    } catch (...) {
        return false;
    }
    return false;
}

std::vector<uint8_t> TrackingProtocol::encodeFreeDD1_29B(const CameraPose6DoF& pose) {
    std::vector<uint8_t> pkt(29, 0);
    pkt[0] = 0xD1;
    pkt[1] = pose.camera_id;
    packFreeD24(pose.pitch_deg * 32768.0, &pkt[2]);
    packFreeD24(pose.yaw_deg * 32768.0, &pkt[5]);
    packFreeD24(pose.roll_deg * 32768.0, &pkt[8]);
    packFreeD24(pose.position_m.z * 1000.0 * 64.0, &pkt[11]);
    packFreeD24(pose.position_m.x * 1000.0 * 64.0, &pkt[14]);
    packFreeD24(pose.position_m.y * 1000.0 * 64.0, &pkt[17]);
    packFreeD24(pose.focal_length_mm * 100.0, &pkt[20]);
    packFreeD24(pose.focus_distance_m * 1000.0, &pkt[23]);
    pkt[26] = 0;
    pkt[27] = 0;
    pkt[28] = computeFreeDChecksum(pkt.data());
    return pkt;
}

std::vector<uint8_t> TrackingProtocol::encodeFreeDD2_41B(const CameraPose6DoF& pose) {
    std::vector<uint8_t> pkt = encodeFreeDD1_29B(pose);
    pkt[0] = 0xD2;
    pkt[28] = computeFreeDChecksum(pkt.data());
    pkt.resize(41, 0);
    writeU32BE(pose.bcd_timecode, &pkt[29]);
    writeU64BE(pose.tai_ns, &pkt[33]);
    return pkt;
}

} // namespace abuxr
