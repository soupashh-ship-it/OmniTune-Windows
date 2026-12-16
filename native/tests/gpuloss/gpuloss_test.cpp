#include "TestHarness.h"
#include "gfx/Acrylic.h"
#include "gfx/Device.h"
#include "gfx/Renderer.h"
#include "gfx/TextShape.h"
#include "gfx/Window.h"

#include <dwrite.h>
#include <filesystem>
#include <vector>

namespace fs = std::filesystem;
using namespace ot::gfx;

namespace {

void buildTestShape(TextShape& shape) {
    auto& dev = Device::get();
    IDWriteFactory* dw = dev.dwriteFactory();
    EXPECT(dw != nullptr);
    if (!dw) return;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt;
    const wchar_t* fam = dev.fonts().available() ? dev.fonts().interfaceFamily() : L"Segoe UI";
    if (SUCCEEDED(dw->CreateTextFormat(fam, dev.fonts().collection(), DWRITE_FONT_WEIGHT_BOLD,
                                       DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 28.0f, L"en-us", &fmt))) {
        Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
        const wchar_t sample[] = L"OmniTune GPU Recovery";
        if (SUCCEEDED(dw->CreateTextLayout(sample, static_cast<UINT32>(wcslen(sample)), fmt.Get(), 420.0f, 80.0f,
                                           &layout))) {
            EXPECT(shape.build(layout.Get(), 1.0f, 2));
        }
    }
}

void testGpuLossRecoveryMatrix() {
    Window window;
    WindowOptions opts;
    opts.resizable = true;
    opts.customChrome = true;
    opts.postQuitOnDestroy = false;
    EXPECT(window.create(L"GPU Loss Test", 1000, 680, opts));

    Acrylic acrylic;
    TextShape textShape;
    bool capturedAcrylic = false;

    window.setPaint([&](Renderer& r) {
        r.clear({0.06f, 0.07f, 0.09f, 1.0f});
        r.fillRect({24.0f, 24.0f, 300.0f, 180.0f}, {0.14f, 0.18f, 0.24f, 1.0f}, 12.0f);
        r.drawEmbeddedSvg(L"icons/24/album.svg", {36.0f, 36.0f, 72.0f, 72.0f}, {0.9f, 0.9f, 0.95f, 1.0f});
        r.drawEmbeddedSvg(L"icons/24/album.svg", {36.0f, 84.0f, 196.0f, 244.0f}, {0.6f, 0.7f, 0.95f, 1.0f});

        if (!textShape.ready()) buildTestShape(textShape);
        textShape.draw(r.d2dContext(), 90.0f, 40.0f, {0.95f, 0.96f, 0.98f, 1.0f});

        acrylic.capture(r, {180.0f, 120.0f, 520.0f, 340.0f}, {0.12f, 0.14f, 0.18f, 1.0f}, 1, 1, 500.0, true, false);
        capturedAcrylic = acrylic.ready();
        acrylic.paint(r, {180.0f, 120.0f, 520.0f, 340.0f}, 14.0f, {0.06f, 0.07f, 0.09f, 1.0f},
                      {0.12f, 0.14f, 0.18f, 1.0f}, false);
    });

    // Window stays hidden; paintOnce draws directly on the real GPU device.
    EXPECT(window.paintOnce(false));
    EXPECT(Device::get().ready());
    EXPECT(window.renderer().hasSwapChain());
    EXPECT(capturedAcrylic);
    EXPECT(textShape.ready());
    EXPECT_EQ(TextShapeRegistry::get().liveShapes(), 1u);

    constexpr HRESULT kLossCodes[] = {
        D2DERR_RECREATE_TARGET,
        DXGI_ERROR_DEVICE_REMOVED,
        DXGI_ERROR_DEVICE_RESET,
        DXGI_ERROR_DEVICE_HUNG,
        DXGI_ERROR_DRIVER_INTERNAL_ERROR,
    };
    constexpr Device::LossPoint kPoints[] = {
        Device::LossPoint::Create,
        Device::LossPoint::Resize,
        Device::LossPoint::Present,
    };

    for (const Device::LossPoint pt : kPoints) {
        for (const HRESULT hr : kLossCodes) {
            const uint64_t genBefore = Device::get().generation();

            if (pt == Device::LossPoint::Create) {
                window.renderer().releaseTarget();
                Device::setSimulatedLossForTests(std::pair{pt, hr});
                // beginFrame recovers in-place once when recreate succeeds, so paintOnce recovers on the new device.
                EXPECT(window.paintOnce(false));
                EXPECT(Device::get().generation() > genBefore);
                EXPECT(Device::get().ready());
                EXPECT(textShape.ready());
            } else if (pt == Device::LossPoint::Resize) {
                Device::setSimulatedLossForTests(std::pair{pt, hr});
                EXPECT(!window.renderer().resize(920, 620));
                EXPECT(Device::get().isLost());
                EXPECT(window.paintOnce(false));
                EXPECT(Device::get().generation() > genBefore);
                EXPECT(!Device::get().isLost());
                EXPECT(Device::get().ready());
                EXPECT(window.renderer().resize(1000, 680));
            } else {
                Device::setSimulatedLossForTests(std::pair{pt, hr});
                // Present failure returns false and drops swapchain while recovering device; next frame succeeds.
                EXPECT(!window.render());
                EXPECT(window.failedFrames() == 1);
                EXPECT(Device::get().generation() > genBefore);
                EXPECT(!acrylic.ready());   // DeviceHook invalidated stale GPU acrylic bitmap
                EXPECT(!textShape.ready()); // TextShapeRegistry release hook invalidated GPU realization
                ::Sleep(60);
                EXPECT(window.render());
                EXPECT_EQ(window.failedFrames(), 0);
                EXPECT(acrylic.ready());
                EXPECT(textShape.ready());
            }
        }
    }

    const fs::path capturePath = fs::temp_directory_path() /
                                 (L"ot_gpuloss_recovered_" + std::to_wstring(::GetCurrentProcessId()) + L".png");
    std::error_code ec;
    fs::remove(capturePath, ec);
    EXPECT(window.paintOnce(true, capturePath));
    EXPECT(fs::exists(capturePath, ec) && fs::file_size(capturePath, ec) > 0);
    fs::remove(capturePath, ec);

    Device::setSimulatedLossForTests(std::nullopt);
    acrylic.release();
    textShape.release();
    window.closeNow();

    // DirectComposition / Mica backdrop path initializes and renders without error on supported builds.
    Window compWindow;
    WindowOptions compOpts;
    compOpts.resizable = false;
    compOpts.customChrome = true;
    compOpts.backdrop = true;
    compOpts.postQuitOnDestroy = false;
    EXPECT(compWindow.create(L"Composition Test", 640, 420, compOpts));
    compWindow.setPaint([](Renderer& r) { r.fillSurface({0.0f, 0.0f, 640.0f, 420.0f}, {0.08f, 0.09f, 0.12f, 0.55f}, true); });
    EXPECT(compWindow.paintOnce(false));
    compWindow.closeNow();
}

} // namespace

int main() {
    testGpuLossRecoveryMatrix();
    return ottest::report("gpuloss_test");
}
