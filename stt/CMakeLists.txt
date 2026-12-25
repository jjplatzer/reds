# Keep third-party flags local. Ship a static library with embedded Metal kernels.
include(FetchContent)
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
set(BUILD_SHARED_LIBS OFF)
set(WHISPER_BUILD_TESTS OFF)
set(WHISPER_BUILD_EXAMPLES OFF)
set(WHISPER_BUILD_SERVER OFF)
set(GGML_NATIVE OFF)
set(GGML_OPENMP OFF)
set(GGML_METAL_EMBED_LIBRARY ON)
FetchContent_Declare(whisper_cpp
    URL https://codeload.github.com/ggml-org/whisper.cpp/tar.gz/refs/tags/v1.9.6
    URL_HASH SHA256=7ab15dc88022d2425ad94dcffd8abbf1b6d7018089b4e48d6b40780738e0b445
)
FetchContent_MakeAvailable(whisper_cpp)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core)
add_library(stars_stt STATIC engine.cpp engine.h context.cpp context.h)
target_compile_features(stars_stt PUBLIC cxx_std_20)
target_include_directories(stars_stt PUBLIC "${PROJECT_SOURCE_DIR}")
target_link_libraries(stars_stt PUBLIC Qt6::Core PRIVATE whisper stars_scope)
if(BUILD_TESTING)
    add_executable(stt_check EXCLUDE_FROM_ALL check.cpp)
    target_link_libraries(stt_check PRIVATE stars_stt)
endif()
set(stt_license "${whisper_cpp_SOURCE_DIR}/LICENSE" PARENT_SCOPE)
