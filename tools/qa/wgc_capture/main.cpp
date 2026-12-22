#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wincodec.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <wrl/client.h>

#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <winrt/base.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <chrono>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "windowsapp.lib")
#pragma comment(lib, "windowscodecs.lib")

using Microsoft::WRL::ComPtr;
using namespace winrt;
using GraphicsCaptureItem = winrt::Windows::Graphics::Capture::GraphicsCaptureItem;
using Direct3D11CaptureFrame = winrt::Windows::Graphics::Capture::Direct3D11CaptureFrame;
using Direct3D11CaptureFramePool = winrt::Windows::Graphics::Capture::Direct3D11CaptureFramePool;
using DirectXPixelFormat = winrt::Windows::Graphics::DirectX::DirectXPixelFormat;
using IDirect3DDevice = winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice;
using IDirect3DDxgiInterfaceAccess = ::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess;

namespace {

void fail(const wchar_t* message, HRESULT hr = E_FAIL) {
    std::fwprintf(stderr, L"capture failed: %ls (0x%08lx)\n", message, static_cast<unsigned long>(hr));
    ExitProcess(2);
}

HWND windowForProcess(DWORD processId, const wchar_t* title) {
    struct Search { DWORD processId; const wchar_t* title; HWND result; } search{processId, title, nullptr};
    EnumWindows([](HWND hwnd, LPARAM value) -> BOOL {
        auto& search = *reinterpret_cast<Search*>(value);
        DWORD owner = 0;
        GetWindowThreadProcessId(hwnd, &owner);
        if (owner == search.processId && IsWindowVisible(hwnd) && GetWindow(hwnd, GW_OWNER) == nullptr) {
            if (search.title) {
                wchar_t text[256]{};
                GetWindowTextW(hwnd, text, 256);
                if (wcscmp(text, search.title) != 0) return TRUE;
            }
            search.result = hwnd;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));
    return search.result;
}

void savePng(IWICImagingFactory* factory, const std::wstring& path, UINT width, UINT height,
             UINT stride, std::vector<uint8_t>& pixels) {
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> properties;
    HRESULT hr = factory->CreateStream(&stream);
    if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
    if (SUCCEEDED(hr)) hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
    if (SUCCEEDED(hr)) hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
    if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&frame, &properties);
    if (SUCCEEDED(hr)) hr = frame->Initialize(properties.Get());
    if (SUCCEEDED(hr)) hr = frame->SetSize(width, height);
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    if (SUCCEEDED(hr)) hr = frame->SetPixelFormat(&format);
    if (SUCCEEDED(hr) && format != GUID_WICPixelFormat32bppBGRA) hr = WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
    if (SUCCEEDED(hr)) hr = frame->WritePixels(height, stride, static_cast<UINT>(pixels.size()), pixels.data());
    if (SUCCEEDED(hr)) hr = frame->Commit();
    if (SUCCEEDED(hr)) hr = encoder->Commit();
    if (FAILED(hr)) fail(L"WIC PNG encode", hr);
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc != 3 && argc != 4) {
        std::fwprintf(stderr, L"usage: omnitune_wgc_capture <pid> <output.png> [window-title]\n");
        return 64;
    }
    const DWORD processId = static_cast<DWORD>(_wtoi(argv[1]));
    if (processId == 0) return 64;

    init_apartment(apartment_type::multi_threaded);
    const HWND hwnd = windowForProcess(processId, argc == 4 ? argv[3] : nullptr);
    if (!hwnd) fail(L"visible top-level process window not found");
    if (IsIconic(hwnd)) fail(L"target window is minimized");

    RECT client{};
    POINT clientOrigin{0, 0};
    RECT window{};
    bool hasClientArea = false;
    for (int attempt = 0; attempt < 40; ++attempt) {
        if (GetClientRect(hwnd, &client) && client.right > client.left && client.bottom > client.top) {
            hasClientArea = true;
            break;
        }
        Sleep(25);
    }
    if (!hasClientArea) fail(L"empty client area after waiting for window layout");
    if (!ClientToScreen(hwnd, &clientOrigin) || !GetWindowRect(hwnd, &window))
        fail(L"could not read target window bounds", HRESULT_FROM_WIN32(GetLastError()));
    const UINT clientWidth = static_cast<UINT>(client.right - client.left);
    const UINT clientHeight = static_cast<UINT>(client.bottom - client.top);
    if (clientWidth == 0 || clientHeight == 0) fail(L"empty client area after waiting for window layout");

    auto interop = get_activation_factory<GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
    GraphicsCaptureItem item{nullptr};
    check_hresult(interop->CreateForWindow(hwnd, guid_of<GraphicsCaptureItem>(), put_abi(item)));

