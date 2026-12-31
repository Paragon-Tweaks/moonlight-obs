cmake_minimum_required(VERSION 3.28...3.30)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/bootstrap.cmake" NO_POLICY_SCOPE)

project(${_name} VERSION ${_version} LANGUAGES C CXX)

option(ENABLE_FRONTEND_API "Use obs-frontend-api for UI functionality" ON)
option(ENABLE_QT "Use Qt functionality" ON)
option(MOONLIGHT_OBS_BUILD_TESTS "Build standalone protocol and decoder test suite" ON)
option(MOONLIGHT_OBS_BUILD_SENDER "Build standalone Gaming PC Moonlight OBS Sender pairing app" ON)

if(UNIX AND NOT APPLE)
  set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Native Moonlight/Sunshine OBS Studio plugin and Gaming PC Sender companion app")
  set(CPACK_DEBIAN_PACKAGE_SECTION "video")
  set(CPACK_DEBIAN_PACKAGE_HOMEPAGE "https://github.com/Paragon-Tweaks/moonlight-obs")
endif()

include(compilerconfig)
include(defaults)
include(helpers)

# Security Development Lifecycle checks (/sdl) for our own targets only (not vendored third-party code)
function(moonlight_enable_sdl target_name)
  if(MSVC)
    target_compile_options(${target_name} PRIVATE /sdl)
  elseif(XCODE)
    target_compile_options(${target_name} PRIVATE -Wno-error=shorten-64-to-32)
  endif()
