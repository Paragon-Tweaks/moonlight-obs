# CMake Windows build dependencies module

include_guard(GLOBAL)

include(buildspec_common)

# Fetch auxiliary FFmpeg 8 obs-deps into .deps/ without adding it to CMAKE_PREFIX_PATH,
# so OBS 31.1 + Qt 6.8 + FFmpeg 7 remain the primary build prefix while moonlight-dec-ff8
# links cleanly against FFmpeg 8 (avcodec-62 / avutil-60 / swscale-9) for OBS 33.x!
function(_ensure_ff8_deps_windows arch platform dependencies_dir)
  file(READ "${CMAKE_CURRENT_SOURCE_DIR}/buildspec.json" buildspec)
  string(JSON ff7_ver GET ${buildspec} dependencies prebuilt version)
  set(MOONLIGHT_FFMPEG7_DIR "${dependencies_dir}/obs-deps-${ff7_ver}-${arch}" CACHE PATH "FFmpeg 7 obs-deps root" FORCE)

  string(JSON ff8_data ERROR_VARIABLE err GET ${buildspec} dependencies prebuilt-ff8)
  if(err)
    return()
  endif()
  string(JSON version GET ${ff8_data} version)
  string(JSON hash GET ${ff8_data} hashes ${platform})
  string(JSON url GET ${ff8_data} baseUrl)
  string(JSON label GET ${ff8_data} label)

  set(file "windows-deps-${version}-${arch}.zip")
  set(dest "${dependencies_dir}/obs-deps-${version}-${arch}")
  set(stamp "${dependencies_dir}/.dependency_prebuilt-ff8_${arch}.sha256")

  set(need_extract TRUE)
  if(EXISTS "${dest}/bin/avcodec-62.dll" AND EXISTS "${dest}/include/libavcodec/avcodec.h")
    set(need_extract FALSE)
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

# _check_dependencies_windows: Set up Windows slice for _check_dependencies
function(_check_dependencies_windows)
  set(arch ${CMAKE_VS_PLATFORM_NAME})
  set(platform windows-${arch})

  set(dependencies_dir "${CMAKE_CURRENT_SOURCE_DIR}/.deps")
  set(prebuilt_filename "windows-deps-VERSION-ARCH-REVISION.zip")
  set(prebuilt_destination "obs-deps-VERSION-ARCH")
  set(qt6_filename "windows-deps-qt6-VERSION-ARCH-REVISION.zip")
  set(qt6_destination "obs-deps-qt6-VERSION-ARCH")
  set(obs-studio_filename "VERSION.zip")
  set(obs-studio_destination "obs-studio-VERSION")
  set(dependencies_list prebuilt qt6 obs-studio)

  _check_dependencies()
  _ensure_ff8_deps_windows("${arch}" "${platform}" "${dependencies_dir}")
endfunction()

_check_dependencies_windows()
