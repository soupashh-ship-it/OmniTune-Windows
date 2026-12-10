add_executable(OmniTune main.cpp)
target_link_libraries(OmniTune PRIVATE ot_audio ot_core)
# Console subsystem in Phase 1 so the diagnostics can be scripted; Phase 2 flips to the Win32 window.
set_target_properties(OmniTune PROPERTIES OUTPUT_NAME "OmniTune")
