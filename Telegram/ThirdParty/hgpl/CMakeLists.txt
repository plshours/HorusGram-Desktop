cmake_minimum_required(VERSION 3.20)
project(hgpl LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(HGPL_BUILD_CLI "Build hgpl_cli" OFF)
option(HGPL_BUILD_TESTS "Build hgpl_tests" OFF)
option(HGPL_INSTALL "Enable install rules" OFF)

# Vendored, licence-clean dependencies (see vendor/*/LICENSE*).
add_library(duktape STATIC vendor/duktape/src/duktape.c)
target_include_directories(duktape PUBLIC vendor/duktape/src)
if(MSVC)
  target_compile_options(duktape PRIVATE /W0)
  target_compile_definitions(duktape PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
  target_compile_options(duktape PRIVATE -w -fexceptions)
endif()

add_library(miniz STATIC
  vendor/miniz/miniz.c
  vendor/miniz/miniz_tdef.c
  vendor/miniz/miniz_tinfl.c
  vendor/miniz/miniz_zip.c)
target_include_directories(miniz PUBLIC vendor/miniz)
target_compile_definitions(miniz PUBLIC MINIZ_NO_ZLIB_COMPATIBLE_NAMES)
if(MSVC)
  target_compile_options(miniz PRIVATE /W0)
  target_compile_definitions(miniz PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
  target_compile_options(miniz PRIVATE -w)
endif()

add_library(hgpl STATIC
  src/json.cpp
  src/meta.cpp
  src/tl.cpp
  src/hooks.cpp
  src/menu.cpp
  src/host.cpp
  src/security.cpp
  src/settings.cpp
  src/zip.cpp
  src/engine.cpp
  src/controller.cpp
  src/dev_server.cpp)
set_target_properties(duktape miniz hgpl PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(hgpl PUBLIC include)
target_link_libraries(hgpl PRIVATE duktape miniz)
if(WIN32)
  target_link_libraries(hgpl PUBLIC ws2_32)
endif()
if(MSVC)
  target_compile_options(hgpl PRIVATE /W4 /permissive-)
  target_compile_definitions(hgpl PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
  target_compile_options(hgpl PRIVATE -Wall -Wextra)
endif()

if(HGPL_BUILD_CLI)
  add_executable(hgpl_cli src/cli/main.cpp)
  target_link_libraries(hgpl_cli PRIVATE hgpl)
endif()

if(HGPL_BUILD_TESTS)
  add_executable(hgpl_tests tests/main.cpp)
  target_link_libraries(hgpl_tests PRIVATE hgpl)
endif()

if(HGPL_INSTALL)
  install(TARGETS hgpl)
  install(DIRECTORY include/ DESTINATION include)
  install(DIRECTORY examples/ DESTINATION share/hgpl/examples)
  install(DIRECTORY sdk/js/ DESTINATION share/hgpl/sdk)
endif()
