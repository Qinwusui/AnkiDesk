#pragma once
#include "mf_windows.hpp"
#include <atomic>
#include <deque>
#include <mutex>

namespace video {
// Media Foundation owns references to this callback during BeginGetEvent.
// Never invoke the encoder or access frame buffers on its callback thread.
class EncoderEvents final : public IMFAsyncCallback {
    std::atomic<ULONG> refs{1};
    std::mutex guard;
    ComPtr<IMFMediaEventGenerator> source;
    std::deque<MediaEventType> queue;
    bool failed = false;
    HRESULT request() noexcept { return source->BeginGetEvent(this, nullptr); }

  public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **p) override {
        if (!p)
            return E_POINTER;
        *p = nullptr;
        if (id != IID_IUnknown && id != IID_IMFAsyncCallback)
            return E_NOINTERFACE;
        *p = static_cast<IMFAsyncCallback *>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override {
        auto count = --refs;
        if (!count)
            delete this;
        return count;
    }
    HRESULT STDMETHODCALLTYPE GetParameters(DWORD *, DWORD *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Invoke(IMFAsyncResult *response) override {
        std::lock_guard lock(guard);
        if (!source)
            return S_OK;
        try {
            ComPtr<IMFMediaEvent> event;
            HRESULT status = S_OK;
            MediaEventType kind{};
            if (FAILED(source->EndGetEvent(response, &event)) || !event ||
                FAILED(event->GetStatus(&status)) || FAILED(status) || FAILED(event->GetType(&kind)) ||
                kind == MEError || queue.size() >= 64) {
                failed = true;
                return S_OK;
            }
            queue.push_back(kind);
            if (FAILED(request()))
                failed = true;
        } catch (...) {
            failed = true;
        }
        return S_OK;
    }
    void start(IMFTransform *mft) {
        std::lock_guard lock(guard);
        check(mft->QueryInterface(IID_PPV_ARGS(&source)));
        check(request());
    }
    void stop() {
        ComPtr<IMFMediaEventGenerator> old;
        {
            std::lock_guard lock(guard);
            old.Swap(source);
        }
        ComPtr<IMFShutdown> lifecycle;
        if (old && SUCCEEDED(old.As(&lifecycle)))
            lifecycle->Shutdown();
    }
    bool pop(MediaEventType &kind) {
        std::lock_guard lock(guard);
        if (failed)
            throw std::runtime_error("encoder event stream failed");
        if (queue.empty())
            return false;
        kind = queue.front();
        queue.pop_front();
        return true;
    }
};
} // namespace video
