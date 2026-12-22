add_executable(OmniTune main.cpp LaunchOptions.cpp FileDialogs.cpp AppUiMappers.cpp Commands.cpp CommandPalette.cpp Autostart.cpp PlaylistImport.cpp SpotifyLoginWindow.cpp RemoteController.cpp SocialPodcastController.cpp OmniTuneVersion.rc)
ot_add_embedded_assets(OmniTune)
target_link_libraries(OmniTune PRIVATE ot_ui ot_winshell ot_video ot_audio ot_remote ot_cast ot_social ot_podcasts ot_updater ot_core ot_spotify ot_ytmusic ot_musicbrainz webview2 psapi comdlg32 ole32 uuid)
set_target_properties(OmniTune PROPERTIES OUTPUT_NAME "OmniTune")
