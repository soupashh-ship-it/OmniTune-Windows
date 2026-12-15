#pragma once
#include "audio/ByteStreamView.h"

#include <cstdint>
#include <memory>
#include <string>

#include <mfidl.h>

namespace ot::audio {

class HttpMediaBuffer;

HRESULT createMfByteStream(std::shared_ptr<HttpMediaBuffer> buffer, const std::string& mimeType, IMFByteStream** out,
                           std::shared_ptr<const ByteStreamView> view = nullptr);

} // namespace ot::audio
