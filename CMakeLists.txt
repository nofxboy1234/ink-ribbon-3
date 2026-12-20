cmake_minimum_required(VERSION 3.20)
project(ink_ribbon VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(IR_ENABLE_ASAN "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

set(IR_STRICT_C_FLAGS -std=c11 -Wall -Wextra -Werror -Wpedantic)
set(IR_THIRD_PARTY_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
set(IR_ASAN_RUNTIME_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.asan-runtime" CACHE PATH
    "Optional libasan/libubsan runtime directory for hosts whose GCC package omits it")

if(IR_ENABLE_ASAN)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
  # Fedora's minimal gcc package ships a libasan linker script that points at a
  # runtime package it does not depend on. When tools/setup_asan_runtime.sh has
  # staged the matching runtime, prefer it over the compiler's broken default.
  if(EXISTS "${IR_ASAN_RUNTIME_DIR}/libasan.so" AND
     EXISTS "${IR_ASAN_RUNTIME_DIR}/libubsan.so")
    add_link_options(-L${IR_ASAN_RUNTIME_DIR} -Wl,-rpath,${IR_ASAN_RUNTIME_DIR})
  endif()
endif()

# Dear ImGui C++ core plus the auto-generated dcimgui C bindings.
add_library(dcimgui STATIC
  ${IR_THIRD_PARTY_DIR}/dcimgui/src/cimgui.cpp
  ${IR_THIRD_PARTY_DIR}/dcimgui/src/cimgui_internal.cpp
  ${IR_THIRD_PARTY_DIR}/dcimgui/src/imgui.cpp
  ${IR_THIRD_PARTY_DIR}/dcimgui/src/imgui_draw.cpp
  ${IR_THIRD_PARTY_DIR}/dcimgui/src/imgui_tables.cpp
  ${IR_THIRD_PARTY_DIR}/dcimgui/src/imgui_widgets.cpp
  ${IR_THIRD_PARTY_DIR}/dcimgui/src/imgui_demo.cpp
)
set_target_properties(dcimgui PROPERTIES
  CXX_STANDARD 17
  CXX_STANDARD_REQUIRED ON
)
target_include_directories(dcimgui SYSTEM PUBLIC
  ${IR_THIRD_PARTY_DIR}/dcimgui/src
)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  target_compile_options(dcimgui PRIVATE -Wno-return-type-c-linkage)
endif()

# Single translation unit for sokol_app/gfx/glue/log/time, sokol_gl,
# sokol_fontstash, sokol_imgui and fontstash/stb_truetype implementations.
add_library(sokol_impl STATIC src/sokol_impl.c)
target_include_directories(sokol_impl SYSTEM PUBLIC
  ${IR_THIRD_PARTY_DIR}/sokol
  ${IR_THIRD_PARTY_DIR}/sokol/util
  ${IR_THIRD_PARTY_DIR}/fontstash
  ${IR_THIRD_PARTY_DIR}/stb
  ${IR_THIRD_PARTY_DIR}/dcimgui/src
)
target_compile_definitions(sokol_impl PRIVATE _POSIX_C_SOURCE=200809L)
target_compile_options(sokol_impl PRIVATE ${IR_STRICT_C_FLAGS} -pthread)

# Binary .irmap v2 loader/saver. Header-only types plus the CRC32/atomic-save
# implementation shared by the application and the map I/O tests.
add_library(map_io STATIC src/map_io.c)
target_include_directories(map_io PUBLIC src)
target_compile_options(map_io PRIVATE ${IR_STRICT_C_FLAGS})

# Player movement, swept circle-vs-segment collision, items, inventory, and floor transitions.
add_library(ir_sim STATIC
  src/collision.c
  src/player.c
  src/nav.c
  src/plan_mode.c
  src/items.c
  src/inventory.c
  src/map_reveal.c
)
target_include_directories(ir_sim PUBLIC src)
target_compile_options(ir_sim PRIVATE ${IR_STRICT_C_FLAGS})
target_link_libraries(ir_sim PUBLIC m)

set(IR_APP_SOURCES
  src/main.c
  src/camera.c
  src/item_atlas.c
  src/re9_assets.c
  src/inventory_ui.c
  src/render_map.c
  src/render_hud.c
  src/debug_ui.c
)

find_library(IR_LIB_GL GL REQUIRED)
find_library(IR_LIB_X11 X11 REQUIRED)
find_library(IR_LIB_XI Xi REQUIRED)
find_library(IR_LIB_XCURSOR Xcursor REQUIRED)
find_library(IR_LIB_XRANDR Xrandr REQUIRED)
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)

function(ir_add_app_target target_name custom_default)
  add_executable(${target_name} ${IR_APP_SOURCES})
  target_include_directories(${target_name} PRIVATE src)
  target_compile_options(${target_name} PRIVATE ${IR_STRICT_C_FLAGS} -pthread)
  target_compile_definitions(${target_name} PRIVATE
    IR_CUSTOM_MAP_DEFAULT=${custom_default})
  target_link_options(${target_name} PRIVATE -pthread)
  set_target_properties(${target_name} PROPERTIES LINKER_LANGUAGE CXX)
  target_link_libraries(${target_name} PRIVATE
    sokol_impl
    map_io
    ir_sim
    dcimgui
    ${IR_LIB_GL}
    ${IR_LIB_X11}
    ${IR_LIB_XI}
    ${IR_LIB_XCURSOR}
    ${IR_LIB_XRANDR}
    dl
    Threads::Threads
    m
  )
endfunction()

ir_add_app_target(ink_ribbon 0)
ir_add_app_target(ink_ribbon_custom 1)

enable_testing()

add_executable(test_map_io tests/test_map_io.c)
target_link_libraries(test_map_io PRIVATE map_io)
target_compile_options(test_map_io PRIVATE ${IR_STRICT_C_FLAGS})
add_test(NAME test_map_io COMMAND test_map_io)

add_executable(test_collision tests/test_collision.c)
target_link_libraries(test_collision PRIVATE ir_sim map_io)
target_compile_options(test_collision PRIVATE ${IR_STRICT_C_FLAGS})
add_test(NAME test_collision COMMAND test_collision)

add_executable(test_nav tests/test_nav.c src/camera.c)
target_link_libraries(test_nav PRIVATE ir_sim map_io)
target_include_directories(test_nav PRIVATE ${IR_THIRD_PARTY_DIR}/sokol)
target_compile_options(test_nav PRIVATE ${IR_STRICT_C_FLAGS})
add_test(NAME test_nav COMMAND test_nav)

add_executable(test_inventory tests/test_inventory.c)
target_link_libraries(test_inventory PRIVATE ir_sim map_io)
target_compile_options(test_inventory PRIVATE ${IR_STRICT_C_FLAGS})
add_test(NAME test_inventory COMMAND test_inventory)
