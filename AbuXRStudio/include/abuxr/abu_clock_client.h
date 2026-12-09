#pragma once

#include "abuxr/types.h"
#include <cstdint>
#include <mutex>
#include <string>

namespace abuxr {

class AbuClockClient {
public:
    AbuClockClient() = default;
    ~AbuClockClient();

    AbuClockClient(const AbuClockClient&) = delete;
    AbuClockClient& operator=(const AbuClockClient&) = delete;

    bool initialize(uint32_t fps_num = 24, uint32_t fps_den = 1, bool drop_frame = false);
    void shutdown();

    void setFrameRate(uint32_t fps_num, uint32_t fps_den, bool drop_frame = false);

    uint64_t nowTaiNs() const;
    TimecodeSMPTE nowSnapshot() const;
    TimecodeSMPTE synthesizeFromTaiNs(uint64_t tai_ns) const;

    // Sleeps until the next frame boundary using hybrid sleep + spin-wait
    TimecodeSMPTE waitNextFrameBoundary();

    bool isNativeDllLoaded() const { return dll_loaded_; }
    std::string lockSourceName() const {
        return dll_loaded_ ? "ABU_CLOCK_DLL" : "QPC_MASTER_FALLBACK";
    }

    uint32_t fpsNum() const { return fps_num_; }
    uint32_t fpsDen() const { return fps_den_; }
    bool dropFrame() const { return drop_frame_; }

    static uint32_t encodeBcd(uint8_t h, uint8_t m, uint8_t s, uint8_t f, bool df);
    static void decodeBcd(uint32_t bcd, uint8_t& h, uint8_t& m, uint8_t& s, uint8_t& f, bool& df);

private:
    TimecodeSMPTE synthesizeFallback(uint64_t tai_ns) const;
    void recreateNativeHandle();

    mutable std::mutex mutex_;
    void* dll_module_ = nullptr;
    void* native_handle_ = nullptr;
    bool dll_loaded_ = false;

    uint32_t fps_num_ = 24;
    uint32_t fps_den_ = 1;
    bool drop_frame_ = false;

    uint64_t qpc_freq_ = 1;
    uint64_t anchor_qpc_ = 0;
    uint64_t anchor_tai_ns_ = 0;
    uint64_t last_waited_frame_idx_ = 0;

    // Resolved FFI function pointers
    void* fn_create_ = nullptr;
    void* fn_destroy_ = nullptr;
    void* fn_now_tai_ns_ = nullptr;
    void* fn_synthesize_now_ = nullptr;
    void* fn_wait_next_ = nullptr;
};

} // namespace abuxr
