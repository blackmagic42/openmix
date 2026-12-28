# OpenMix.exe — the native application: the engine (libopenmix) and the user
# interface in one process, all in C++ (owner: app).
#
#   node tools/build-app.js            -> native/app/build/Release/OpenMix.exe
#   node tools/build-app.js --tests    -> plus the tests of the portable parts, run by ctest
#   node tools/build-app.js --shot     -> plus openmix_shot.exe, which draws the interface in a PNG
#
# Rules: same compiler options, static C runtime and "no download" rule as the
# engine. Portable code and Windows code never share a file: src/<part>/*.cpp
# builds everywhere, src/<part>/win/*.cpp is Windows only.
cmake_minimum_required(VERSION 3.25)
project(openmix_app VERSION 0.3.1 LANGUAGES C CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>" CACHE STRING "" FORCE)

option(OM_APP_TESTS "Build the tests of the application" OFF)

# OpenMix.pdb: turns the addresses of a crash report into names and lines. It
# changes nothing in the program itself.
if(MSVC)
  add_compile_options(/Z7)
  add_link_options($<$<CONFIG:Release>:/DEBUG> $<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>)
endif()

# The engine, without its own tests nor the Electron add-on.
set(OM_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(OM_BUILD_NODE OFF CACHE BOOL "" FORCE)
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../engine" "${CMAKE_BINARY_DIR}/engine")

# ---------------------------------------------------------------------------
# Shaders: compiled by the SDK's fxc into byte arrays
# ---------------------------------------------------------------------------
file(GLOB _sdk_bins "C:/Program Files (x86)/Windows Kits/10/bin/10.*/x64")
list(SORT _sdk_bins COMPARE NATURAL ORDER DESCENDING)
find_program(OM_FXC fxc HINTS "$ENV{WindowsSdkVerBinPath}/x64" ${_sdk_bins} REQUIRED)
set(_shader_dir "${CMAKE_CURRENT_BINARY_DIR}/shaders")
file(MAKE_DIRECTORY "${_shader_dir}")
set(_shader_headers)
function(om_shader name entry profile)
  set(_in "${CMAKE_CURRENT_SOURCE_DIR}/shaders/shaders.hlsl")
  set(_out "${_shader_dir}/${name}.h")
  add_custom_command(OUTPUT "${_out}"
    COMMAND "${OM_FXC}" /nologo /O3 /WX /T ${profile} /E ${entry} /Vn g_${name} /Fh "${_out}" "${_in}"
    DEPENDS "${_in}" VERBATIM)
  set(_shader_headers ${_shader_headers} "${_out}" PARENT_SCOPE)
endfunction()
om_shader(quad_vs quadVs vs_4_0)
om_shader(quad_ps quadPs ps_4_0)
om_shader(wave_ps wavePs ps_4_0)

# ---------------------------------------------------------------------------
# Everything but main(): shared by the application, the capture tool and the tests
# ---------------------------------------------------------------------------
file(GLOB_RECURSE _app_src CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/src/*.h")
list(FILTER _app_src EXCLUDE REGEX "/src/main\\.cpp$")
add_library(om_app STATIC ${_app_src} ${_shader_headers})
target_include_directories(om_app PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src" PRIVATE "${_shader_dir}")
target_link_libraries(om_app PUBLIC om_core
  d3d11 dxgi dwrite user32 gdi32 ole32 shell32 comdlg32 windowscodecs dwmapi imm32
  winmm hid setupapi ws2_32 iphlpapi winhttp crypt32 bcrypt shlwapi)
source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}/src" FILES ${_app_src})
target_compile_definitions(om_app PRIVATE OM_APP_VERSION="${PROJECT_VERSION}")
if(MSVC)
  target_compile_options(om_app PRIVATE /bigobj /MP)
endif()

# The icon, the version and the manifest (a scale per screen, long paths).
configure_file(res/OpenMix.rc.in "${CMAKE_CURRENT_BINARY_DIR}/OpenMix.rc" @ONLY)
add_executable(OpenMix WIN32 src/main.cpp "${CMAKE_CURRENT_BINARY_DIR}/OpenMix.rc" res/OpenMix.manifest)
target_link_libraries(OpenMix PRIVATE om_app)

add_executable(openmix_shot EXCLUDE_FROM_ALL tools/shot.cpp)
target_link_libraries(openmix_shot PRIVATE om_app)

if(OM_APP_TESTS)
  enable_testing()
  file(GLOB _app_tests CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cpp")
  add_executable(om_test_app "${CMAKE_CURRENT_SOURCE_DIR}/../engine/tests/om_test_main.cpp" ${_app_tests})
  target_include_directories(om_test_app PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../engine/tests")
  target_link_libraries(om_test_app PRIVATE om_app)
  add_test(NAME app COMMAND om_test_app)
  set_tests_properties(app PROPERTIES TIMEOUT 300)
endif()
