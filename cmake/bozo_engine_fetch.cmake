# The BozoEngine release cmake/bozo_engine.json pins, in BozoEngine/ beside cmake/: the release's archive
# (https://github.com/TheBozos/BozoEngine/releases), SHA-256 checked, unpacked, and its version and hash written to
# BozoEngine/.release; nothing is downloaded while those match the pin (a source tree that carries the fetched
# BozoEngine/ builds offline). Included by CMakeLists.txt when BOZO_ENGINE_DIR names no other tree, or on its own:
#   cmake [-DBOZO_ENGINE_DOWNLOADS=<dir>] -P cmake/bozo_engine_fetch.cmake
# BOZO_ENGINE_DOWNLOADS is where the archive goes (default build/). The same scheme as TMB_Recomp's and
# SoulCaliburIII_Recomp's.
cmake_minimum_required(VERSION 3.20)
get_filename_component(bozo_engine_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
file(READ "${CMAKE_CURRENT_LIST_DIR}/bozo_engine.json" bozo_engine_pin)
string(JSON bozo_engine_version GET "${bozo_engine_pin}" version)
string(JSON bozo_engine_sha256 GET "${bozo_engine_pin}" sha256)
set(bozo_engine_tree "${bozo_engine_root}/BozoEngine")

set(bozo_engine_want "${bozo_engine_version} ${bozo_engine_sha256}")
set(bozo_engine_have "")
if(EXISTS "${bozo_engine_tree}/.release")
    file(READ "${bozo_engine_tree}/.release" bozo_engine_have)
    string(STRIP "${bozo_engine_have}" bozo_engine_have)
elseif(EXISTS "${bozo_engine_tree}")
    file(GLOB bozo_engine_entries "${bozo_engine_tree}/*" "${bozo_engine_tree}/.*")
    if(bozo_engine_entries)
        message(FATAL_ERROR "BozoEngine: ${bozo_engine_tree} is not a pinned release (the old submodule's checkout?): "
                            "move it away (to build on it there: -DBOZO_ENGINE_DIR=<its new place>)")
    endif()
endif()

if(NOT bozo_engine_have STREQUAL bozo_engine_want)
    if(NOT BOZO_ENGINE_DOWNLOADS)
        set(BOZO_ENGINE_DOWNLOADS "${bozo_engine_root}/build")
    endif()
    set(bozo_engine_name "BozoEngine-${bozo_engine_version}")
    set(bozo_engine_archive "${BOZO_ENGINE_DOWNLOADS}/${bozo_engine_name}.tar.gz")
    set(bozo_engine_url
        "https://github.com/TheBozos/BozoEngine/releases/download/v${bozo_engine_version}/${bozo_engine_name}.tar.gz")
    message(STATUS "BozoEngine ${bozo_engine_version}: ${bozo_engine_url}")
    file(DOWNLOAD "${bozo_engine_url}" "${bozo_engine_archive}" EXPECTED_HASH SHA256=${bozo_engine_sha256}
         TLS_VERIFY ON STATUS bozo_engine_status)
    list(GET bozo_engine_status 0 bozo_engine_code)
    if(bozo_engine_code)
        list(GET bozo_engine_status 1 bozo_engine_error)
        message(FATAL_ERROR "BozoEngine ${bozo_engine_version}: ${bozo_engine_error}")
    endif()
    set(bozo_engine_unpack "${bozo_engine_root}/.BozoEngine-unpack")
    file(REMOVE_RECURSE "${bozo_engine_tree}" "${bozo_engine_unpack}")
    file(ARCHIVE_EXTRACT INPUT "${bozo_engine_archive}" DESTINATION "${bozo_engine_unpack}")
    # Its files dated now: unpacked with the archive's own dates (the release's, older than objects built since), a
    # build made on the last release kept objects compiled against the old headers after a pin bump (Shinobido 0.7.0 ->
    # 0.7.3: two files built on the old renderer.h, objects and the HUD missing from the picture).
    file(GLOB_RECURSE bozo_engine_files LIST_DIRECTORIES false "${bozo_engine_unpack}/*")
    file(TOUCH_NOCREATE ${bozo_engine_files})
    file(WRITE "${bozo_engine_unpack}/${bozo_engine_name}/.release" "${bozo_engine_want}\n")
    file(RENAME "${bozo_engine_unpack}/${bozo_engine_name}" "${bozo_engine_tree}")
    file(REMOVE_RECURSE "${bozo_engine_unpack}")
endif()
