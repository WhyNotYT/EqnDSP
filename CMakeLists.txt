cmake_minimum_required(VERSION 3.18)
project(EqnDSP VERSION 1.0.0)

set(IPLUG2_DIR ${CMAKE_CURRENT_SOURCE_DIR}/iPlug2 CACHE PATH "iPlug2 root directory")
include(${IPLUG2_DIR}/iPlug2.cmake)
find_package(iPlug2 REQUIRED)

if(MINGW)
  add_compile_options(-Wa,-mbig-obj -D_USE_MATH_DEFINES)
  add_link_options(-static) # no runtime DLLs next to the plugin
endif()

add_library(Equation STATIC Equation.cpp)
target_compile_features(Equation PUBLIC cxx_std_17)
set_target_properties(Equation PROPERTIES POSITION_INDEPENDENT_CODE ON)

iplug_add_plugin(${PROJECT_NAME}
  SOURCES IPlugEffect.cpp IPlugEffect.h Controls.h resources/resource.h ${IPLUG2_DIR}/WDL/fft.c
  RESOURCES resources/fonts/JetBrainsMono-Regular.ttf
  FORMATS VST3
  LINK Equation $<$<PLATFORM_ID:Linux>:-Wl,-z,defs> $<$<PLATFORM_ID:Windows>:opengl32>
)
set_target_properties(${PROJECT_NAME}-vst3 PROPERTIES PREFIX "")

add_executable(EquationTest EXCLUDE_FROM_ALL tests/EquationTest.cpp)
target_link_libraries(EquationTest Equation)
