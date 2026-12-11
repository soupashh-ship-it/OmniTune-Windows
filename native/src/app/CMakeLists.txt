add_executable(OmniTune main.cpp)
ot_add_embedded_assets(OmniTune)
target_link_libraries(OmniTune PRIVATE ot_ui ot_audio ot_core psapi)
set_target_properties(OmniTune PROPERTIES OUTPUT_NAME "OmniTune")
