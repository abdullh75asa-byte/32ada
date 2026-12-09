cmake_minimum_required(VERSION 3.20)
project(FiveMDumper LANGUAGES C CXX RC)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_C_STANDARD 11)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

foreach(dep imgui minhook json)
    if(NOT EXISTS "${CMAKE_SOURCE_DIR}/external/${dep}")
        message(FATAL_ERROR "external/${dep} missing - run build.bat")
    endif()
endforeach()

set(IMGUI_DIR "${CMAKE_SOURCE_DIR}/external/imgui")
set(MINHOOK_DIR "${CMAKE_SOURCE_DIR}/external/minhook")

# ---------------- imgui ----------------
add_library(imgui_lib STATIC
    ${IMGUI_DIR}/imgui.cpp ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_dx11.cpp ${IMGUI_DIR}/backends/imgui_impl_win32.cpp)
target_include_directories(imgui_lib PUBLIC ${IMGUI_DIR} ${IMGUI_DIR}/backends)
target_link_libraries(imgui_lib PUBLIC d3d11 dxgi)

# ---------------- minhook (C) ----------------
add_library(minhook STATIC
    ${MINHOOK_DIR}/src/buffer.c
    ${MINHOOK_DIR}/src/hook.c
    ${MINHOOK_DIR}/src/trampoline.c
    ${MINHOOK_DIR}/src/hde/hde32.c
    ${MINHOOK_DIR}/src/hde/hde64.c)
target_include_directories(minhook PUBLIC ${MINHOOK_DIR}/include ${MINHOOK_DIR}/src)

# ---------------- dumper.dll ----------------
add_library(dumper SHARED FiveMDumpe1r.cpp)
target_include_directories(dumper PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/external/json/single_include)
target_link_libraries(dumper PRIVATE imgui_lib minhook d3d11 dxgi)
set_target_properties(dumper PROPERTIES PREFIX "" SUFFIX ".dll" OUTPUT_NAME "dumper")

# ---------------- embed path ----------------
set(EMBED_DIR "${CMAKE_BINARY_DIR}/embed")
file(WRITE "${CMAKE_BINARY_DIR}/dumper_resource.rc"
"#define IDR_DUMPER 101
IDR_DUMPER RCDATA \"${EMBED_DIR}/dumper.dll\"
")

add_custom_command(TARGET dumper POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${EMBED_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:dumper>" "${EMBED_DIR}/dumper.dll")

# ---------------- loader.exe ----------------
add_executable(loader WIN32 FiveMDumpe1r.cpp "${CMAKE_BINARY_DIR}/dumper_resource.rc")
target_compile_definitions(loader PRIVATE FD_LOADER)
target_include_directories(loader PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/external/json/single_include)
target_link_libraries(loader PRIVATE imgui_lib d3d11 dxgi shell32)
add_dependencies(loader dumper)

add_custom_command(TARGET loader POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/data" "$<TARGET_FILE_DIR:loader>/dumps"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:dumper>" "$<TARGET_FILE_DIR:loader>/dumper.dll")