#pragma once
#include "decoder_windows.hpp"
#include <dcomp.h>
#include <array>
#include "viewport.hpp"
namespace video {
// DirectComposition allows a single topmost target per HWND. Each authorized
// slot gets a distinct child visual. A decoder never receives HWND or geometry.
class CompositionView {
    ComPtr<IDCompositionDevice> composition;
    ComPtr<IDCompositionTarget> target;
    ComPtr<IDCompositionVisual> root;
    struct Layer {
        ComPtr<IDCompositionVisual> visual;
        D2D_MATRIX_3X2_F previous{};
        bool attached = false;
    };
    std::array<Layer, 3> layers;

  public:
    explicit CompositionView(HWND hwnd) {
        check(DCompositionCreateDevice(nullptr, IID_PPV_ARGS(&composition)));
        check(composition->CreateTargetForHwnd(hwnd, TRUE, &target));
        check(composition->CreateVisual(&root));
        check(target->SetRoot(root.Get()));
    }
    ~CompositionView() {
        if (target) {
            target->SetRoot(nullptr);
            composition->Commit();
        }
    }
    void attach(unsigned index, HANDLE handle) {
        auto &slot = layers.at(index);
        t::require(!slot.visual);
        ComPtr<IUnknown> content;
        ComPtr<IDCompositionVisual> visual;
        check(composition->CreateSurfaceFromHandle(handle, &content));
        check(composition->CreateVisual(&visual));
        check(visual->SetContent(content.Get()));
        slot.visual = std::move(visual);
    }
    bool empty() const {
        for (const auto &slot : layers)
            if (slot.visual)
                return false;
        return true;
    }
    void remove(unsigned index) {
        auto &slot = layers.at(index);
        if (slot.attached) {
            check(root->RemoveVisual(slot.visual.Get()));
            check(composition->Commit());
        }
        slot = {};
    }
    bool update(unsigned index, const ad::display::Rect &r, UINT width, UINT height) {
        auto &slot = layers.at(index);
        t::require(slot.visual && width && height && r.w > 0 && r.h > 0);
        D2D_MATRIX_3X2_F matrix{};
        matrix._11 = float(r.w / width);
        matrix._22 = float(r.h / height);
        matrix._31 = float(r.x);
        matrix._32 = float(r.y);
        if (slot.attached && memcmp(&slot.previous, &matrix, sizeof(matrix)) == 0)
            return false;
        check(slot.visual->SetTransform(matrix));
        if (!slot.attached)
            check(root->AddVisual(slot.visual.Get(), TRUE, nullptr));
        slot.attached = true;
        slot.previous = matrix;
        return true;
    }
    void commit() { check(composition->Commit()); }
};
} // namespace video
