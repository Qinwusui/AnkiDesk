#pragma once
#include <initguid.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <mferror.h>
#include <wmcodecdsp.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

namespace video {
using Microsoft::WRL::ComPtr;
static void check(HRESULT hr) {
    if (FAILED(hr)) {
        std::cerr << "media error " << std::hex << uint32_t(hr) << std::dec << std::endl;
        throw std::runtime_error("video");
    }
}
struct Platform {
    Platform() {
        check(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
        check(MFStartup(MF_VERSION, MFSTARTUP_FULL));
    }
    ~Platform() {
        MFShutdown();
        CoUninitialize();
    }
};
static ComPtr<IMFSample> sample(DWORD size, DWORD alignment = 0) {
    ComPtr<IMFSample> sample;
    ComPtr<IMFMediaBuffer> buf;
    check(MFCreateSample(&sample));
    check(MFCreateAlignedMemoryBuffer(size, alignment ? alignment - 1 : 0, &buf));
    check(sample->AddBuffer(buf.Get()));
    return sample;
}

} // namespace video
