# SPDX-License-Identifier: LGPL-2.1-or-later
cmake_minimum_required(VERSION 3.25)
# The oldest macOS the library runs on (concept 13); it has to be set before project().
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS version")
project(AudioGenie4 VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)
# Static C++ runtime on Windows (concept 10.1).
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
# All binaries of one configuration side by side, so the tests find the shared library.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin/$<CONFIG>)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin/$<CONFIG>)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib/$<CONFIG>)

# Sanitizers (GCC and Clang): -DAG4_SANITIZE=address,undefined   or   -DAG4_SANITIZE=thread
set(AG4_SANITIZE "" CACHE STRING "Sanitizers to build with: address,undefined or thread (GCC and Clang only)")
if(AG4_SANITIZE AND NOT MSVC)
  add_compile_options(-fsanitize=${AG4_SANITIZE} -fno-sanitize-recover=all -fno-omit-frame-pointer)
  add_link_options(-fsanitize=${AG4_SANITIZE})
endif()
# Fuzzing (clang only): the library is instrumented for libFuzzer's coverage, fuzz/ builds the targets
option(AG4_FUZZ "Build the libFuzzer targets in fuzz/ (clang only)" OFF)
if(AG4_FUZZ)
  add_compile_options(-fsanitize=fuzzer-no-link)
endif()

# Warnings as errors for our own code only (third-party code does not link this target).
add_library(ag4_warnings INTERFACE)
if(MSVC)
  # not for the resource compiler, which does not know them
  target_compile_options(ag4_warnings INTERFACE "$<$<COMPILE_LANGUAGE:C,CXX>:/utf-8;/W4;/WX;/external:W0>"
    "$<$<COMPILE_LANGUAGE:CXX>:/permissive-;/Zc:__cplusplus>")