endfunction()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# --- Dependencies ---
find_package(libobs REQUIRED)
if(APPLE)
  # Link Universal MbedTLS 3.6.4 dylibs from obs-deps (@rpath/libmbed*.dylib, identical ABI across OBS 31/32/33)
  # using NO_DEFAULT_PATH so Homebrew single-arch libraries can never leak into the Universal binary.
  set(MBEDTLS_INCLUDE_DIR "${MOONLIGHT_FFMPEG7_DIR}/include")
  find_library(MBEDTLS_LIBRARY NAMES mbedtls PATHS "${MOONLIGHT_FFMPEG7_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
  find_library(MBEDX509_LIBRARY NAMES mbedx509 PATHS "${MOONLIGHT_FFMPEG7_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
  find_library(MBEDCRYPTO_LIBRARY NAMES mbedcrypto PATHS "${MOONLIGHT_FFMPEG7_DIR}/lib" NO_DEFAULT_PATH REQUIRED)

  add_library(MbedTLS::mbedcrypto SHARED IMPORTED)
  set_target_properties(
    MbedTLS::mbedcrypto
    PROPERTIES IMPORTED_LOCATION "${MBEDCRYPTO_LIBRARY}" INTERFACE_INCLUDE_DIRECTORIES "${MBEDTLS_INCLUDE_DIR}"
  )
  add_library(MbedTLS::mbedx509 SHARED IMPORTED)
  set_target_properties(
    MbedTLS::mbedx509
    PROPERTIES IMPORTED_LOCATION "${MBEDX509_LIBRARY}" INTERFACE_LINK_LIBRARIES "MbedTLS::mbedcrypto"
  )
  add_library(MbedTLS::mbedtls SHARED IMPORTED)
  set_target_properties(
    MbedTLS::mbedtls
    PROPERTIES IMPORTED_LOCATION "${MBEDTLS_LIBRARY}" INTERFACE_LINK_LIBRARIES "MbedTLS::mbedx509;MbedTLS::mbedcrypto"
  )
  find_package(CURL REQUIRED)
  find_package(Threads REQUIRED)
else()
  # On rolling Linux distros (e.g., Arch / CachyOS) where mbedtls 4.x (TF-PSA-Crypto) coexists with
  # mbedtls3 (which obs-studio itself links), prefer mbedtls3 first so moonlight-obs matches OBS's ABI.
  if(UNIX AND NOT APPLE)
    foreach(_mbed3_dir IN ITEMS "/usr/lib/mbedtls3/cmake/MbedTLS" "/usr/lib64/mbedtls3/cmake/MbedTLS" "/usr/local/lib/mbedtls3/cmake/MbedTLS")
      if(EXISTS "${_mbed3_dir}/MbedTLSConfig.cmake")
        find_package(MbedTLS CONFIG QUIET PATHS "${_mbed3_dir}" NO_DEFAULT_PATH)
        if(TARGET MbedTLS::mbedtls AND TARGET MbedTLS::mbedcrypto)
          message(STATUS "Using MbedTLS 3.x from ${_mbed3_dir} (matches OBS Studio ABI)")
          break()
        endif()
      endif()
    endforeach()
  endif()

  if(NOT TARGET MbedTLS::mbedtls OR NOT TARGET MbedTLS::mbedcrypto)
    find_package(MbedTLS QUIET)
  endif()

  if(NOT TARGET MbedTLS::mbedtls OR NOT TARGET MbedTLS::mbedcrypto)
    find_path(
      MBEDTLS_INCLUDE_DIR
      NAMES mbedtls/ssl.h
      HINTS /usr/include/mbedtls3 /usr/local/include/mbedtls3
    )
    find_library(
      MBEDTLS_LIBRARY
      NAMES mbedtls
      HINTS /usr/lib/mbedtls3 /usr/lib64/mbedtls3 /usr/local/lib/mbedtls3
    )
    find_library(
      MBEDX509_LIBRARY
      NAMES mbedx509
      HINTS /usr/lib/mbedtls3 /usr/lib64/mbedtls3 /usr/local/lib/mbedtls3
    )
    find_library(
      MBEDCRYPTO_LIBRARY
      NAMES mbedcrypto
      HINTS /usr/lib/mbedtls3 /usr/lib64/mbedtls3 /usr/local/lib/mbedtls3
    )

    if(NOT MBEDTLS_INCLUDE_DIR OR NOT MBEDTLS_LIBRARY OR NOT MBEDX509_LIBRARY OR NOT MBEDCRYPTO_LIBRARY)
      message(
        FATAL_ERROR
        "MbedTLS 2.x or 3.x (with mbedtls, mbedx509, and mbedcrypto) is required. "
        "On Arch/CachyOS install 'mbedtls3' (already pulled in by obs-studio); on Debian/Ubuntu install 'libmbedtls-dev'."
      )
    endif()

    if(EXISTS "${MBEDTLS_INCLUDE_DIR}/mbedtls/build_info.h")
      file(READ "${MBEDTLS_INCLUDE_DIR}/mbedtls/build_info.h" _mbed_build_info)
      if(_mbed_build_info MATCHES "#define[ \t]+MBEDTLS_VERSION_MAJOR[ \t]+4")
        message(
          FATAL_ERROR
          "Found MbedTLS 4.x in ${MBEDTLS_INCLUDE_DIR}, which removed legacy TLS/X.509/RSA APIs. "
          "Install 'mbedtls3' (on Arch/CachyOS) or pass -DMbedTLS_DIR=/usr/lib/mbedtls3/cmake/MbedTLS."
        )
      endif()
    endif()

    if(NOT TARGET MbedTLS::mbedcrypto)
      add_library(MbedTLS::mbedcrypto UNKNOWN IMPORTED)
      set_target_properties(
        MbedTLS::mbedcrypto
        PROPERTIES IMPORTED_LOCATION "${MBEDCRYPTO_LIBRARY}" INTERFACE_INCLUDE_DIRECTORIES "${MBEDTLS_INCLUDE_DIR}"
      )
    endif()
    if(NOT TARGET MbedTLS::mbedx509)
      add_library(MbedTLS::mbedx509 UNKNOWN IMPORTED)
      set_target_properties(
        MbedTLS::mbedx509
        PROPERTIES IMPORTED_LOCATION "${MBEDX509_LIBRARY}" INTERFACE_LINK_LIBRARIES "MbedTLS::mbedcrypto"
      )
    endif()
    if(NOT TARGET MbedTLS::mbedtls)
      add_library(MbedTLS::mbedtls UNKNOWN IMPORTED)
      set_target_properties(
        MbedTLS::mbedtls
        PROPERTIES IMPORTED_LOCATION "${MBEDTLS_LIBRARY}" INTERFACE_LINK_LIBRARIES "MbedTLS::mbedx509;MbedTLS::mbedcrypto"
      )
    endif()
  endif()
endif()

if(UNIX AND NOT APPLE)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET libavcodec libavutil libswscale)
  find_package(CURL REQUIRED)
  find_package(OpenSSL REQUIRED)
  find_package(Threads REQUIRED)
endif()

# Locate nlohmann/json (header-only, pre-built in obs-deps or system package)
find_path(NLOHMANN_JSON_INCLUDE_DIR NAMES nlohmann/json.hpp REQUIRED)

# Build upstream moonlight-common-c (unmodified git submodule) statically
# Windows and macOS obs-deps ship MbedTLS 3.x (with PSA AEAD); Linux distros like Ubuntu 24.04 ship MbedTLS 2.28 + OpenSSL 3.x
if(WIN32 OR APPLE)
  if(NOT TARGET mbedcrypto)
    add_library(mbedcrypto INTERFACE)
    target_link_libraries(mbedcrypto INTERFACE MbedTLS::mbedcrypto)
  endif()
  set(USE_MBEDTLS ON CACHE BOOL "Use MbedTLS in moonlight-common-c" FORCE)
  set(MBEDCRYPTO_LIBRARY MbedTLS::mbedcrypto)
  set(MBEDTLS_INCLUDE_DIRS "")
else()
  set(USE_MBEDTLS OFF CACHE BOOL "Use OpenSSL in moonlight-common-c on Linux" FORCE)
endif()
if(
  NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/deps/moonlight-common-c/CMakeLists.txt"
  OR NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/deps/moonlight-common-c/enet/CMakeLists.txt"
)
  message(
    FATAL_ERROR
    "Missing git submodules under deps/moonlight-common-c (including nested enet/nanors). "
    "Clone with 'git clone --recursive' or run 'git submodule update --init --recursive'."
  )
endif()
set(_saved_build_shared "${BUILD_SHARED_LIBS}")
set(BUILD_SHARED_LIBS OFF)
add_subdirectory(deps/moonlight-common-c EXCLUDE_FROM_ALL)
set(BUILD_SHARED_LIBS "${_saved_build_shared}")
if(TARGET moonlight-common-c)
  if(WIN32 OR APPLE)
    target_link_libraries(moonlight-common-c PRIVATE MbedTLS::mbedcrypto)
  endif()
  set_target_properties(moonlight-common-c PROPERTIES COMPILE_WARNING_AS_ERROR OFF)
  if(MSVC)
    target_compile_options(moonlight-common-c PRIVATE /WX- /wd5287)
  else()
    target_compile_options(moonlight-common-c PRIVATE -Wno-error -Wno-unused-parameter)
  endif()
  if(XCODE)
    set_target_properties(
      moonlight-common-c
      PROPERTIES
        XCODE_ATTRIBUTE_GCC_TREAT_WARNINGS_AS_ERRORS NO
        XCODE_ATTRIBUTE_GCC_WARN_64_TO_32_BIT_CONVERSION NO
    )
  endif()
endif()
if(TARGET enet)
  set_target_properties(enet PROPERTIES COMPILE_WARNING_AS_ERROR OFF)
  if(MSVC)
    target_compile_options(enet PRIVATE /WX- /wd5287)
  else()
    target_compile_options(enet PRIVATE -Wno-error -Wno-unused-parameter)
  endif()
  if(XCODE)
    set_target_properties(
      enet
      PROPERTIES
        XCODE_ATTRIBUTE_GCC_TREAT_WARNINGS_AS_ERRORS NO
        XCODE_ATTRIBUTE_GCC_WARN_64_TO_32_BIT_CONVERSION NO
    )
  endif()
endif()

# Build vendored pugixml statically
add_library(pugixml STATIC deps/pugixml/pugixml.cpp)
target_include_directories(pugixml PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/deps/pugixml")
set_target_properties(pugixml PROPERTIES POSITION_INDEPENDENT_CODE ON COMPILE_WARNING_AS_ERROR OFF)
if(MSVC)
  target_compile_options(pugixml PRIVATE /WX-)
else()
  target_compile_options(pugixml PRIVATE -Wno-error)
endif()
if(XCODE)
  set_target_properties(
    pugixml
    PROPERTIES
      XCODE_ATTRIBUTE_GCC_TREAT_WARNINGS_AS_ERRORS NO
      XCODE_ATTRIBUTE_GCC_WARN_64_TO_32_BIT_CONVERSION NO
  )
endif()

# --- Dynamic FFmpeg Sidecar Decoder Backends (Universal OBS 31/32 FFmpeg 7 + OBS 33 FFmpeg 8) ---
function(add_moonlight_codec_backend target_name backend_label ffmpeg_root)
  if(NOT EXISTS "${ffmpeg_root}/include/libavcodec/avcodec.h")
    message(FATAL_ERROR "Missing FFmpeg headers for ${target_name} in ${ffmpeg_root}")
  endif()

  find_library(${target_name}_AVCODEC NAMES avcodec PATHS "${ffmpeg_root}/bin" "${ffmpeg_root}/lib" NO_DEFAULT_PATH REQUIRED)
  find_library(${target_name}_AVUTIL NAMES avutil PATHS "${ffmpeg_root}/bin" "${ffmpeg_root}/lib" NO_DEFAULT_PATH REQUIRED)
  find_library(${target_name}_SWSCALE NAMES swscale PATHS "${ffmpeg_root}/bin" "${ffmpeg_root}/lib" NO_DEFAULT_PATH REQUIRED)

  add_library(
    ${target_name}
    SHARED
    src/stream/codec-types.hpp
    src/stream/codec-backend-abi.hpp
    src/stream/codec-backend-exports.cpp
    src/stream/d3d11-zerocopy.hpp
    src/stream/d3d11-zerocopy.cpp
    src/stream/video-decoder.hpp
    src/stream/video-decoder.cpp
    src/stream/audio-decoder.hpp
    src/stream/audio-decoder.cpp
  )
  target_include_directories(
    ${target_name}
    PRIVATE
      "${CMAKE_CURRENT_SOURCE_DIR}/src"
      "${CMAKE_CURRENT_SOURCE_DIR}/deps/moonlight-common-c/src"
      "${ffmpeg_root}/include"
  )
  target_compile_definitions(
    ${target_name}
    PRIVATE
      MOONLIGHT_WITH_FFMPEG=1
      MOONLIGHT_BACKEND_LABEL="${backend_label}"
      $<$<BOOL:${WIN32}>:NOMINMAX;_CRT_SECURE_NO_WARNINGS>
  )
  target_link_libraries(
    ${target_name}
    PRIVATE
      "${${target_name}_AVCODEC}"
      "${${target_name}_AVUTIL}"
      "${${target_name}_SWSCALE}"
      $<$<BOOL:${WIN32}>:d3d11;dxgi>
  )
  set_target_properties(
    ${target_name}
    PROPERTIES
      OUTPUT_NAME "${target_name}"
      PREFIX ""
  )
  if(APPLE)
    set_target_properties(
      ${target_name}
      PROPERTIES
        SUFFIX ".dylib"
        INSTALL_NAME_DIR "@loader_path"
        BUILD_WITH_INSTALL_NAME_DIR TRUE
        XCODE_ATTRIBUTE_INSTALL_PATH "@loader_path"
        XCODE_ATTRIBUTE_LD_RUNPATH_SEARCH_PATHS "@executable_path/../Frameworks"
    )
  endif()
  moonlight_enable_sdl(${target_name})
endfunction()

if(WIN32 OR APPLE)
  add_moonlight_codec_backend(moonlight-dec-ff7 "FFmpeg 7" "${MOONLIGHT_FFMPEG7_DIR}")
  add_moonlight_codec_backend(moonlight-dec-ff8 "FFmpeg 8" "${MOONLIGHT_FFMPEG8_DIR}")
endif()

# --- Core Library (ZERO FFmpeg link dependencies; shared by OBS plugin & tests) ---
add_library(
  moonlight-obs-core
  STATIC
  src/config/plugin-config.hpp
  src/config/plugin-config.cpp
  src/config/identity-manager.hpp
  src/config/identity-manager.cpp
  src/network/nv-http.hpp
  src/network/nv-http.cpp
  src/network/nv-pairing.hpp
  src/network/nv-pairing.cpp
  src/network/host-discovery.hpp
  src/network/host-discovery.cpp
  src/stream/codec-types.hpp
  src/stream/codec-backend-abi.hpp
  src/stream/codec-proxy.hpp
  src/stream/codec-proxy.cpp
  src/stream/frame-pacer.hpp
  src/stream/stream-interface.hpp
  src/stream/d3d11-zerocopy.hpp
  src/stream/d3d11-zerocopy.cpp
  src/stream/moonlight-session.hpp
  src/stream/moonlight-session.cpp
  src/stream/session-supervisor.hpp
  src/stream/session-supervisor.cpp
  src/update/update-checker.hpp
  src/update/update-checker.cpp
)
set_target_properties(moonlight-obs-core PROPERTIES POSITION_INDEPENDENT_CODE ON)
moonlight_enable_sdl(moonlight-obs-core)
target_include_directories(
  moonlight-obs-core
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/deps/mdns"
    "${NLOHMANN_JSON_INCLUDE_DIR}"
)
target_link_libraries(
  moonlight-obs-core
  PUBLIC
    moonlight-common-c
    pugixml
    MbedTLS::mbedtls
    MbedTLS::mbedx509
    MbedTLS::mbedcrypto
)
if(WIN32)
  target_link_libraries(moonlight-obs-core PUBLIC ws2_32 iphlpapi bcrypt d3d11 dxgi winhttp wintrust crypt32)
  target_compile_definitions(moonlight-obs-core PUBLIC NOMINMAX _CRT_SECURE_NO_WARNINGS)
elseif(APPLE)
  # On macOS, load FFmpeg 7 / FFmpeg 8 dynamically via moonlight-dec-ff7.dylib / moonlight-dec-ff8.dylib
  # so a single Universal plugin bundle runs natively on OBS Studio 31, 32, and 33.
  target_compile_definitions(moonlight-obs-core PRIVATE MOONLIGHT_WITH_CURL=1)
  target_link_libraries(moonlight-obs-core PUBLIC CURL::libcurl Threads::Threads)
else()
  # On Linux, link system FFmpeg directly in-process via the same CodecBackend ABI
  target_sources(
    moonlight-obs-core
    PRIVATE
      src/stream/codec-backend-exports.cpp
      src/stream/video-decoder.hpp
      src/stream/video-decoder.cpp
      src/stream/audio-decoder.hpp
      src/stream/audio-decoder.cpp
  )
  target_include_directories(
    moonlight-obs-core
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/deps/moonlight-common-c/src"
  )
  target_compile_definitions(
    moonlight-obs-core
    PRIVATE
      MOONLIGHT_INPROCESS_CODEC_BACKEND=1
      MOONLIGHT_WITH_FFMPEG=1
      MOONLIGHT_WITH_CURL=1
      MOONLIGHT_BACKEND_LABEL="System FFmpeg"
  )
  target_link_libraries(moonlight-obs-core PUBLIC PkgConfig::FFMPEG CURL::libcurl Threads::Threads)
endif()

# --- OBS Studio Plugin Module (built against OBS 31.1 + Qt 6.8 for universal OBS 31/32/33 loading) ---
add_library(${CMAKE_PROJECT_NAME} MODULE)
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::libobs moonlight-obs-core)
moonlight_enable_sdl(${CMAKE_PROJECT_NAME})

if(ENABLE_FRONTEND_API)
  find_package(obs-frontend-api REQUIRED)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::obs-frontend-api)
