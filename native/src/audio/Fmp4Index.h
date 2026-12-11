// Fragmented MP4 (YouTube's DASH streams: ftyp, moov, sidx, then moof + mdat pairs) helpers. Ported from ShadeTube
// 0.14.5 src/audio/Fmp4Index. Pure parsing over bytes; the MP4/AAC decode path uses the index to seek without making
// Media Foundation scan every fragment, and the edit-free helper feeds streams whose edit list MF would otherwise
// present as empty.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace ot::audio {

struct Fmp4Segment {
    int64_t offset = 0;        // byte offset of its first box (moof) in the file
    int64_t size = 0;
    int64_t startUs = 0;       // presentation time it starts at
    int64_t durationUs = 0;
};

struct Fmp4Index {
    std::vector<uint8_t> init;   // ftyp + moov (the boxes before sidx / the first moof, sidx left out, edts freed)
    int64_t editUs = 0;          // the edit list's media time: subtract from the decoded times
    std::vector<Fmp4Segment> segments;
    bool valid() const { return !init.empty() && segments.size() >= 2; }
    // The segment holding `us` (the last one starting at or before it); 0 before the first.
    size_t segmentAt(int64_t us) const;
};

// Parses the start of the file (`head`: at least up to the end of sidx; 64 KB is plenty for YouTube's files).
// `fileLength`: the whole file's size. Returns an invalid index (no segments) when it is not a fragmented MP4 with a
// sidx in `head`.
Fmp4Index parseFmp4Index(std::span<const uint8_t> head, int64_t fileLength);

// A fragmented MP4 (moov with mvex) whose track has an edit list with a positive media time: its init boxes (the file
// up to the end of moov) with the edts freed, where the rest of the file starts, and the edit's media time. nullopt
// for anything else (no edit list, an ordinary MP4, the moov not complete in `head`): nothing to fix.
struct Fmp4EditFix {
    std::vector<uint8_t> init;
    int64_t bodyOffset = 0;
    int64_t editUs = 0;
};
std::optional<Fmp4EditFix> freeFragmentedEditList(std::span<const uint8_t> head);

} // namespace ot::audio
