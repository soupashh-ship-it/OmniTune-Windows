#include "gfx/JpegCover.h"

#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <limits>

namespace ot::gfx {
namespace {

constexpr uint64_t kMaxSourceBytes = 64u * 1024u * 1024u;
constexpr size_t kMaxCoverBytes = 256u * 1024u;
constexpr uint32_t kCoverSide = 640;

bool encodeJpeg(IWICImagingFactory* factory, IWICBitmapSource* source, uint32_t side, float quality,
                std::vector<uint8_t>& encoded) {
    Microsoft::WRL::ComPtr<IStream> stream;
    HRESULT result = ::CreateStreamOnHGlobal(nullptr, TRUE, &stream);
    Microsoft::WRL::ComPtr<IWICBitmapEncoder> encoder;
    if (SUCCEEDED(result))
        result = factory->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder);
    if (SUCCEEDED(result)) result = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);

    Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> frame;
    Microsoft::WRL::ComPtr<IPropertyBag2> properties;
    if (SUCCEEDED(result)) result = encoder->CreateNewFrame(&frame, &properties);
    if (SUCCEEDED(result)) {
        PROPBAG2 property{};
        property.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
        VARIANT value{};
        ::VariantInit(&value);
        value.vt = VT_R4;
        value.fltVal = quality;
        result = properties->Write(1, &property, &value);
        ::VariantClear(&value);
    }
    if (SUCCEEDED(result)) result = frame->Initialize(properties.Get());
    if (SUCCEEDED(result)) result = frame->SetSize(side, side);
    if (SUCCEEDED(result)) {
        WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
        result = frame->SetPixelFormat(&format);
        if (SUCCEEDED(result) && format != GUID_WICPixelFormat24bppBGR) result = WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
    }
    if (SUCCEEDED(result)) result = frame->SetResolution(96.0, 96.0);
    if (SUCCEEDED(result)) result = frame->WriteSource(source, nullptr);
    if (SUCCEEDED(result)) result = frame->Commit();
    if (SUCCEEDED(result)) result = encoder->Commit();
    if (FAILED(result)) return false;

    STATSTG stats{};
    result = stream->Stat(&stats, STATFLAG_NONAME);
    if (FAILED(result) || stats.cbSize.QuadPart == 0 || stats.cbSize.QuadPart > kMaxCoverBytes) return false;
    HGLOBAL memory = nullptr;
    result = ::GetHGlobalFromStream(stream.Get(), &memory);
    if (FAILED(result) || memory == nullptr) return false;
    const auto* bytes = static_cast<const uint8_t*>(::GlobalLock(memory));
    if (!bytes) return false;
    encoded.assign(bytes, bytes + static_cast<size_t>(stats.cbSize.QuadPart));
    ::GlobalUnlock(memory);
    return true;
}

} // namespace

bool normalizePlaylistCoverJpeg(const std::filesystem::path& source, std::vector<uint8_t>& encoded,
                                uint32_t& width, uint32_t& height) {
    encoded.clear();
    width = height = 0;
    std::error_code filesystemError;
    const uint64_t sourceBytes = std::filesystem::file_size(source, filesystemError);
    if (filesystemError || sourceBytes == 0 || sourceBytes > kMaxSourceBytes) return false;

    Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    GUID container{};
    HRESULT result = ::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                        IID_PPV_ARGS(factory.GetAddressOf()));
    if (SUCCEEDED(result))
        result = factory->CreateDecoderFromFilename(source.c_str(), nullptr, GENERIC_READ,
                                                    WICDecodeMetadataCacheOnLoad, &decoder);
    if (SUCCEEDED(result)) result = decoder->GetContainerFormat(&container);
    if (SUCCEEDED(result) && container != GUID_ContainerFormatJpeg) result = WINCODEC_ERR_UNKNOWNIMAGEFORMAT;
    if (SUCCEEDED(result)) result = decoder->GetFrame(0, &frame);
    uint32_t sourceWidth = 0, sourceHeight = 0;
    if (SUCCEEDED(result)) result = frame->GetSize(&sourceWidth, &sourceHeight);
    if (FAILED(result) || sourceWidth == 0 || sourceHeight == 0 || sourceWidth > 4096 || sourceHeight > 4096)
        return false;

    const uint32_t cropSide = (std::min)(sourceWidth, sourceHeight);
    const WICRect crop{static_cast<INT>((sourceWidth - cropSide) / 2),
                       static_cast<INT>((sourceHeight - cropSide) / 2),
                       static_cast<INT>(cropSide), static_cast<INT>(cropSide)};
    Microsoft::WRL::ComPtr<IWICBitmapClipper> clipper;
    result = factory->CreateBitmapClipper(&clipper);
    if (SUCCEEDED(result)) result = clipper->Initialize(frame.Get(), &crop);
    if (FAILED(result)) return false;

    uint32_t side = (std::min)(kCoverSide, cropSide);
    constexpr std::array<float, 5> qualities{0.90f, 0.82f, 0.74f, 0.65f, 0.55f};
    while (side >= 64) {
        Microsoft::WRL::ComPtr<IWICBitmapScaler> scaler;
        result = factory->CreateBitmapScaler(&scaler);
        if (SUCCEEDED(result)) result = scaler->Initialize(clipper.Get(), side, side, WICBitmapInterpolationModeFant);
        if (FAILED(result)) return false;
        for (const float quality : qualities) {
            std::vector<uint8_t> candidate;
            if (encodeJpeg(factory.Get(), scaler.Get(), side, quality, candidate)) {
                encoded = std::move(candidate);
                width = height = side;
                return true;
            }
        }
        side = (std::max)(63u, side * 4u / 5u);
    }
    return false;
}

} // namespace ot::gfx
