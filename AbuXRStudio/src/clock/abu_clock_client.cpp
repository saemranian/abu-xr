#include "abuxr/abu_clock_client.h"

#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>

namespace abuxr {

namespace {

#pragma pack(push, 1)
struct AbuClockCFrameSnapshotFFI {
    uint64_t tai_ns;
    uint64_t frame_index;
    double phase;
    uint64_t sleep_until_next_frame_ns;
    uint32_t bcd_timecode;
    uint8_t hours;
    uint8_t minutes;
    uint8_t seconds;
    uint8_t frames;
    uint8_t drop_frame;
};
#pragma pack(pop)

using FnCreate = void* (*)(uint64_t, uint32_t, uint32_t, bool);
using FnDestroy = void (*)(void*);
using FnNowTaiNs = uint64_t (*)(const void*);
using FnSynthesizeNow = bool (*)(const void*, AbuClockCFrameSnapshotFFI*);
using FnWaitNext = bool (*)(const void*, AbuClockCFrameSnapshotFFI*);

constexpr uint64_t kTaiUtcOffsetNs = 37ULL * 1000000000ULL;

uint64_t currentUtcNs() {
    FILETIME ft{};
    GetSystemTimePreciseAsFileTime(&ft);
    ULARGE_INTEGER uli{};
    uli.LowPart = ft.dwLowDateTime;
    uli.HighPart = ft.dwHighDateTime;
    // Windows FILETIME epoch is 1601-01-01; Unix epoch 1970-01-01 is 11644473600s later
    constexpr uint64_t kWinToUnix100Ns = 116444736000000000ULL;
    const uint64_t unix_100ns = (uli.QuadPart > kWinToUnix100Ns) ? (uli.QuadPart - kWinToUnix100Ns) : 0ULL;
    return unix_100ns * 100ULL;
}

uint64_t queryQpc() {
    LARGE_INTEGER li{};
    QueryPerformanceCounter(&li);
    return static_cast<uint64_t>(li.QuadPart);
}

uint64_t queryQpcFreq() {
    LARGE_INTEGER li{};
    QueryPerformanceFrequency(&li);
    return static_cast<uint64_t>(li.QuadPart > 0 ? li.QuadPart : 1);
}

} // namespace

AbuClockClient::~AbuClockClient() {
    shutdown();
}

bool AbuClockClient::initialize(uint32_t fps_num, uint32_t fps_den, bool drop_frame) {
    std::lock_guard<std::mutex> lock(mutex_);
    fps_num_ = std::max<uint32_t>(1, fps_num);
    fps_den_ = std::max<uint32_t>(1, fps_den);
    drop_frame_ = drop_frame;

    qpc_freq_ = queryQpcFreq();
    anchor_qpc_ = queryQpc();
    anchor_tai_ns_ = currentUtcNs() + kTaiUtcOffsetNs;

    // Attempt to load native abuclock.dll
    const char* candidates[] = {
        "abuclock.dll",
        "C:\\Users\\USer\\Documents\\antigravity\\abu-clock\\target\\release\\abuclock.dll"
    };

    for (const char* path : candidates) {
        HMODULE mod = LoadLibraryA(path);
        if (!mod) continue;

        auto f_create = reinterpret_cast<void*>(GetProcAddress(mod, "abu_clock_create"));
        auto f_destroy = reinterpret_cast<void*>(GetProcAddress(mod, "abu_clock_destroy"));
        auto f_now = reinterpret_cast<void*>(GetProcAddress(mod, "abu_clock_now_tai_ns"));
        auto f_synth = reinterpret_cast<void*>(GetProcAddress(mod, "abu_clock_synthesize_now"));
        auto f_wait = reinterpret_cast<void*>(GetProcAddress(mod, "abu_clock_wait_next_timestep"));

        if (f_create && f_destroy && f_now && f_synth && f_wait) {
            dll_module_ = mod;
            fn_create_ = f_create;
            fn_destroy_ = f_destroy;
            fn_now_tai_ns_ = f_now;
            fn_synthesize_now_ = f_synth;
            fn_wait_next_ = f_wait;
            dll_loaded_ = true;
            recreateNativeHandle();
            break;
        }
        FreeLibrary(mod);
    }

    last_waited_frame_idx_ = 0;
    return true;
}

void AbuClockClient::shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (native_handle_ && fn_destroy_) {
        reinterpret_cast<FnDestroy>(fn_destroy_)(native_handle_);
        native_handle_ = nullptr;
    }
    if (dll_module_) {
        FreeLibrary(static_cast<HMODULE>(dll_module_));
        dll_module_ = nullptr;
    }
    dll_loaded_ = false;
    fn_create_ = nullptr;
    fn_destroy_ = nullptr;
    fn_now_tai_ns_ = nullptr;
    fn_synthesize_now_ = nullptr;
    fn_wait_next_ = nullptr;
}

