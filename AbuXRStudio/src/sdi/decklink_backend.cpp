#include "abuxr/sdi_device.h"

#include <windows.h>

#if ABUXR_HAS_DECKLINK_SDK
#include "DeckLinkAPI_h.h"
#include <comdef.h>
#endif

namespace abuxr {

DeckLinkBackend::DeckLinkBackend(AbuClockClient& clock)
    : clock_(clock) {
    status_.backend_name = "Blackmagic DeckLink 8K Pro";
    status_.device_model = "Not Probed";
    status_.hardware_detected = probeDeckLinkHardware(status_.device_model);
    if (!isSdkCompiled()) {
        status_.last_error = "Built without ABUXR_DECKLINK_SDK_DIR (set env var to enable 12G-SDI capture)";
    }
}

DeckLinkBackend::~DeckLinkBackend() {
    stop();
}

bool DeckLinkBackend::isSdkCompiled() {
    return ABUXR_HAS_DECKLINK_SDK != 0;
}

bool DeckLinkBackend::probeDeckLinkHardware(std::string& out_model_name) {
#if ABUXR_HAS_DECKLINK_SDK
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IDeckLinkIterator* iterator = nullptr;
    hr = CoCreateInstance(CLSID_CDeckLinkIterator, nullptr, CLSCTX_ALL,
                          IID_IDeckLinkIterator, reinterpret_cast<void**>(&iterator));
    if (FAILED(hr) || !iterator) {
        out_model_name = "DeckLink Driver Not Installed";
        return false;
    }

    IDeckLink* decklink = nullptr;
    bool found = false;
    if (iterator->Next(&decklink) == S_OK && decklink) {
        BSTR model_bstr = nullptr;
        if (decklink->GetModelName(&model_bstr) == S_OK && model_bstr) {
            _bstr_t conv(model_bstr, false);
            out_model_name = static_cast<const char*>(conv);
            found = true;
        } else {
            out_model_name = "Blackmagic DeckLink Device";
            found = true;
        }
        decklink->Release();
    } else {
        out_model_name = "No DeckLink Card Detected";
    }
    iterator->Release();
    return found;
#else
    // Check if Blackmagic Desktop Video runtime DLL is present on this workstation
    HMODULE mod = LoadLibraryA("DeckLinkAPI64.dll");
    if (mod) {
        FreeLibrary(mod);
        out_model_name = "DeckLink Runtime Detected (SDK headers needed for capture)";
        return true;
    }
    out_model_name = "No DeckLink Driver / SDK Configured";
    return false;
#endif
}

bool DeckLinkBackend::start(uint32_t width, uint32_t height, uint32_t fps_num, uint32_t fps_den) {
    status_.width = width;
    status_.height = height;
    status_.target_fps = static_cast<double>(fps_num) / static_cast<double>(fps_den);
    status_.video_mode_label = (fps_den == 1001) ? "4K UHD 2160p23.976" : "4K UHD 2160p24";

#if ABUXR_HAS_DECKLINK_SDK
    // Full DeckLink 12G-SDI 4K24 capture + GPUDirect DMA callback wiring activates here
    // once DeckLink SDK headers are supplied on PC-2.
    status_.active = false;
    status_.last_error = "DeckLink SDK live stream binding pending studio hardware validation";
    return false;
#else
    status_.active = false;
    status_.last_error = "DeckLink SDK headers not linked at build time (ABUXR_DECKLINK_SDK_DIR unset)";
    return false;
#endif
}

void DeckLinkBackend::stop() {
    status_.active = false;
}

bool DeckLinkBackend::acquireNextFrame(
    SharedGpuFrame& /*target_gpu_frame*/,
    const PoseRingBuffer& /*pose_ring*/,
    double /*tracking_delay_ms*/,
    FrameMetadata& /*out_meta*/
) {
    (void)clock_;
    return false;
}

SdiDeviceStatus DeckLinkBackend::status() const {
    return status_;
}

} // namespace abuxr
