# Acquire only the SDK headers and static loader. The Evergreen WebView2 Runtime stays a Windows prerequisite;
# no WebView2Loader.dll is shipped beside the app.
set(WEBVIEW2_VERSION "1.0.2792.45" CACHE STRING "Microsoft.Web.WebView2 SDK version")
set(WEBVIEW2_SHA256 "02ffd77440c09b5ff60f5f06defdc3fb07fb5630077c7cf6115bf6be793f91e3" CACHE STRING "Expected SHA-256 of Microsoft.Web.WebView2 .nupkg")

set(_wv2_dir "${CMAKE_BINARY_DIR}/_webview2")
set(_wv2_pkg "${_wv2_dir}/webview2-${WEBVIEW2_VERSION}.nupkg")
set(_wv2_root "${_wv2_dir}/pkg")
set(_wv2_inc "${_wv2_root}/build/native/include")
set(_wv2_header "${_wv2_inc}/WebView2.h")
set(_wv2_lib "${_wv2_root}/build/native/x64/WebView2LoaderStatic.lib")

if(NOT EXISTS "${_wv2_header}" OR NOT EXISTS "${_wv2_lib}")
    file(MAKE_DIRECTORY "${_wv2_dir}")
    if(NOT EXISTS "${_wv2_pkg}")
        if("${WEBVIEW2_SHA256}" STREQUAL "")
            message(FATAL_ERROR "WEBVIEW2_SHA256 must be set to verify the downloaded WebView2 SDK package.")
        endif()
        set(_wv2_url "https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/${WEBVIEW2_VERSION}/microsoft.web.webview2.${WEBVIEW2_VERSION}.nupkg")
        message(STATUS "Downloading WebView2 SDK ${WEBVIEW2_VERSION} from nuget.org ...")
        file(DOWNLOAD "${_wv2_url}" "${_wv2_pkg}"
            EXPECTED_HASH "SHA256=${WEBVIEW2_SHA256}"
            STATUS _wv2_dl
            TLS_VERIFY ON)
        list(GET _wv2_dl 0 _wv2_code)
        if(NOT _wv2_code EQUAL 0)
            file(REMOVE "${_wv2_pkg}")
            message(FATAL_ERROR "WebView2 SDK download/verification failed (${_wv2_dl}). Check the network / proxy / expected hash, then re-configure.")
        endif()
    else()
        file(SHA256 "${_wv2_pkg}" _wv2_actual_hash)
        string(TOLOWER "${WEBVIEW2_SHA256}" _wv2_expected_hash)
        if(NOT _wv2_actual_hash STREQUAL _wv2_expected_hash)
            file(REMOVE "${_wv2_pkg}")
            message(FATAL_ERROR "Cached WebView2 SDK SHA-256 mismatch (got ${_wv2_actual_hash}, expected ${_wv2_expected_hash}). Removed tampered/stale package.")
        endif()
    endif()
    message(STATUS "Extracting WebView2 SDK ...")
    file(ARCHIVE_EXTRACT INPUT "${_wv2_pkg}" DESTINATION "${_wv2_root}")
endif()

if(NOT EXISTS "${_wv2_header}" OR NOT EXISTS "${_wv2_lib}")
    message(FATAL_ERROR "WebView2 SDK missing expected files after extraction (${_wv2_header} / ${_wv2_lib}).")
endif()

add_library(webview2 STATIC IMPORTED GLOBAL)
set_target_properties(webview2 PROPERTIES
    IMPORTED_LOCATION "${_wv2_lib}"
    INTERFACE_INCLUDE_DIRECTORIES "${_wv2_inc}")
target_link_libraries(webview2 INTERFACE version shlwapi)