endif()

if(ENABLE_QT)
  find_package(Qt6 COMPONENTS Widgets Core REQUIRED)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE Qt6::Core Qt6::Widgets)
  target_compile_options(
    ${CMAKE_PROJECT_NAME}
    PRIVATE $<$<C_COMPILER_ID:Clang,AppleClang>:-Wno-quoted-include-in-framework-header -Wno-comma>
  )
  set_target_properties(
    ${CMAKE_PROJECT_NAME}
    PROPERTIES AUTOMOC ON AUTOUIC ON AUTORCC ON
  )
endif()

target_sources(
  ${CMAKE_PROJECT_NAME}
  PRIVATE
    src/plugin-main.cpp
    src/obs/moonlight-source.hpp
    src/obs/moonlight-source.cpp
    src/ui/pair-dialog.hpp
    src/ui/pair-dialog.cpp
    src/ui/settings-dialog.hpp
    src/ui/settings-dialog.cpp
    src/ui/update-dialog.hpp
    src/ui/update-dialog.cpp
)
if(WIN32)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE shell32)
  add_dependencies(${CMAKE_PROJECT_NAME} moonlight-dec-ff7 moonlight-dec-ff8)
elseif(APPLE)
  add_dependencies(${CMAKE_PROJECT_NAME} moonlight-dec-ff7 moonlight-dec-ff8)
  # Copy FFmpeg 7 and FFmpeg 8 sidecar dylibs into moonlight-obs.plugin/Contents/Frameworks/
  # BEFORE set_target_properties_plugin() registers its POST_BUILD copy to rundir/.
  add_custom_command(
    TARGET ${CMAKE_PROJECT_NAME}
    POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_BUNDLE_DIR:${CMAKE_PROJECT_NAME}>/Contents/Frameworks"
    COMMAND
      "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:moonlight-dec-ff7>"
      "$<TARGET_BUNDLE_DIR:${CMAKE_PROJECT_NAME}>/Contents/Frameworks/moonlight-dec-ff7.dylib"
    COMMAND
      "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:moonlight-dec-ff8>"
      "$<TARGET_BUNDLE_DIR:${CMAKE_PROJECT_NAME}>/Contents/Frameworks/moonlight-dec-ff8.dylib"
    COMMENT "Embed FFmpeg 7 and FFmpeg 8 decoder sidecars into ${CMAKE_PROJECT_NAME}.plugin"
    VERBATIM
  )