else()
  target_compile_options(ag4_warnings INTERFACE -Wall -Wextra -Wpedantic -Werror)
  # With a sanitizer gcc's flow warnings give false positives (its manual advises against -Werror there; gcc 14 at -O3 in std::vector): they stay
  # visible, but do not stop that build.  The builds without a sanitizer compile the same sources with all warnings as errors.
  if(AG4_SANITIZE AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_compile_options(ag4_warnings INTERFACE $<$<COMPILE_LANGUAGE:CXX>:-Wno-error=array-bounds -Wno-error=stringop-overflow>)
  endif()
endif()

# The version of the C ABI, incremented on an incompatible change: ag4_abi_version() and the number in libag4.so.1.
set(AG4_ABI_VERSION 1)

math(EXPR AG4_VERSION_NUMBER "${PROJECT_VERSION_MAJOR}*10000 + ${PROJECT_VERSION_MINOR}*100 + ${PROJECT_VERSION_PATCH}")

set(AG4_SOURCES
  src/abi/error.cpp
  src/abi/status.cpp
  src/abi/version.cpp
  src/config/options.cpp
  src/config/tag_rules.cpp
  src/config/field_map.cpp
  src/config/values.cpp
  src/config/text.cpp
  src/config/config_api.cpp
  src/io/errors.cpp
  src/io/source.cpp
  src/io/identity.cpp
  src/io/callback_source.cpp
  src/io/artifacts.cpp
  src/io/targets.cpp
  src/io/recover_api.cpp
  src/session/handle_state.cpp
  src/session/write_registry.cpp
  src/session/call_context.cpp
  src/session/file.cpp
  src/session/edit_set.cpp
  src/core/utf8.cpp
  src/model/model.cpp
  src/formats/mpeg_frame.cpp
  src/formats/tag_extents.cpp
  src/formats/mpeg_scan.cpp
  src/formats/mpeg_vbr.cpp
  src/formats/container_tags.cpp
  src/formats/mpeg_reader.cpp
  src/formats/probe.cpp
  src/formats/riff.cpp
  src/formats/flac_frame.cpp
  src/formats/flac_metadata.cpp
  src/formats/mp4_box.cpp
  src/formats/mp4_movie.cpp
  src/formats/mp4_fragments.cpp
  src/formats/mp4_codec.cpp
  src/formats/mp4_reader.cpp
  src/formats/wav_format.cpp
  src/formats/wav_reader.cpp
  src/formats/aiff_reader.cpp
  src/formats/flac_reader.cpp
  src/formats/asf_object.cpp
  src/formats/asf_reader.cpp
  src/formats/ape_audio.cpp
  src/formats/ape_audio_reader.cpp
  src/formats/aac.cpp
  src/formats/aac_reader.cpp
  src/formats/musepack.cpp
  src/formats/musepack_reader.cpp
  src/tags/musepack_tags.cpp
  src/formats/tta.cpp
  src/formats/tta_reader.cpp
  src/formats/wavpack.cpp
  src/formats/wavpack_reader.cpp
  src/formats/ogg_page.cpp
  src/formats/ogg_headers.cpp
  src/formats/ogg_reader.cpp
  src/formats/probe_api.cpp
  src/text/encoding.cpp
  src/text/base64.cpp
  src/tags/r128_gain.cpp
  src/model/tags.cpp
  src/tags/genres.cpp
  src/tags/id3v1.cpp
  src/tags/lyrics3.cpp
  src/tags/ape.cpp
  src/tags/vorbis_comment.cpp
  src/tags/vorbis_comment_write.cpp
  src/tags/asf_attributes.cpp
  src/tags/asf_attributes_write.cpp
  src/tags/flac_picture.cpp
  src/tags/mp4_meta.cpp
  src/tags/mp4_data_atom.cpp
  src/tags/mp4_ilst_write.cpp
  src/tags/mp4_udta_write.cpp
  src/tags/mp4_mdta_write.cpp
  src/tags/mp4_udta.cpp
  src/tags/mp4_chapters.cpp
  src/tags/riff_info.cpp
  src/tags/riff_info_write.cpp
  src/tags/aiff_text_write.cpp
  src/tags/riff_bwf.cpp
  src/tags/fields.cpp
  src/tags/fields_write.cpp
  src/tags/id3v2.cpp
  src/tags/inflate.cpp
  src/tags/id3v2_frames.cpp
  src/tags/id3v2_write.cpp
  src/tags/ape_write.cpp
  src/tags/id3v1_write.cpp
  src/write/plan.cpp
  src/write/plan_regions.cpp
  src/write/mpeg_plan.cpp
  src/write/aac_plan.cpp
  src/write/tta_plan.cpp
  src/write/musepack_plan.cpp
  src/write/mp4_fragment_positions.cpp
  src/write/mp4_layout.cpp
  src/write/mp4_tag_plan.cpp
  src/write/verify_mp4.cpp
  src/write/asf_layout.cpp
  src/write/asf_tag_plan.cpp
  src/write/verify_asf.cpp
  src/write/ogg_layout.cpp
  src/write/ogg_tag_plan.cpp
  src/write/verify_ogg.cpp
  src/write/ape_audio_plan.cpp
  src/write/around_audio_plan.cpp
  src/write/mpeg_tag_plan.cpp
  src/write/flac_plan.cpp
  src/write/flac_layout.cpp
  src/write/flac_tag_plan.cpp
  src/write/field_union.cpp
  src/write/resolve_fields.cpp
  src/write/resolve_rules.cpp
  src/tags/check_field.cpp
  src/tags/mapped_fields.cpp
  src/write/iff_plan.cpp
  src/write/wav_plan.cpp
  src/write/wav_tag_plan.cpp
  src/write/wav_layout.cpp
  src/write/aiff_plan.cpp
  src/write/aiff_layout.cpp
  src/write/aiff_tag_plan.cpp
  src/write/verify_plan.cpp
  src/write/executor.cpp
  src/io/block_cache.cpp
  src/session/analyze.cpp
  src/session/batch.cpp
  src/api/open_api.cpp
  src/api/model_api.cpp
  src/api/edit_api.cpp
  src/api/field_api.cpp
  src/api/tag_api.cpp
  src/api/tag_edit_api.cpp
  src/session/ids.cpp
  src/session/tag_edits.cpp
  src/tags/values.cpp
  src/images/image_info.cpp
  src/api/picture_api.cpp
  src/digest/hashes.cpp
  src/digest/xxh3.cpp
  src/digest/digest.cpp
  src/api/batch_api.cpp
  src/api/digest_api.cpp
)

if(WIN32)
  list(APPEND AG4_SOURCES src/io/path_win32.cpp src/io/io_win32.cpp src/io/vfs_win32.cpp)
else()
  list(APPEND AG4_SOURCES src/io/io_posix.cpp src/io/vfs_posix.cpp)
  add_compile_definitions(_FILE_OFFSET_BITS=64)
endif()

# std::thread needs libpthread where it is not part of the C library (glibc before 2.34); without it a program could not link libag4.so there.
find_package(Threads REQUIRED)

function(ag4_configure target)
  target_include_directories(${target} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_compile_definitions(${target} PRIVATE
    AG4_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    AG4_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    AG4_VERSION_PATCH=${PROJECT_VERSION_PATCH}
    AG4_ABI_VERSION=${AG4_ABI_VERSION})
  target_link_libraries(${target} PRIVATE ag4_warnings puff xxhash Threads::Threads)
endfunction()

# Mark Adler's inflate (zlib contrib/puff, see third_party/puff/README.md), built without the project's warnings.
add_library(puff STATIC third_party/puff/puff.c)
target_include_directories(puff PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party/puff)
set_target_properties(puff PROPERTIES POSITION_INDEPENDENT_CODE ON)

# xxHash 0.8.3 (header only, see third_party/xxhash/README.md): a system include, so that its code is not held to the project's warnings.
add_library(xxhash INTERFACE)
target_include_directories(xxhash SYSTEM INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/xxhash)

# Static library: used by the tests (they also include internal headers).
add_library(ag4_static STATIC ${AG4_SOURCES})
ag4_configure(ag4_static)
target_compile_definitions(ag4_static PUBLIC AG4_STATIC)

# Test backends (simulated file system, fault injection, sweeps): only in the static library that the tests link.
target_sources(ag4_static PRIVATE
  src/testing/simfs.cpp
  src/testing/injecting_vfs.cpp
  src/testing/sweep.cpp
)

# Shared library: the real artifact.
add_library(ag4 SHARED ${AG4_SOURCES})
ag4_configure(ag4)
target_compile_definitions(ag4 PRIVATE AG4_BUILDING)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  # The file is libag4.so.1 and carries that name as its soname, which is what a program linked with it asks for; libag4.so is a link to it.
  set_target_properties(ag4 PROPERTIES SOVERSION ${AG4_ABI_VERSION})
endif()
if(MSVC)
  enable_language(RC)
  target_sources(ag4 PRIVATE src/abi/ag4.def src/abi/ag4.rc)
  target_compile_definitions(ag4 PRIVATE AG4_EXPORTS_BY_DEF)
endif()

enable_testing()
add_subdirectory(tests)
if(AG4_FUZZ)
  add_subdirectory(fuzz)
endif()
