#include "core/PlaylistLink.h"
#include "TestHarness.h"

int main() {
    using ot::core::PlaylistEntity;
    using ot::core::PlaylistService;

    const auto ytm = ot::core::parsePlaylistLink(" music.youtube.com/playlist?list=PLabc123 ");
    EXPECT(ytm.has_value());
    if (ytm) {
        EXPECT(ytm->service == PlaylistService::YouTube);
        EXPECT(ytm->entity == PlaylistEntity::Playlist);
        EXPECT_EQ(ytm->id, std::string("PLabc123"));
    }
    const auto youtubeAlbum = ot::core::parsePlaylistLink("https://www.youtube.com/playlist?list=OLAK5uy_example");
    EXPECT(youtubeAlbum && youtubeAlbum->entity == PlaylistEntity::Album);

    const auto deezer = ot::core::parsePlaylistLink("https://www.deezer.com/us/playlist/123456");
    EXPECT(deezer && deezer->service == PlaylistService::Deezer && deezer->id == "123456");
    const auto shortLink = ot::core::parsePlaylistLink("https://link.deezer.com/s/abc");
    EXPECT(shortLink && shortLink->service == PlaylistService::Deezer && shortLink->id.empty());

    const auto apple = ot::core::parsePlaylistLink("https://music.apple.com/gb/playlist/mix/pl.abc-123");
    EXPECT(apple && apple->service == PlaylistService::AppleMusic);
    EXPECT_EQ(apple ? apple->storefront : std::string{}, std::string("gb"));
    EXPECT_EQ(apple ? apple->id : std::string{}, std::string("pl.abc-123"));
    const auto appleTrack = ot::core::parsePlaylistLink("https://music.apple.com/us/album/x/123?i=456");
    EXPECT(appleTrack && appleTrack->entity == PlaylistEntity::Track);
    EXPECT_EQ(appleTrack ? appleTrack->id : std::string{}, std::string("456"));
    EXPECT_EQ(appleTrack ? appleTrack->secondaryId : std::string{}, std::string("123"));

    const auto tidal = ot::core::parsePlaylistLink("https://tidal.com/browse/playlist/abcd-1234");
    EXPECT(tidal && tidal->service == PlaylistService::Tidal && tidal->entity == PlaylistEntity::Playlist);
    EXPECT(!ot::core::parsePlaylistLink("file:///C:/private/file"));
    EXPECT(!ot::core::parsePlaylistLink("https://music.apple.com.evil.example/us/playlist/x/pl.test"));
    EXPECT(!ot::core::parsePlaylistLink("https://user@music.apple.com/us/playlist/x/pl.test"));
    EXPECT(!ot::core::parsePlaylistLink("https://music.apple.com:8443/us/playlist/x/pl.test"));
    EXPECT(!ot::core::parsePlaylistLink("https://example.com/playlist/1"));

    return ottest::report("playlist_link_test");
}
