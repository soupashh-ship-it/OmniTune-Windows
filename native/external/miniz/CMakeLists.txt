include(GenerateExportHeader)

add_library(ot_miniz STATIC
    miniz.c
    miniz_tdef.c
    miniz_tinfl.c
    miniz_zip.c
)
set_target_properties(ot_miniz PROPERTIES C_STANDARD 90 C_STANDARD_REQUIRED ON)
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/generated")
generate_export_header(ot_miniz
    BASE_NAME MINIZ
    EXPORT_FILE_NAME "${CMAKE_CURRENT_BINARY_DIR}/generated/miniz_export.h"
    STATIC_DEFINE MINIZ_STATIC_DEFINE
)
target_include_directories(ot_miniz PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_BINARY_DIR}/generated"
)
target_compile_definitions(ot_miniz PUBLIC MINIZ_STATIC_DEFINE MINIZ_NO_ZLIB_COMPATIBLE_NAMES)
if(MSVC)
    target_compile_options(ot_miniz PRIVATE /W3 /utf-8)
endif()
