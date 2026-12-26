set(whisper_source "${CMAKE_CURRENT_SOURCE_DIR}/whisper.cpp")
if(NOT EXISTS "${whisper_source}/CMakeLists.txt")
    find_package(Git REQUIRED)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" submodule update --init --depth 1 -- stt/whisper.cpp
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
        COMMAND_ERROR_IS_FATAL ANY
    )
endif()

# Keep third-party flags local. Ship a static library with embedded Metal kernels.
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
set(BUILD_SHARED_LIBS OFF)
set(WHISPER_BUILD_TESTS OFF)
set(WHISPER_BUILD_EXAMPLES OFF)
set(WHISPER_BUILD_SERVER OFF)
set(GGML_NATIVE OFF)
set(GGML_OPENMP OFF)
set(GGML_METAL_EMBED_LIBRARY ON)
add_subdirectory(whisper.cpp)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core)
add_library(stars_stt STATIC interpretation.cpp interpretation.h booster.cpp booster.h engine.cpp engine.h context.cpp context.h)
target_compile_features(stars_stt PUBLIC cxx_std_20)
target_include_directories(stars_stt PUBLIC "${PROJECT_SOURCE_DIR}")
target_link_libraries(stars_stt PUBLIC Qt6::Core PRIVATE whisper stars_scope)
if(BUILD_TESTING)
    add_executable(stt_interpretation_tests interpretation_test.cpp)
    target_link_libraries(stt_interpretation_tests PRIVATE stars_stt)
    add_test(NAME stt_interpretation COMMAND stt_interpretation_tests)
    add_executable(stt_booster_tests booster_test.cpp)
    target_link_libraries(stt_booster_tests PRIVATE stars_stt whisper)
    add_test(NAME stt_booster COMMAND stt_booster_tests)
    add_executable(stt_check EXCLUDE_FROM_ALL check.cpp)
    target_link_libraries(stt_check PRIVATE stars_stt)
endif()
set(stt_license "${whisper_source}/LICENSE" PARENT_SCOPE)
