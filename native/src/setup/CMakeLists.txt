add_library(ot_setup STATIC SetupPayload.cpp SetupArchive.cpp SetupInstall.cpp SetupRegistration.cpp SetupProcess.cpp)
target_link_libraries(ot_setup PUBLIC ot_options PRIVATE bcrypt ot_core ot_miniz shell32 ole32 advapi32 propsys)

add_executable(OmniTuneSetup WIN32 SetupMain.cpp SetupWizard.cpp ../app/OmniTuneVersion.rc)
ot_add_embedded_assets(OmniTuneSetup)
target_link_libraries(OmniTuneSetup PRIVATE ot_setup ot_gfx ot_core shell32 ole32 advapi32)
set_target_properties(OmniTuneSetup PROPERTIES OUTPUT_NAME "OmniTuneSetup")
