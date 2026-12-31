# SPDX-License-Identifier: LGPL-2.1-or-later
find_package(Python3 COMPONENTS Interpreter REQUIRED)

add_library(catch2 STATIC third_party/catch2/catch_amalgamated.cpp)
target_include_directories(catch2 SYSTEM PUBLIC third_party)

set(AG4_GENERATED_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
add_custom_command(
  OUTPUT ${AG4_GENERATED_DIR}/checked_reference.inc
  COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/check/gen_checked_cases.py ${AG4_GENERATED_DIR}/checked_reference.inc
  DEPENDS ${PROJECT_SOURCE_DIR}/tools/check/gen_checked_cases.py
  COMMENT "Generating the checked-arithmetic reference table")

add_custom_command(
  OUTPUT ${AG4_GENERATED_DIR}/mpeg_header_cases.inc
  COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/check/gen_mpeg_cases.py ${AG4_GENERATED_DIR}/mpeg_header_cases.inc
  DEPENDS ${PROJECT_SOURCE_DIR}/tools/check/gen_mpeg_cases.py
  COMMENT "Generating the MPEG frame header reference table")

add_custom_command(
  OUTPUT ${AG4_GENERATED_DIR}/cp1252_reference.inc
  COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/check/gen_cp1252_cases.py ${AG4_GENERATED_DIR}/cp1252_reference.inc
  DEPENDS ${PROJECT_SOURCE_DIR}/tools/check/gen_cp1252_cases.py
  COMMENT "Generating the Windows-1252 reference table")

add_custom_command(
  OUTPUT ${AG4_GENERATED_DIR}/hash_cases.inc
  COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/check/gen_hash_cases.py ${AG4_GENERATED_DIR}/hash_cases.inc
  DEPENDS ${PROJECT_SOURCE_DIR}/tools/check/gen_hash_cases.py
  COMMENT "Generating the MD5 and SHA-256 reference table")

add_executable(ag4_tests
  test_checked_reference.cpp
  test_checked.cpp
  test_limits.cpp
  test_budget.cpp
  test_config_constants.cpp
  test_enums.cpp
  test_model.cpp
  test_mpeg_frame.cpp
  test_tag_extents.cpp
  test_mpeg_scan.cpp
  test_mpeg_vbr.cpp
  test_mpeg_reader.cpp
  test_probe.cpp
  test_text.cpp
  test_tags_model.cpp
  test_id3v1.cpp
  test_lyrics3.cpp
  test_ape.cpp
  test_fields.cpp
  test_id3v2.cpp
  test_inflate.cpp
  test_id3v2_frames.cpp
  test_tags_reader.cpp
  test_tag_memory.cpp
  test_analyze.cpp
  test_open_api.cpp
  test_model_api.cpp
  test_field_api.cpp
  test_tag_api.cpp
  test_image_info.cpp
  test_picture_api.cpp
  test_hashes.cpp
  test_batch.cpp
  test_digest.cpp
  test_fuzz_regressions.cpp
  ${AG4_GENERATED_DIR}/hash_cases.inc
  ${AG4_GENERATED_DIR}/cp1252_reference.inc
  ${AG4_GENERATED_DIR}/mpeg_header_cases.inc
  test_config_options.cpp
  test_config_values.cpp
  test_tag_rules.cpp
  test_field_map.cpp
  test_field_map_save.cpp
  test_tag_rules_save.cpp
  test_other_tags_stay.cpp
  test_config_text.cpp
  test_config_api.cpp
  test_errors.cpp
  test_source.cpp
  test_identity.cpp
  test_utf8.cpp
  test_file_source.cpp
  test_callback_source.cpp
  test_simfs.cpp
  test_injecting_vfs.cpp
  test_sweep.cpp
  test_toy_writers.cpp
  test_handle_state.cpp
  test_write_registry.cpp
  test_call_context.cpp
  test_file.cpp
  test_edit_set.cpp
  test_id3v2_write.cpp
  test_ape_write.cpp
  test_id3v1_write.cpp
  test_vorbis_comment_write.cpp
  test_riff_info_write.cpp
  test_aiff_text_write.cpp
  test_write_plan.cpp
  test_write_patch.cpp
  test_verify_plan.cpp
  test_flac_plan.cpp
  test_flac_layout.cpp
  test_wav_layout.cpp
  test_flac_tag_plan.cpp
  test_wav_plan.cpp
  test_wav_tag_plan.cpp
  test_aiff_layout.cpp
  test_aiff_tag_plan.cpp
  test_aiff_plan.cpp
  test_executor.cpp
  test_write_sweeps.cpp
  test_save_api.cpp
  test_tag_edit_api.cpp
  test_tag_edit_pictures.cpp
  test_tag_edit_sweeps.cpp
  test_tag_edits.cpp
  test_set_field_vectors.cpp
  test_set_field.cpp
  test_check_tags_at_end.cpp
  test_mpeg_tag_plan.cpp
  test_aac_save.cpp
  test_tta_save.cpp
  test_musepack_save.cpp
  test_outer_tags_save.cpp
  test_ape_audio_save.cpp
  test_ape_audio_plan.cpp
  test_native_vfs.cpp
  test_identity_matrix.cpp
  test_replace_facts.cpp
  test_artifacts.cpp
  test_vfs_metadata.cpp
  test_targets.cpp
  test_real_sweeps.cpp
  windows_no_dialogs.cpp
  ${AG4_GENERATED_DIR}/checked_reference.inc
  test_version.cpp
  test_status.cpp
  test_error.cpp
  test_guard.cpp
  test_capabilities.cpp
  test_layout.cpp
  test_exports.cpp
  test_riff_builder.cpp
  test_flac_builder.cpp
  test_mp4_builder.cpp
  test_asf_builder.cpp
  test_ape_builder.cpp
  test_wavpack_builder.cpp
  test_ogg_builder.cpp
  test_aac_builder.cpp
  test_aac.cpp
  test_aac_reader.cpp
  test_ogg_page.cpp
  test_ogg_headers.cpp
  test_ogg_reader.cpp
  test_asf_object.cpp
  test_ape_audio.cpp
  test_asf_attributes.cpp
  test_asf_reader.cpp
  test_ape_audio_reader.cpp
  test_wavpack.cpp
  test_wavpack_reader.cpp
  test_tta_reader.cpp
  test_musepack_reader.cpp
  test_riff.cpp
  test_flac_frame.cpp
  test_flac_metadata.cpp
  test_vorbis_comment.cpp
  test_base64.cpp
  test_flac_picture.cpp
  test_wav_format.cpp
  test_riff_tags.cpp
  test_wav_reader.cpp
  test_aiff_reader.cpp
  test_flac_reader.cpp
  test_mp4_box.cpp
  test_mp4_movie.cpp
  test_mp4_fragments.cpp
  test_mp4_codec.cpp
  test_mp4_meta.cpp
  test_mp4_chapters.cpp
  test_mp4_reader.cpp
  test_mp4_ilst_write.cpp
  test_verify_mp4.cpp
  test_mp4_layout.cpp
  test_ogg_layout.cpp
  test_ogg_save.cpp
  test_asf_attributes_write.cpp
  test_tag_spec_audit.cpp
  test_asf_save.cpp
  test_asf_verify.cpp
  test_mp4_fragment_save.cpp
  test_mp4_udta_write.cpp
  test_mp4_mdta_write.cpp
  test_mp4_other_save.cpp
  test_mp4_save.cpp
  test_mp4_pictures.cpp
  test_short_reads.cpp
)
if(WIN32)
  target_sources(ag4_tests PRIVATE test_path_win32.cpp)
endif()
find_package(Threads REQUIRED)
target_link_libraries(ag4_tests PRIVATE ag4_static catch2 ag4_warnings Threads::Threads)
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  # gcc 14 -O3 takes the ResolvedBatch of a std::variant that holds a FieldEdit for uninitialised (a false alarm; clang, gcc 13 and the sanitizers are silent)
  set_source_files_properties(test_mp4_udta_write.cpp PROPERTIES COMPILE_OPTIONS -Wno-maybe-uninitialized)
endif()
target_include_directories(ag4_tests PRIVATE ${PROJECT_SOURCE_DIR}/src ${AG4_GENERATED_DIR} ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/fuzz)
target_compile_definitions(ag4_tests PRIVATE AG4_EXPECTED_VERSION=${AG4_VERSION_NUMBER} "AG4_TEST_DATA_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/data\""
  "AG4_PYTHON=\"${Python3_EXECUTABLE}\"" "AG4_SOURCE_DIR=\"${PROJECT_SOURCE_DIR}\"")
# The suite in 16 parts that ctest may run side by side (ctest -j, given by the build scripts).  The order is shuffled with a fixed seed, so that the long tests,
# which stand next to each other in the sources, spread over the parts; every test case runs in exactly one of them.
set(AG4_TEST_SHARDS 16)
math(EXPR AG4_LAST_SHARD "${AG4_TEST_SHARDS} - 1")
foreach(shard RANGE ${AG4_LAST_SHARD})
  add_test(NAME ag4_tests_${shard} COMMAND ag4_tests --order rand --rng-seed 1 --shard-count ${AG4_TEST_SHARDS} --shard-index ${shard})
endforeach()

add_dependencies(ag4_tests ag4)
target_compile_definitions(ag4_tests PRIVATE "AG4_SHARED_PATH=\"$<TARGET_FILE:ag4>\"")
if(NOT WIN32)
  target_link_libraries(ag4_tests PRIVATE ${CMAKE_DL_LIBS})
endif()

add_test(NAME exports_match_header
  COMMAND ${Python3_EXECUTABLE} -I ${PROJECT_SOURCE_DIR}/tools/check/check_exports.py
          ${PROJECT_SOURCE_DIR}/include/ag4/ag4.h ${PROJECT_SOURCE_DIR}/src/abi/ag4.def)

# The peak memory of an analysis against max_memory_per_handle (memory/).  A separate executable: it replaces the global operator new with a
# counting version (memory/counting_allocator.cpp), which must not touch ag4_tests.  Catch2's amalgamated source brings its own main.  Not built
# for the fuzz build (the sanitizers of the fuzz build interpose the allocator themselves).
if(NOT AG4_FUZZ)
  add_executable(ag4_memory_tests
    memory/test_peak.cpp
    memory/counting_allocator.cpp
    windows_no_dialogs.cpp)
  target_link_libraries(ag4_memory_tests PRIVATE ag4_static catch2 ag4_warnings Threads::Threads)
  target_include_directories(ag4_memory_tests PRIVATE ${PROJECT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/memory)
  add_test(NAME ag4_memory_tests COMMAND ag4_memory_tests)
endif()

# The public header must compile as C (building this object is the test).
add_library(ag4_c_header_check OBJECT c_header_check.c)
target_link_libraries(ag4_c_header_check PRIVATE ag4_static ag4_warnings)
add_dependencies(ag4_tests ag4_c_header_check)

# The synthetic MPEG files of tests/support/mpeg_builder.hpp, written to a directory (tools/check/mpeg_reference.py --selftest decodes them with FFmpeg).
add_executable(ag4_mpeg_samples ${PROJECT_SOURCE_DIR}/tools/check/mpeg_samples.cpp)
target_include_directories(ag4_mpeg_samples PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(ag4_mpeg_samples PRIVATE ag4_warnings)

# Prints the model of MPEG audio files as JSON lines.
add_executable(ag4_mpeg_dump ${PROJECT_SOURCE_DIR}/tools/check/mpeg_dump.cpp)
target_link_libraries(ag4_mpeg_dump PRIVATE ag4_static ag4_warnings)
target_include_directories(ag4_mpeg_dump PRIVATE ${PROJECT_SOURCE_DIR}/src)

# Memory an analysis keeps and its peak against the limit of the budget (counting operator new, static library; tools/check/memory_peak.cpp).
# Not installed; build it with: cmake --build --preset win-x64-release --target ag4_memory_peak
add_executable(ag4_memory_peak ${PROJECT_SOURCE_DIR}/tools/check/memory_peak.cpp)
target_link_libraries(ag4_memory_peak PRIVATE ag4_static ag4_warnings)
target_include_directories(ag4_memory_peak PRIVATE ${PROJECT_SOURCE_DIR}/src)

# The timing of the MPEG reader; the source is not part of the repository, so the target exists only where the file does.
if(WIN32 AND EXISTS ${PROJECT_SOURCE_DIR}/tools/bench/libcompare/ag4_bench.cpp)
  add_executable(ag4_bench ${PROJECT_SOURCE_DIR}/tools/bench/libcompare/ag4_bench.cpp)
  target_link_libraries(ag4_bench PRIVATE ag4_static ag4_warnings)
  target_include_directories(ag4_bench PRIVATE ${PROJECT_SOURCE_DIR}/src)
endif()

# The lock helper (started by the lock tests as another process).
add_executable(ag4_lockprobe ${PROJECT_SOURCE_DIR}/tools/lockprobe/lockprobe.cpp)
target_link_libraries(ag4_lockprobe PRIVATE ag4_static ag4_warnings)
target_include_directories(ag4_lockprobe PRIVATE ${PROJECT_SOURCE_DIR}/src)
add_dependencies(ag4_tests ag4_lockprobe)
target_compile_definitions(ag4_tests PRIVATE "AG4_LOCKPROBE_PATH=\"$<TARGET_FILE:ag4_lockprobe>\"")
