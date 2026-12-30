cmake_minimum_required(VERSION 3.21)
project(dirtrally2_mod CXX)
add_compile_definitions(NOMINMAX)
include(${CMAKE_CURRENT_LIST_DIR}/../sdk/sqvfr-sdk-2.0.6/cmake/SqvfrMod.cmake)

sqvfr_add_mod(dr2
  SOURCES src/mod_main.cpp src/census.cpp src/gpu_clock.cpp src/quad_view.cpp src/gaze_depth.cpp src/focus_tone.cpp
  MANIFEST mod.json
  SETTINGS settings.json)
target_link_libraries(sqvfr_mod_dr2 PRIVATE d3d11 d3dcompiler bcrypt)
target_compile_options(sqvfr_mod_dr2 PRIVATE /WX)

# Tests ohne Spiel: die gebaute DLL auf einem WARP-Device mit nachgebauter Host-Tabelle.
enable_testing()
add_executable(dr2_tests tests/tests.cpp tests/quad_tests.cpp src/census.cpp src/gpu_clock.cpp src/quad_view.cpp src/gaze_depth.cpp src/focus_tone.cpp)
target_include_directories(dr2_tests PRIVATE src ${SQVFR_SDK_INCLUDE})
target_compile_features(dr2_tests PRIVATE cxx_std_17)
target_compile_options(dr2_tests PRIVATE /W4 /permissive- /utf-8 /WX)
target_link_libraries(dr2_tests PRIVATE d3d11 d3dcompiler)
add_dependencies(dr2_tests sqvfr_mod_dr2)
add_test(NAME dr2_tests COMMAND dr2_tests $<TARGET_FILE:sqvfr_mod_dr2>)
add_test(NAME dr2_tests_quad COMMAND dr2_tests $<TARGET_FILE:sqvfr_mod_dr2> quad)