    ComPtr<ID3D11Device> d3d;
    ComPtr<ID3D11DeviceContext> context;
    D3D_FEATURE_LEVEL featureLevel{};
    constexpr std::array featureLevels{D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
                                       D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                   D3D11_CREATE_DEVICE_BGRA_SUPPORT, featureLevels.data(),
                                   static_cast<UINT>(featureLevels.size()), D3D11_SDK_VERSION,
                                   &d3d, &featureLevel, &context);
    if (FAILED(hr)) fail(L"D3D11CreateDevice", hr);

    ComPtr<IDXGIDevice> dxgi;
    if (FAILED(hr = d3d.As(&dxgi))) fail(L"query IDXGIDevice", hr);
    com_ptr<::IInspectable> inspectableDevice;
    if (FAILED(hr = CreateDirect3D11DeviceFromDXGIDevice(dxgi.Get(), inspectableDevice.put())))
        fail(L"CreateDirect3D11DeviceFromDXGIDevice", hr);
    const auto captureDevice = inspectableDevice.as<IDirect3DDevice>();

    auto pool = Direct3D11CaptureFramePool::CreateFreeThreaded(
        captureDevice, DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, item.Size());
    auto session = pool.CreateCaptureSession(item);
    session.IsCursorCaptureEnabled(false);
    session.IsBorderRequired(false);
    session.StartCapture();

    Direct3D11CaptureFrame frame{nullptr};
    for (int attempt = 0; attempt < 80 && !frame; ++attempt) {
        Sleep(25);
        frame = pool.TryGetNextFrame();
    }
    if (!frame) fail(L"timed out waiting for the composed window frame");

    auto access = frame.Surface().as<IDirect3DDxgiInterfaceAccess>();
    ComPtr<ID3D11Texture2D> source;
    if (FAILED(hr = access->GetInterface(IID_PPV_ARGS(&source)))) fail(L"get capture texture", hr);
    D3D11_TEXTURE2D_DESC desc{};
    source->GetDesc(&desc);
    const auto content = frame.ContentSize();
    if (content.Width <= 0 || content.Height <= 0) fail(L"captured frame reported empty content bounds");
    const UINT sourceWidth = std::min(desc.Width, static_cast<UINT>(content.Width));
    const UINT sourceHeight = std::min(desc.Height, static_cast<UINT>(content.Height));

    UINT offsetX = 0;
    UINT offsetY = 0;
    if (sourceWidth != clientWidth || sourceHeight != clientHeight) {
        const UINT expectedX = static_cast<UINT>((std::max)(0L, clientOrigin.x - window.left));
        const UINT expectedY = static_cast<UINT>((std::max)(0L, clientOrigin.y - window.top));
        if (sourceWidth < expectedX + clientWidth || sourceHeight < expectedY + clientHeight)
            fail(L"captured bounds do not contain the requested client area");
        offsetX = expectedX;
        offsetY = expectedY;
    }

    D3D11_TEXTURE2D_DESC stagingDesc = desc;
    stagingDesc.Width = sourceWidth;
    stagingDesc.Height = sourceHeight;
    stagingDesc.MipLevels = 1;
    stagingDesc.ArraySize = 1;
    stagingDesc.Usage = D3D11_USAGE_STAGING;
    stagingDesc.BindFlags = 0;
    stagingDesc.MiscFlags = 0;
    stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    stagingDesc.SampleDesc.Count = 1;
    stagingDesc.SampleDesc.Quality = 0;
    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(hr = d3d->CreateTexture2D(&stagingDesc, nullptr, &staging))) fail(L"create staging texture", hr);
    const D3D11_BOX box{0, 0, 0, sourceWidth, sourceHeight, 1};
    context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, source.Get(), 0, &box);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(hr = context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) fail(L"map staging texture", hr);

    const UINT stride = clientWidth * 4;
    std::vector<uint8_t> pixels(static_cast<size_t>(stride) * clientHeight);
    const auto* sourceBytes = static_cast<const uint8_t*>(mapped.pData);
    for (UINT y = 0; y < clientHeight; ++y) {
        const auto* row = sourceBytes + static_cast<size_t>(offsetY + y) * mapped.RowPitch + offsetX * 4;
        std::copy_n(row, stride, pixels.data() + static_cast<size_t>(y) * stride);
    }
    context->Unmap(staging.Get(), 0);

    ComPtr<IWICImagingFactory> wic;
    if (FAILED(hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&wic)))) fail(L"create WIC factory", hr);
    savePng(wic.Get(), argv[2], clientWidth, clientHeight, stride, pixels);
    std::wprintf(L"PNG %u x %u, DPI %u, client bounds, cursor excluded, WIC lossless encoding\n", clientWidth, clientHeight, GetDpiForWindow(hwnd));
    return 0;
}
