find_package(Qt6 6.5 REQUIRED COMPONENTS Core)

add_library(stars_radar STATIC latlon.cpp magnetic.cpp)
target_compile_features(stars_radar PUBLIC cxx_std_20)
set_target_properties(stars_radar PROPERTIES CXX_EXTENSIONS OFF)
target_link_libraries(stars_radar PUBLIC Qt6::Core PRIVATE stars_resources)
