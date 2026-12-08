# CMake macOS build dependencies module

include_guard(GLOBAL)

include(buildspec_common)

# Fetch auxiliary FFmpeg 8 obs-deps into .deps/ without adding it to CMAKE_PREFIX_PATH,
# so OBS 31.1 + Qt 6.8 + FFmpeg 7 remain the primary build prefix while moonlight-dec-ff8
# links cleanly against FFmpeg 8 (libavcodec.62 / libavutil.60 / libswscale.9) for OBS 33.x!
function(_ensure_ff8_deps_macos arch platform dependencies_dir)
  file(READ "${CMAKE_CURRENT_SOURCE_DIR}/buildspec.json" buildspec)
  string(JSON ff7_ver GET ${buildspec} dependencies prebuilt version)
  set(MOONLIGHT_FFMPEG7_DIR "${dependencies_dir}/obs-deps-${ff7_ver}-${arch}" CACHE PATH "FFmpeg 7 obs-deps root" FORCE)

  string(JSON ff8_data ERROR_VARIABLE err GET ${buildspec} dependencies prebuilt-ff8)
  if(err)
    return()
  endif()
  string(JSON version GET ${ff8_data} version)
  string(JSON hash ERROR_VARIABLE hash_err GET ${ff8_data} hashes ${platform})
  if(hash_err)
    return()
  endif()
  string(JSON url GET ${ff8_data} baseUrl)
  string(JSON label GET ${ff8_data} label)

  set(file "macos-deps-${version}-${arch}.tar.xz")
  set(dest "${dependencies_dir}/obs-deps-${version}-${arch}")
  set(stamp "${dependencies_dir}/.dependency_prebuilt-ff8_${arch}.sha256")

  set(need_extract TRUE)
  if(EXISTS "${dest}/lib/libavcodec.dylib" AND EXISTS "${dest}/include/libavcodec/avcodec.h" AND EXISTS "${stamp}")
    file(READ "${stamp}" existing_hash)
    string(STRIP "${existing_hash}" existing_hash)
    if(existing_hash STREQUAL "${hash}")
      set(need_extract FALSE)
    endif()
  endif()

  if(need_extract)
    message(STATUS "Setting up ${label} (${arch})")
    if(NOT EXISTS "${dependencies_dir}/${file}")
      set(full_url "${url}/${version}/${file}")
      message(STATUS "Downloading ${full_url}")
      file(DOWNLOAD "${full_url}" "${dependencies_dir}/${file}" STATUS dl_status EXPECTED_HASH SHA256=${hash})
      list(GET dl_status 0 dl_code)
      list(GET dl_status 1 dl_msg)
      if(dl_code GREATER 0)
        file(REMOVE "${dependencies_dir}/${file}")
        message(FATAL_ERROR "Unable to download ${full_url}: ${dl_msg}")
      endif()
    endif()
    file(REMOVE_RECURSE "${dest}")
    file(MAKE_DIRECTORY "${dest}")
    file(ARCHIVE_EXTRACT INPUT "${dependencies_dir}/${file}" DESTINATION "${dest}")
    file(WRITE "${stamp}" "${hash}")
    message(STATUS "Setting up ${label} (${arch}) - done")
  else()
    message(STATUS "Setting up ${label} (${arch}) - skipped")
  endif()

  set(MOONLIGHT_FFMPEG8_DIR "${dest}" CACHE PATH "FFmpeg 8 obs-deps root" FORCE)
endfunction()

# _check_dependencies_macos: Set up macOS slice for _check_dependencies
function(_check_dependencies_macos)
  set(arch universal)
  set(platform macos)

  file(READ "${CMAKE_CURRENT_SOURCE_DIR}/buildspec.json" buildspec)

  set(dependencies_dir "${CMAKE_CURRENT_SOURCE_DIR}/.deps")
  set(prebuilt_filename "macos-deps-VERSION-ARCH_REVISION.tar.xz")
  set(prebuilt_destination "obs-deps-VERSION-ARCH")
  set(qt6_filename "macos-deps-qt6-VERSION-ARCH-REVISION.tar.xz")
  set(qt6_destination "obs-deps-qt6-VERSION-ARCH")
  set(obs-studio_filename "VERSION.tar.gz")
  set(obs-studio_destination "obs-studio-VERSION")
  set(dependencies_list prebuilt qt6 obs-studio)

  _check_dependencies()
  _ensure_ff8_deps_macos("${arch}" "${platform}" "${dependencies_dir}")

  execute_process(
    COMMAND "xattr" -r -d com.apple.quarantine "${dependencies_dir}"
    RESULT_VARIABLE result
    OUTPUT_QUIET
    ERROR_QUIET
  )

  list(APPEND CMAKE_FRAMEWORK_PATH "${dependencies_dir}/Frameworks")
  set(CMAKE_FRAMEWORK_PATH ${CMAKE_FRAMEWORK_PATH} PARENT_SCOPE)
endfunction()

_check_dependencies_macos()
