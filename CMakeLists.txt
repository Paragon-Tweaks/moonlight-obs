cmake_minimum_required(VERSION 3.28...3.30)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/bootstrap.cmake" NO_POLICY_SCOPE)

project(${_name} VERSION ${_version} LANGUAGES C CXX)

option(ENABLE_FRONTEND_API "Use obs-frontend-api for UI functionality" ON)
option(ENABLE_QT "Use Qt functionality" ON)
option(MOONLIGHT_OBS_BUILD_TESTS "Build standalone protocol and decoder test suite" ON)

include(compilerconfig)
include(defaults)
include(helpers)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# --- Dependencies ---
find_package(libobs REQUIRED)
find_package(MbedTLS REQUIRED)

# Locate FFmpeg (pre-built in obs-deps on Windows/macOS; system packages on Linux)
find_path(FFMPEG_INCLUDE_DIR NAMES libavcodec/avcodec.h REQUIRED)
find_library(AVCODEC_LIBRARY NAMES avcodec REQUIRED)
find_library(AVUTIL_LIBRARY NAMES avutil REQUIRED)
find_library(SWSCALE_LIBRARY NAMES swscale REQUIRED)

# Locate nlohmann/json (header-only, pre-built in obs-deps)
find_path(NLOHMANN_JSON_INCLUDE_DIR NAMES nlohmann/json.hpp REQUIRED)

# Build upstream moonlight-common-c (unmodified git submodule) statically using MbedTLS/PSA Crypto
if(NOT TARGET mbedcrypto)
  add_library(mbedcrypto INTERFACE)
  target_link_libraries(mbedcrypto INTERFACE MbedTLS::mbedcrypto)
endif()
set(USE_MBEDTLS ON CACHE BOOL "Use MbedTLS in moonlight-common-c" FORCE)
set(MBEDCRYPTO_LIBRARY MbedTLS::mbedcrypto)
set(MBEDTLS_INCLUDE_DIRS "")
set(_saved_build_shared "${BUILD_SHARED_LIBS}")
set(BUILD_SHARED_LIBS OFF)
add_subdirectory(deps/moonlight-common-c EXCLUDE_FROM_ALL)
set(BUILD_SHARED_LIBS "${_saved_build_shared}")
if(TARGET moonlight-common-c)
  target_link_libraries(moonlight-common-c PRIVATE MbedTLS::mbedcrypto)
  if(MSVC)
    target_compile_options(moonlight-common-c PRIVATE /WX- /wd5287)
  endif()
endif()
if(TARGET enet AND MSVC)
  target_compile_options(enet PRIVATE /WX- /wd5287)
endif()

# Build vendored pugixml statically
add_library(pugixml STATIC deps/pugixml/pugixml.cpp)
target_include_directories(pugixml PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/deps/pugixml")
set_target_properties(pugixml PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
  target_compile_options(pugixml PRIVATE /WX-)
endif()

# --- Core Library (shared by OBS plugin and unit tests) ---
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
  src/stream/stream-interface.hpp
  src/stream/d3d11-zerocopy.hpp
  src/stream/d3d11-zerocopy.cpp
  src/stream/video-decoder.hpp
  src/stream/video-decoder.cpp
  src/stream/audio-decoder.hpp
  src/stream/audio-decoder.cpp
  src/stream/moonlight-session.hpp
  src/stream/moonlight-session.cpp
  src/stream/session-supervisor.hpp
  src/stream/session-supervisor.cpp
  src/update/update-checker.hpp
  src/update/update-checker.cpp
)
set_target_properties(moonlight-obs-core PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(
  moonlight-obs-core
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/deps/mdns"
    "${FFMPEG_INCLUDE_DIR}"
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
    "${AVCODEC_LIBRARY}"
    "${AVUTIL_LIBRARY}"
    "${SWSCALE_LIBRARY}"
)
if(WIN32)
  target_link_libraries(moonlight-obs-core PUBLIC ws2_32 iphlpapi bcrypt d3d11 dxgi winhttp)
  target_compile_definitions(moonlight-obs-core PUBLIC NOMINMAX _CRT_SECURE_NO_WARNINGS)
endif()

# --- OBS Studio Plugin Module ---
add_library(${CMAKE_PROJECT_NAME} MODULE)
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::libobs moonlight-obs-core)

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
endif()

set_target_properties_plugin(${CMAKE_PROJECT_NAME} PROPERTIES OUTPUT_NAME ${_name})

# --- Standalone Unit & Loopback Protocol Tests ---
if(MOONLIGHT_OBS_BUILD_TESTS)
  add_executable(moonlight-obs-tests tests/test_main.cpp)
  target_link_libraries(moonlight-obs-tests PRIVATE moonlight-obs-core)
  if(WIN32)
    target_compile_definitions(moonlight-obs-tests PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS)
  endif()
endif()
