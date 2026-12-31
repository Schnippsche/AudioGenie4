# The libFuzzer targets (concept 11, plan M2.5 Task 5): clang only, with AddressSanitizer and UndefinedBehaviorSanitizer
# (configure with -DAG4_FUZZ=ON -DAG4_SANITIZE=address,undefined; tools/build/build-fuzz.sh does it).
if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  message(FATAL_ERROR "AG4_FUZZ needs clang (libFuzzer)")
endif()

foreach(target IN ITEMS fuzz_open fuzz_mpeg fuzz_id3v2 fuzz_ape fuzz_id3v1_lyrics3 fuzz_inflate fuzz_image_info fuzz_text fuzz_wav fuzz_aiff fuzz_riff_tags fuzz_flac fuzz_vorbis_comment fuzz_flac_picture fuzz_flac_frame fuzz_mp4 fuzz_mp4_meta fuzz_mp4_codec fuzz_asf fuzz_asf_attributes fuzz_asf_object fuzz_ape_audio fuzz_wavpack fuzz_ogg fuzz_aac fuzz_config fuzz_write)
  add_executable(${target} fuzz_target.cpp)
  target_compile_definitions(${target} PRIVATE AG4_FUZZ_ENTRY=${target})
  target_include_directories(${target} PRIVATE ${PROJECT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/tests ${PROJECT_SOURCE_DIR}/fuzz)
  target_link_libraries(${target} PRIVATE ag4_static ag4_warnings)
  target_link_options(${target} PRIVATE -fsanitize=fuzzer)
endforeach()

add_executable(ag4_make_seeds make_seeds.cpp)
target_include_directories(ag4_make_seeds PRIVATE ${PROJECT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/tests ${PROJECT_SOURCE_DIR}/fuzz)
target_compile_definitions(ag4_make_seeds PRIVATE AG4_TEST_DATA_DIR="${PROJECT_SOURCE_DIR}/tests/data")
target_link_libraries(ag4_make_seeds PRIVATE ag4_static)
