cmake_minimum_required(VERSION 3.21)
project(navigation_benchmark LANGUAGES CXX)
find_package(Qt6 6.5 REQUIRED COMPONENTS Core)
get_filename_component(root "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
include("${root}/renderer/zstd.cmake")

# Each build gets its own common_resources object, as in the application.
add_executable(reader reader.cpp "${root}/util/resources.cpp")
target_compile_features(reader PRIVATE cxx_std_20)
target_link_libraries(reader PRIVATE Qt6::Core stars_zstd)
if(legacy)
    target_compile_definitions(reader PRIVATE LEGACY)
    target_include_directories(reader PRIVATE "${stage}/aviation")
    set(product cifp)
else()
    target_include_directories(reader PRIVATE "${root}/aviation")
    set(product navigation)
endif()
qt_add_resources(reader common_resources
    PREFIX "/" BASE "${stage}"
    FILES "${stage}/resources/cfp/${product}.zst")
