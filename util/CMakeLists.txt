find_package(Qt6 6.5 REQUIRED COMPONENTS Core)

add_library(stars_resources STATIC resources.cpp resources.h)
target_compile_features(stars_resources PUBLIC cxx_std_20)
set_target_properties(stars_resources PROPERTIES CXX_EXTENSIONS OFF)
target_include_directories(stars_resources PUBLIC "${PROJECT_SOURCE_DIR}")
target_link_libraries(stars_resources PUBLIC Qt6::Core PRIVATE stars_zstd)

# Shared data used by both the profile catalog and STARS. Large video-map
# bundles remain external; the application target packages them at build time.
file(GLOB configuration_resources CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/resources/config/*.json.zst")
file(GLOB mva_resources CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/resources/mva/*.geojson.zst")
qt_add_resources(stars_resources common_resources
    PREFIX "/"
    BASE "${PROJECT_SOURCE_DIR}"
    FILES
        "${PROJECT_SOURCE_DIR}/resources/profiles/barco471.icc"
        "${PROJECT_SOURCE_DIR}/resources/profiles/barco471fitted.icc"
        "${PROJECT_SOURCE_DIR}/resources/profiles/barco471constrained.icc"
        "${PROJECT_SOURCE_DIR}/resources/cfp/navigation.zst"
        "${PROJECT_SOURCE_DIR}/resources/cfp/procedures.zst"
        "${PROJECT_SOURCE_DIR}/resources/meta/feeds.jsonl"
        "${PROJECT_SOURCE_DIR}/resources/meta/atc.json.zst"
        "${PROJECT_SOURCE_DIR}/resources/meta/callsigns.csv.zst"
        "${PROJECT_SOURCE_DIR}/resources/bmp/eram/EramGeomapSymbols.bin"
        "${PROJECT_SOURCE_DIR}/resources/bmp/eram/EramPositionSymbols.bin"
        "${PROJECT_SOURCE_DIR}/resources/bmp/eram/EramTargetSymbols.bin"
        "${PROJECT_SOURCE_DIR}/resources/bmp/eram/EramText.bin"
        "${PROJECT_SOURCE_DIR}/resources/bmp/stars/a.bin.zst"
        "${PROJECT_SOURCE_DIR}/resources/bmp/stars/b.bin.zst"
        "${PROJECT_SOURCE_DIR}/resources/bmp/stars/oa.bin.zst"
        "${PROJECT_SOURCE_DIR}/resources/bmp/stars/ob.bin.zst"
        "${PROJECT_SOURCE_DIR}/resources/geo/apt.json.zst"
        "${PROJECT_SOURCE_DIR}/resources/geo/ca.json.zst"
        "${PROJECT_SOURCE_DIR}/resources/geo/tiles.json.zst"
        "${PROJECT_SOURCE_DIR}/resources/geo/terrain-v1.sha256"
        "${PROJECT_SOURCE_DIR}/resources/cur/dcb.bin.zst"
        "${PROJECT_SOURCE_DIR}/resources/cur/keyboard.bin.zst"
        ${configuration_resources}
        ${mva_resources}
)
