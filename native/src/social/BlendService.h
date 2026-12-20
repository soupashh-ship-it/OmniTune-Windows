#pragma once
// Taste Blend service matching v0.2.1 BlendService.cs:
// DPAPI blends.dat persistence, 180d/60d half-life taste profile extraction from HistoryEntry & fallback tracks,
// FNV-1a song/artist deduplication keys, 70/30 cubic-curved match %, 50-row shared-first interleaved mix,
// and E2E AES-256-GCM MQTT profile sync via omnitune://blend/ invites.

#include "catalog/Models.h"
#include "core/AppPaths.h"
#include "core/HistoryStore.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ot::social {

struct BlendTasteTrack {
    std::string key;
    std::string id;
    std::string title;
    std::vector<ot::catalog::ArtistRef> artists;
    std::string album;
    std::string albumId;
    std::string cover;
    int durationMs = 0;
    int weight = 1;
};

struct BlendTasteArtist {
    std::string key;
    std::string id;
    std::string name;
    int weight = 1;
};

struct BlendProfile {
    int version = 1;
    std::string memberId;
    std::string name;
    int64_t atUnix = 0;
    int windowDays = 180;
    std::vector<BlendTasteTrack> tracks;
    std::vector<BlendTasteArtist> artists;
    bool usable() const { return tracks.size() >= 5; }
};

struct BlendRow {
    ot::catalog::Track track;
    std::vector<int> fromMembers;
};

struct BlendMix {
    std::vector<std::string> members;
    std::vector<std::string> names;
    std::vector<BlendRow> rows;
    int sharedCount = 0;
    int matchPercent = -1;
};

struct BlendRecord {
    std::string id;
    std::string link;
    std::string myMemberId;
    std::optional<BlendProfile> mine;
    std::vector<BlendProfile> others;
    std::vector<std::string> leftMembers;
    bool creator = false;
    int64_t createdAt = 0;
    int64_t syncedAt = 0;

    std::vector<BlendProfile> activeProfiles() const;
};

class BlendService {
public:
    static constexpr int kWindowDays = 180;
    static constexpr int kHalfLifeDays = 60;
    static constexpr std::size_t kMaxProfileTracks = 50;
    static constexpr std::size_t kMaxProfileArtists = 30;
    static constexpr std::size_t kMaxMixRows = 50;

    explicit BlendService(std::filesystem::path blendsDatPath = ot::core::AppPaths::get().blends);
    ~BlendService();

    void load();
    std::vector<BlendRecord> blends() const;
    void setDefaultBroker(std::string broker);

    static std::string fnvKey(std::string_view text);
    static BlendProfile makeProfile(const std::vector<ot::core::HistoryEntry>& history,
                                    const std::vector<ot::catalog::Track>& libraryFallback, int64_t nowUnix,
                                    std::string memberId, std::string name);
    static int computeTasteMatch(const std::vector<BlendProfile>& profiles);
    static BlendMix buildMix(const std::vector<BlendProfile>& inputProfiles);

    // D8-07: Pre-send privacy preview ("See what will be shared") before encrypting & publishing a Blend profile.
    struct PrivacyPreview {
        std::string displayName;
        int windowDays = kWindowDays;
        std::size_t trackCount = 0;
        std::size_t artistCount = 0;
        std::vector<std::string> topTrackSummaries;
        std::vector<std::string> topArtistNames;
        std::string privacyNote;
        bool consentRequired = true;
    };
    static PrivacyPreview buildPrivacyPreview(const BlendProfile& profile, std::size_t maxItems = 5);

    BlendRecord createBlend(BlendProfile myProfile, int syncWaitMs = 1200);
    std::optional<BlendRecord> joinOrSyncInvite(std::string_view inviteLink, BlendProfile myProfile,
                                                int syncWaitMs = 1200);
    bool refreshBlend(std::string_view blendId, BlendProfile updatedProfile, int syncWaitMs = 1200);
    bool leaveBlend(std::string_view blendId);

    std::function<void()> onChanged;

private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};

} // namespace ot::social
