#include "abuxr/abu_clock_client.h"
#include "abuxr/pose_ring_buffer.h"
#include "abuxr/tracking_protocol.h"

#include <cmath>
#include <iostream>
#include <string>
#include <vector>

using namespace abuxr;

namespace {

bool approx(double a, double b, double tol = 1e-3) {
    return std::abs(a - b) <= tol;
}

} // namespace

int main() {
    // 1. Test AbuClockClient + 24fps BCD encode/decode
    AbuClockClient clock;
    if (!clock.initialize(24, 1, false)) {
        std::cerr << "[FAIL] AbuClockClient::initialize failed\n";
        return 1;
    }

    const uint32_t bcd = AbuClockClient::encodeBcd(14, 37, 52, 19, false);
    uint8_t h = 0, m = 0, s = 0, f = 0;
    bool df = true;
    AbuClockClient::decodeBcd(bcd, h, m, s, f, df);
    if (h != 14 || m != 37 || s != 52 || f != 19 || df) {
        std::cerr << "[FAIL] BCD roundtrip mismatch\n";
        return 2;
    }

    // 2. Test 29B FreeD 0xD1 encode/decode + checksum validation
    CameraPose6DoF src{};
    src.camera_id = 3;
    src.position_m = glm::dvec3(-1.25, 1.85, 4.50);
    src.pitch_deg = -12.5;
    src.yaw_deg = 42.25;
    src.roll_deg = 3.75;
    src.focal_length_mm = 50.0;
    src.focus_distance_m = 4.2;
    src.tai_ns = 1765270000123456789ULL;
    src.bcd_timecode = bcd;

    auto pkt29 = TrackingProtocol::encodeFreeDD1_29B(src);
    if (pkt29.size() != 29) return 3;

    CameraPose6DoF dec29{};
    if (!TrackingProtocol::decodePacket(pkt29.data(), pkt29.size(), src.tai_ns, dec29)) {
        std::cerr << "[FAIL] Failed to decode valid 29B FreeD packet\n";
        return 4;
    }
    if (dec29.protocol != TrackingProtocolKind::FreeD_D1_29B ||
        dec29.camera_id != 3 ||
        !approx(dec29.position_m.x, src.position_m.x, 1e-3) ||
        !approx(dec29.position_m.y, src.position_m.y, 1e-3) ||
        !approx(dec29.position_m.z, src.position_m.z, 1e-3) ||
        !approx(dec29.pitch_deg, src.pitch_deg, 1e-3) ||
        !approx(dec29.yaw_deg, src.yaw_deg, 1e-3) ||
        !approx(dec29.roll_deg, src.roll_deg, 1e-3)) {
        std::cerr << "[FAIL] 29B FreeD decoded values out of tolerance\n";
        return 5;
    }

    // Corrupt checksum and verify rejection
    pkt29[28] ^= 0x01;
    if (TrackingProtocol::decodePacket(pkt29.data(), pkt29.size(), src.tai_ns, dec29)) {
        std::cerr << "[FAIL] Corrupted FreeD checksum was accepted\n";
        return 6;
    }

    // 3. Test 41B FreeD-TC 0xD2 encode/decode
    auto pkt41 = TrackingProtocol::encodeFreeDD2_41B(src);
    CameraPose6DoF dec41{};
    if (!TrackingProtocol::decodePacket(pkt41.data(), pkt41.size(), 0, dec41)) {
        std::cerr << "[FAIL] Failed to decode 41B FreeD-TC 0xD2\n";
        return 7;
    }
    if (dec41.protocol != TrackingProtocolKind::FreeD_TC_D2_41B ||
        dec41.tai_ns != src.tai_ns ||
        dec41.bcd_timecode != src.bcd_timecode) {
        std::cerr << "[FAIL] 41B FreeD-TC timing mismatch\n";
        return 8;
    }

    // 4. Test Enriched LiveLink JSON & OpenTrackIO ("OTrk")
    const std::string ll_json = R"({"translation":[1.2,1.6,-3.5],"rotation":[-5.0,15.0,1.0],"focalLength":28.0,"k1":-0.04,"taiNsStr":"1765270001000000000","bcdTimecode":337334272})";
    CameraPose6DoF dec_ll{};
    if (!TrackingProtocol::decodePacket(reinterpret_cast<const uint8_t*>(ll_json.data()), ll_json.size(), 0, dec_ll) ||
        dec_ll.protocol != TrackingProtocolKind::LiveLink_JSON ||
        !approx(dec_ll.focal_length_mm, 28.0, 1e-4) ||
        dec_ll.tai_ns != 1765270001000000000ULL) {
        std::cerr << "[FAIL] LiveLink JSON decode failed\n";
        return 9;
    }

    const std::string otrk_json = R"({"transforms":[{"translation":{"x":0.5,"y":1.7,"z":2.2},"rotation":{"pitch":2.0,"yaw":-10.0,"roll":0.5}}],"lens":{"focalLength":40.0,"focusDistance":2.5,"k1":-0.02},"timing":{"taiNsStr":"1765270002000000000","bcdTimecode":337334273}})";
    std::vector<uint8_t> otrk_pkt(17 + otrk_json.size(), 0);
    otrk_pkt[0] = 'O'; otrk_pkt[1] = 'T'; otrk_pkt[2] = 'r'; otrk_pkt[3] = 'k';
    const uint32_t plen = static_cast<uint32_t>(otrk_json.size());
    otrk_pkt[9]  = static_cast<uint8_t>((plen >> 24) & 0xFF);
    otrk_pkt[10] = static_cast<uint8_t>((plen >> 16) & 0xFF);
    otrk_pkt[11] = static_cast<uint8_t>((plen >> 8) & 0xFF);
    otrk_pkt[12] = static_cast<uint8_t>(plen & 0xFF);
    std::copy(otrk_json.begin(), otrk_json.end(), otrk_pkt.begin() + 17);

    CameraPose6DoF dec_otrk{};
    if (!TrackingProtocol::decodePacket(otrk_pkt.data(), otrk_pkt.size(), 0, dec_otrk) ||
        dec_otrk.protocol != TrackingProtocolKind::OpenTrackIO ||
        !approx(dec_otrk.position_m.z, 2.2, 1e-4) ||
        !approx(dec_otrk.yaw_deg, -10.0, 1e-4)) {
        std::cerr << "[FAIL] OpenTrackIO OTrk decode failed\n";
        return 10;
    }

    // 5. Test PoseRingBuffer Quaternion SLERP & Delay Offset
    PoseRingBuffer ring(64);
    CameraPose6DoF p0{};
    p0.valid = true;
    p0.tai_ns = 1000000000ULL;
    p0.position_m = glm::dvec3(0.0, 1.0, 2.0);
    p0.yaw_deg = 0.0;
    p0.orientation = TrackingProtocol::eulerDegToQuat(0.0, 0.0, 0.0);

    CameraPose6DoF p1{};
    p1.valid = true;
    p1.tai_ns = 1040000000ULL; // +40ms
    p1.position_m = glm::dvec3(2.0, 1.0, 2.0);
    p1.yaw_deg = 90.0;
    p1.orientation = TrackingProtocol::eulerDegToQuat(0.0, 90.0, 0.0);

    ring.push(p0);
    ring.push(p1);

    CameraPose6DoF mid{};
    // Query at 1030ms with 10ms delay -> effective query 1020ms (exact midpoint = 50% SLERP)
    if (!ring.sampleAtTai(1030000000ULL, 10.0, mid)) {
        std::cerr << "[FAIL] PoseRingBuffer::sampleAtTai failed\n";
        return 11;
    }
    if (!approx(mid.position_m.x, 1.0, 1e-4) || !approx(mid.yaw_deg, 45.0, 1e-3)) {
        std::cerr << "[FAIL] SLERP midpoint mismatch: x=" << mid.position_m.x
                  << " yaw=" << mid.yaw_deg << "\n";
        return 12;
    }

    std::cout << "[PASS] All AbuClock + FreeD 29B/41B + LiveLink + OpenTrackIO + SLERP tests passed.\n";
    return 0;
}