void AbuClockClient::recreateNativeHandle() {
    if (!dll_loaded_ || !fn_create_) return;
    if (native_handle_ && fn_destroy_) {
        reinterpret_cast<FnDestroy>(fn_destroy_)(native_handle_);
        native_handle_ = nullptr;
    }
    native_handle_ = reinterpret_cast<FnCreate>(fn_create_)(
        anchor_tai_ns_, fps_num_, fps_den_, drop_frame_);
}

void AbuClockClient::setFrameRate(uint32_t fps_num, uint32_t fps_den, bool drop_frame) {
    std::lock_guard<std::mutex> lock(mutex_);
    fps_num_ = std::max<uint32_t>(1, fps_num);
    fps_den_ = std::max<uint32_t>(1, fps_den);
    drop_frame_ = drop_frame;
    recreateNativeHandle();
}

uint64_t AbuClockClient::nowTaiNs() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (dll_loaded_ && native_handle_ && fn_now_tai_ns_) {
        return reinterpret_cast<FnNowTaiNs>(fn_now_tai_ns_)(native_handle_);
    }
    const uint64_t dt_qpc = queryQpc() - anchor_qpc_;
    // Compute (dt_qpc * 1e9) / qpc_freq_ avoiding overflow via 128-bit or split math
    const uint64_t sec = dt_qpc / qpc_freq_;
    const uint64_t rem = dt_qpc % qpc_freq_;
    const uint64_t dt_ns = sec * 1000000000ULL + (rem * 1000000000ULL) / qpc_freq_;
    return anchor_tai_ns_ + dt_ns;
}

TimecodeSMPTE AbuClockClient::nowSnapshot() const {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (dll_loaded_ && native_handle_ && fn_synthesize_now_) {
            AbuClockCFrameSnapshotFFI ffi{};
            if (reinterpret_cast<FnSynthesizeNow>(fn_synthesize_now_)(native_handle_, &ffi)) {
                TimecodeSMPTE tc{};
                tc.tai_ns = ffi.tai_ns;
                tc.frame_index = ffi.frame_index;
                tc.subframe_phase = ffi.phase;
                tc.bcd_timecode = ffi.bcd_timecode;
                tc.hours = ffi.hours;
                tc.minutes = ffi.minutes;
                tc.seconds = ffi.seconds;
                tc.frames = ffi.frames;
                tc.drop_frame = ffi.drop_frame != 0;
                tc.fps_num = fps_num_;
                tc.fps_den = fps_den_;
                return tc;
            }
        }
    }
    return synthesizeFallback(nowTaiNs());
}

TimecodeSMPTE AbuClockClient::synthesizeFromTaiNs(uint64_t tai_ns) const {
    return synthesizeFallback(tai_ns);
}

TimecodeSMPTE AbuClockClient::waitNextFrameBoundary() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (dll_loaded_ && native_handle_ && fn_wait_next_) {
            AbuClockCFrameSnapshotFFI ffi{};
            if (reinterpret_cast<FnWaitNext>(fn_wait_next_)(native_handle_, &ffi)) {
                TimecodeSMPTE tc{};
                tc.tai_ns = ffi.tai_ns;
                tc.frame_index = ffi.frame_index;
                tc.subframe_phase = ffi.phase;
                tc.bcd_timecode = ffi.bcd_timecode;
                tc.hours = ffi.hours;
                tc.minutes = ffi.minutes;
                tc.seconds = ffi.seconds;
                tc.frames = ffi.frames;
                tc.drop_frame = ffi.drop_frame != 0;
                tc.fps_num = fps_num_;
                tc.fps_den = fps_den_;
                return tc;
            }
        }
    }

    // Precision QPC hybrid sleep + spin-wait to next 24fps (or configured fps) frame boundary
    const double frame_dur_ns = (1e9 * static_cast<double>(fps_den_)) / static_cast<double>(fps_num_);
    const uint64_t now_ns = nowTaiNs();
    const uint64_t cur_idx = static_cast<uint64_t>(static_cast<double>(now_ns) / frame_dur_ns);
    const uint64_t target_idx = std::max(cur_idx + 1, last_waited_frame_idx_ + 1);
    const uint64_t target_tai_ns = static_cast<uint64_t>(static_cast<double>(target_idx) * frame_dur_ns);

    while (true) {
        const uint64_t cur = nowTaiNs();
        if (cur >= target_tai_ns) break;
        const uint64_t rem_ns = target_tai_ns - cur;
        if (rem_ns > 2500000ULL) {
            std::this_thread::sleep_for(std::chrono::nanoseconds(rem_ns - 1500000ULL));
        } else {
            YieldProcessor();
        }
    }

    last_waited_frame_idx_ = target_idx;
    return synthesizeFallback(nowTaiNs());
}