endif()

set_target_properties_plugin(${CMAKE_PROJECT_NAME} PROPERTIES OUTPUT_NAME ${_name})

# --- Standalone Unit & Loopback Protocol Tests ---
if(MOONLIGHT_OBS_BUILD_TESTS)
  add_executable(moonlight-obs-tests tests/test_main.cpp src/sender/sender-i18n.hpp src/sender/sender-i18n.cpp)
  target_link_libraries(moonlight-obs-tests PRIVATE moonlight-obs-core)
  target_compile_definitions(moonlight-obs-tests PRIVATE MOONLIGHT_OBS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  moonlight_enable_sdl(moonlight-obs-tests)
  if(WIN32)
    target_sources(moonlight-obs-tests PRIVATE src/sender/sunshine-api.hpp src/sender/sunshine-api.cpp)
    target_link_libraries(moonlight-obs-tests PRIVATE wtsapi32 advapi32)
    target_compile_definitions(moonlight-obs-tests PRIVATE UNICODE _UNICODE NOMINMAX _CRT_SECURE_NO_WARNINGS)
    add_dependencies(moonlight-obs-tests moonlight-dec-ff7 moonlight-dec-ff8)

    # Opt-in only. A CPU-signalled fence pauses one private D3D11 queue.
    add_executable(moonlight-frame-order EXCLUDE_FROM_ALL tests/frame-order.cpp src/stream/d3d11-zerocopy.cpp)
    target_include_directories(moonlight-frame-order PRIVATE src/stream deps/moonlight-common-c/src)
    target_compile_definitions(moonlight-frame-order PRIVATE NOMINMAX UNICODE _UNICODE)
    target_link_libraries(moonlight-frame-order PRIVATE d3d11 d3d12 dxgi winmm)
    moonlight_enable_sdl(moonlight-frame-order)
  elseif(APPLE)
    add_dependencies(moonlight-obs-tests moonlight-dec-ff7 moonlight-dec-ff8)
    # Disable Hardened Runtime on the standalone test binary (never shipped) so CI can isolate FF7 vs FF8 via DYLD_LIBRARY_PATH
    set_target_properties(
      moonlight-obs-tests
      PROPERTIES
        XCODE_ATTRIBUTE_ENABLE_HARDENED_RUNTIME NO
        XCODE_ATTRIBUTE_CODE_SIGN_IDENTITY "-"
        XCODE_ATTRIBUTE_OTHER_CODE_SIGN_FLAGS ""
    )
  elseif(UNIX AND NOT APPLE)
    target_sources(moonlight-obs-tests PRIVATE src/sender/sunshine-api.hpp src/sender/sunshine-api-linux.cpp)
    target_link_libraries(moonlight-obs-tests PRIVATE OpenSSL::Crypto)
  endif()
endif()

# --- Gaming PC Native Pairing & Host Companion App ---
if(WIN32 AND MOONLIGHT_OBS_BUILD_SENDER)
  add_executable(
    MoonlightOBS-Sender
    WIN32
    src/sender/sunshine-api.hpp
    src/sender/sunshine-api.cpp
    src/sender/sender-i18n.hpp
    src/sender/sender-i18n.cpp
    src/sender/sender-main.cpp
    src/sender/sender.rc
    src/update/update-checker.hpp
    src/update/update-checker.cpp
  )
  target_include_directories(
    MoonlightOBS-Sender
    PRIVATE
      "${CMAKE_CURRENT_SOURCE_DIR}/src"
      "${NLOHMANN_JSON_INCLUDE_DIR}"
  )
  target_compile_definitions(
    MoonlightOBS-Sender
    PRIVATE
      UNICODE
      _UNICODE
      NOMINMAX
      _CRT_SECURE_NO_WARNINGS
      MOONLIGHT_SENDER_VERSION="${CMAKE_PROJECT_VERSION}"
  )
  target_link_libraries(
    MoonlightOBS-Sender
    PRIVATE
      ws2_32
      iphlpapi
      bcrypt
      crypt32
      wintrust
      wtsapi32
      dxgi
      winhttp
      dwmapi
      uxtheme
      gdiplus
      comctl32
      shell32
      ole32
      advapi32
  )
  # Statically link VC++ CRT so MoonlightOBS-Sender.exe runs on bare Gaming PCs without needing VC++ Redist!
  if(MSVC)
    set_target_properties(MoonlightOBS-Sender PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    # /DEPENDENTLOADFLAG:0x800 = LOAD_LIBRARY_SEARCH_SYSTEM32 for all static imports (no app-dir/CWD DLL planting)
    target_link_options(MoonlightOBS-Sender PRIVATE /MANIFEST:NO /DEPENDENTLOADFLAG:0x800)
  endif()
  moonlight_enable_sdl(MoonlightOBS-Sender)
elseif(UNIX AND NOT APPLE AND MOONLIGHT_OBS_BUILD_SENDER AND ENABLE_QT)
  add_executable(
    moonlight-obs-sender
    src/sender/sunshine-api.hpp
    src/sender/sunshine-api-linux.cpp
    src/sender/sender-i18n.hpp
    src/sender/sender-i18n.cpp
    src/sender/sender-qt-main.cpp
    src/update/update-checker.hpp
    src/update/update-checker.cpp
  )
  target_include_directories(
    moonlight-obs-sender
    PRIVATE
      "${CMAKE_CURRENT_SOURCE_DIR}/src"
      "${NLOHMANN_JSON_INCLUDE_DIR}"
  )
  target_compile_definitions(
    moonlight-obs-sender
    PRIVATE
      MOONLIGHT_WITH_CURL=1
      MOONLIGHT_SENDER_VERSION="${CMAKE_PROJECT_VERSION}"
  )
  target_link_libraries(moonlight-obs-sender PRIVATE Qt6::Core Qt6::Widgets CURL::libcurl OpenSSL::Crypto Threads::Threads)
  set_target_properties(moonlight-obs-sender PROPERTIES AUTOMOC ON)
  install(TARGETS moonlight-obs-sender RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/packaging/linux/moonlight-obs-sender.desktop")
    install(
      FILES "${CMAKE_CURRENT_SOURCE_DIR}/packaging/linux/moonlight-obs-sender.desktop"
      DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/applications"
    )
  endif()
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/assets/app.png")
    install(
      FILES "${CMAKE_CURRENT_SOURCE_DIR}/assets/app.png"
      DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/icons/hicolor/512x512/apps"
      RENAME "moonlight-obs-sender.png"
    )
  endif()
endif()
