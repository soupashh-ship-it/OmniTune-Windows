#pragma once
#include <cstdint>

namespace ot::core::detail {
inline constexpr int64_t kMaxDownloadBytes = 1024LL * 1024 * 1024;
inline constexpr bool fitsDownload(int64_t accumulated, uint32_t incoming) {
    return accumulated >= 0 && accumulated <= kMaxDownloadBytes &&
           incoming <= kMaxDownloadBytes - accumulated;
}
} // namespace ot::core::detail
