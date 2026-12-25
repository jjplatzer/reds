find_package(ZLIB REQUIRED)
find_package(Qt6 6.5 REQUIRED COMPONENTS Gui)
add_library(stars_scope STATIC
    ca.cpp ca.h
    atpa.cpp atpa.h fusion.cpp fusion.h msaw.cpp msaw.h
    stars.cpp stars.h tracks.cpp datablock.cpp datablock.h
    nexrad.cpp nexrad.h itws.cpp itws.h colors.h
    config.cpp config.h
    commands.cpp cmdops.cpp cmdslew.cpp cmdsupe.cpp cmdtools.cpp cmdsetup.cpp restrictions.cpp tfr.cpp tfr.h crda.cpp
    prefs.cpp prefs.h
    dcb.cpp dcb.h
    videomap.cpp
    ../aviation/callsigns.cpp
    ../aviation/cifp.cpp
    ../aviation/procedures.cpp ../aviation/procedures.h
    ../aviation/finals.cpp
    ../aviation/terrain.cpp ../aviation/terrain.h
    ../aviation/packages.cpp ../aviation/packages.h
    tools.cpp
    lists.cpp
    font.cpp font.h
    cursors.cpp cursors.h
)
target_compile_features(stars_scope PUBLIC cxx_std_20)
set_target_properties(stars_scope PROPERTIES CXX_EXTENSIONS OFF)
target_include_directories(stars_scope PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(stars_scope PRIVATE Qt6::Gui ZLIB::ZLIB stars_zstd PUBLIC stars_net stars_renderer stars_resources stars_radar)

if(BUILD_TESTING)
    add_executable(atc_context EXCLUDE_FROM_ALL ../cmd/atcreview/context.cpp)
    target_link_libraries(atc_context PRIVATE stars_scope)
    # Give clang-tidy a compile command for the standalone RNAV reader.
    # The benchmark builds its executables separately, including the legacy one.
    add_library(cifp_benchmark_reader OBJECT EXCLUDE_FROM_ALL ../cmd/cifp2stars/benchmark/reader.cpp)
    target_compile_features(cifp_benchmark_reader PRIVATE cxx_std_20)
    target_include_directories(cifp_benchmark_reader PRIVATE ../aviation)
    target_link_libraries(cifp_benchmark_reader PRIVATE Qt6::Core)

    find_package(Qt6 6.5 REQUIRED COMPONENTS Test Gui)
    qt_add_executable(stars_tfr_tests tests/tfr.cpp)
    set_target_properties(stars_tfr_tests PROPERTIES AUTOMOC ON)
    target_link_libraries(stars_tfr_tests PRIVATE stars_scope Qt6::Test Qt6::Gui)
    add_test(NAME stars_tfr COMMAND stars_tfr_tests)

    qt_add_executable(stars_ca_tests tests/ca.cpp)
    set_target_properties(stars_ca_tests PROPERTIES AUTOMOC ON)
    target_link_libraries(stars_ca_tests PRIVATE stars_scope Qt6::Test)
    add_test(NAME stars_ca COMMAND stars_ca_tests)

    qt_add_executable(stars_fusion_tests tests/fusion.cpp)
    set_target_properties(stars_fusion_tests PROPERTIES AUTOMOC ON)
    target_link_libraries(stars_fusion_tests PRIVATE stars_scope Qt6::Test stars_zstd ZLIB::ZLIB)
    add_test(NAME stars_fusion COMMAND stars_fusion_tests)
    qt_add_executable(stars_terrain_tests tests/terrain.cpp)
    set_target_properties(stars_terrain_tests PROPERTIES AUTOMOC ON)
    target_link_libraries(stars_terrain_tests PRIVATE stars_scope Qt6::Test stars_zstd)
    add_test(NAME stars_terrain COMMAND stars_terrain_tests)
    qt_add_executable(stars_quality EXCLUDE_FROM_ALL tests/quality.cpp)
    target_link_libraries(stars_quality PRIVATE stars_scope)
    qt_add_executable(stars_continuity EXCLUDE_FROM_ALL tests/continuity.cpp)
    target_link_libraries(stars_continuity PRIVATE stars_scope)

    qt_add_executable(stars_dcb_tests tests/dcb.cpp)
    set_target_properties(stars_dcb_tests PROPERTIES AUTOMOC ON)
    target_link_libraries(stars_dcb_tests PRIVATE stars_scope Qt6::Test Qt6::Gui)
    target_compile_definitions(stars_dcb_tests PRIVATE STARS_DCB_REFERENCE="${CMAKE_CURRENT_SOURCE_DIR}/tests/reference")
    add_test(NAME stars_dcb COMMAND stars_dcb_tests)

    qt_add_executable(stars_display_tests tests/display.cpp)
    set_target_properties(stars_display_tests PROPERTIES AUTOMOC ON)
    target_link_libraries(stars_display_tests PRIVATE stars_scope Qt6::Test Qt6::Gui stars_zstd)
    add_test(NAME stars_display COMMAND stars_display_tests)

    qt_add_executable(stars_radar_tests tests/radar.cpp)
    set_target_properties(stars_radar_tests PROPERTIES AUTOMOC ON)
    target_link_libraries(stars_radar_tests PRIVATE stars_scope Qt6::Test stars_zstd)
    target_compile_definitions(stars_radar_tests PRIVATE STARS_MAP_REFERENCE="${CMAKE_CURRENT_SOURCE_DIR}/tests/reference/maps.json")
    set(test_maps "${CMAKE_CURRENT_BINARY_DIR}/test-resources")
    add_custom_target(stars_reference_maps
        COMMAND ${stars_map_install}
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/reference/videomaps.json" "${test_maps}/videomaps"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
        VERBATIM)
    add_dependencies(stars_radar_tests stars_reference_maps)
    add_test(NAME stars_radar COMMAND stars_radar_tests)
    set_tests_properties(stars_radar PROPERTIES ENVIRONMENT "STARS_RESOURCES=${test_maps}")
endif()