TimecodeSMPTE AbuClockClient::synthesizeFallback(uint64_t tai_ns) const {
    TimecodeSMPTE tc{};
    tc.tai_ns = tai_ns;
    tc.fps_num = fps_num_;
    tc.fps_den = fps_den_;
    tc.drop_frame = drop_frame_;

    const double fps = static_cast<double>(fps_num_) / static_cast<double>(fps_den_);
    const double tai_sec = static_cast<double>(tai_ns) * 1e-9;
    const double exact_frames = tai_sec * fps;
    const uint64_t total_frames = static_cast<uint64_t>(exact_frames);
    tc.frame_index = total_frames;
    tc.subframe_phase = exact_frames - static_cast<double>(total_frames);

    const uint32_t nominal_fps = std::max<uint32_t>(1, (fps_num_ + fps_den_ / 2) / fps_den_);
    const uint64_t frames_per_day = static_cast<uint64_t>(nominal_fps) * 86400ULL;
    const uint64_t day_frames = total_frames % frames_per_day;

    const uint64_t total_seconds = day_frames / nominal_fps;
    tc.frames = static_cast<uint8_t>(day_frames % nominal_fps);
    tc.seconds = static_cast<uint8_t>(total_seconds % 60ULL);
    tc.minutes = static_cast<uint8_t>((total_seconds / 60ULL) % 60ULL);
    tc.hours = static_cast<uint8_t>((total_seconds / 3600ULL) % 24ULL);
    tc.bcd_timecode = encodeBcd(tc.hours, tc.minutes, tc.seconds, tc.frames, tc.drop_frame);
    return tc;
}

uint32_t AbuClockClient::encodeBcd(uint8_t h, uint8_t m, uint8_t s, uint8_t f, bool df) {
    auto bcdByte = [](uint8_t v) -> uint32_t {
        return static_cast<uint32_t>(((v / 10) << 4) | (v % 10));
    };
    uint32_t b_h = bcdByte(h % 24);
    uint32_t b_m = bcdByte(m % 60);
    uint32_t b_s = bcdByte(s % 60);
    uint32_t b_f = bcdByte(f % 100);
    if (df) b_f |= 0x40U; // SMPTE ST 12-1 drop-frame bit
    return (b_h << 24) | (b_m << 16) | (b_s << 8) | b_f;
}

void AbuClockClient::decodeBcd(uint32_t bcd, uint8_t& h, uint8_t& m, uint8_t& s, uint8_t& f, bool& df) {
    auto fromBcd = [](uint8_t b) -> uint8_t {
        return static_cast<uint8_t>(((b >> 4) & 0x0F) * 10 + (b & 0x0F));
    };
    const uint8_t bh = static_cast<uint8_t>((bcd >> 24) & 0x3F);
    const uint8_t bm = static_cast<uint8_t>((bcd >> 16) & 0x7F);
    const uint8_t bs = static_cast<uint8_t>((bcd >> 8) & 0x7F);
    const uint8_t bf_raw = static_cast<uint8_t>(bcd & 0xFF);
    df = (bf_raw & 0x40) != 0;
    h = fromBcd(bh);
    m = fromBcd(bm);
    s = fromBcd(bs);
    f = fromBcd(static_cast<uint8_t>(bf_raw & 0x3F));
}

} // namespace abuxr
