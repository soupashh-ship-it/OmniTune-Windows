#include "catalog/Models.h"

namespace ot::catalog {

const Image* pickImage(const std::vector<Image>& images, int minWidth) {
    if (images.empty()) return nullptr;
    const Image* bestAtLeast = nullptr;
    const Image* largest = &images.front();
    for (const Image& img : images) {
        if (img.url.empty()) continue;
        if (img.width > largest->width) largest = &img;
        if (img.width >= minWidth && (!bestAtLeast || img.width < bestAtLeast->width)) bestAtLeast = &img;
    }
    return bestAtLeast ? bestAtLeast : (largest->url.empty() ? nullptr : largest);
}

std::vector<Image> coverArt(const std::string& releaseGroupId) {
    if (releaseGroupId.empty()) return {};
    const std::string base = "https://coverartarchive.org/release-group/" + releaseGroupId + "/front-";
    return {{base + "250", 250, 250}, {base + "500", 500, 500}, {base + "1200", 1200, 1200}};
}

std::string Track::artistLine() const {
    std::string line;
    for (size_t i = 0; i < artists.size(); ++i) {
        if (artists[i].name.empty()) continue;
        if (!line.empty()) line += ", ";
        line += artists[i].name;
    }
    return line;
}

} // namespace ot::catalog
