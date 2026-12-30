set(llama_source "${CMAKE_CURRENT_SOURCE_DIR}/llama.cpp")
if(NOT EXISTS "${llama_source}/CMakeLists.txt")
    find_package(Git REQUIRED)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" submodule update --init --depth 1 -- stt/llama.cpp
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
        COMMAND_ERROR_IS_FATAL ANY
    )
endif()

# Keep third-party flags local. Ship a static library with embedded Metal kernels.
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
set(BUILD_SHARED_LIBS OFF)
set(GGML_NATIVE OFF)
set(GGML_OPENMP OFF)
set(GGML_METAL_EMBED_LIBRARY ON)
set(LLAMA_BUILD_COMMON OFF)
set(LLAMA_BUILD_TOOLS OFF)
set(LLAMA_BUILD_MTMD ON)
set(LLAMA_SUBPROCESS OFF)
add_subdirectory(llama.cpp EXCLUDE_FROM_ALL)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core)
add_library(stars_stt STATIC reranker.cpp reranker.h interpretation.cpp interpretation.h engine.cpp engine.h context.cpp context.h)
target_compile_features(stars_stt PUBLIC cxx_std_20)
target_include_directories(stars_stt PUBLIC "${PROJECT_SOURCE_DIR}")
target_link_libraries(stars_stt PUBLIC Qt6::Core PRIVATE mtmd llama stars_scope)
if(BUILD_TESTING)
    add_executable(stt_interpretation_tests interpretation_test.cpp)
    target_link_libraries(stt_interpretation_tests PRIVATE stars_stt)
    add_test(NAME stt_interpretation COMMAND stt_interpretation_tests)
    add_executable(stt_check EXCLUDE_FROM_ALL check.cpp)
    target_link_libraries(stt_check PRIVATE stars_stt)
endif()
set(stt_license "${llama_source}/LICENSE" PARENT_SCOPE)
