cmake_minimum_required(VERSION 3.20)
project(ltsim_client LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# static MSVC runtime: the .exe runs on any Windows PC without the VC++ redistributable
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Dear ImGui (docking branch) and ImPlot are downloaded at configure time, pinned to
# commits known to build together (ImPlot v1.0 uses ImPlotSpec, not per-call flags).
set(LTSIM_IMGUI_TAG "a3ba4366f29501e47f6e8096c244179eb66ff317" CACHE STRING "Dear ImGui commit (docking branch)")
set(LTSIM_IMPLOT_TAG "72de27832d1e6299bcc930ce01073d899d420392" CACHE STRING "ImPlot commit")

include(FetchContent)
FetchContent_Declare(imgui GIT_REPOSITORY https://github.com/ocornut/imgui.git GIT_TAG ${LTSIM_IMGUI_TAG})
FetchContent_Declare(implot GIT_REPOSITORY https://github.com/epezent/implot.git GIT_TAG ${LTSIM_IMPLOT_TAG})
FetchContent_MakeAvailable(imgui implot)  # neither repo has a CMakeLists, so this only downloads

# ---- portable core (no GUI): HTTP, JSON, API, spec, project bundling
add_library(ltsim_core STATIC
    src/core/api.cpp src/core/http.cpp src/core/json.cpp src/core/png.cpp src/core/project.cpp
    src/core/schematic.cpp src/core/spec.cpp src/core/util.cpp)
target_include_directories(ltsim_core PUBLIC src)
if(WIN32)
    target_link_libraries(ltsim_core PUBLIC ws2_32)
    target_compile_definitions(ltsim_core PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(ltsim_core PUBLIC Threads::Threads)
endif()
if(MSVC)
    target_compile_options(ltsim_core PUBLIC /utf-8 /W3)
endif()

set(LTSIM_APP_SOURCES
    src/app/app.cpp src/app/automation.cpp src/app/platform.cpp src/app/ui_main.cpp
    src/app/ui_newjob.cpp src/app/ui_jobs.cpp src/app/ui_plots.cpp src/app/ui_schematic.cpp)
set(IMGUI_CORE_SOURCES
    ${imgui_SOURCE_DIR}/imgui.cpp ${imgui_SOURCE_DIR}/imgui_draw.cpp ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp ${imgui_SOURCE_DIR}/imgui_demo.cpp ${imgui_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp
    ${implot_SOURCE_DIR}/implot.cpp ${implot_SOURCE_DIR}/implot_items.cpp ${implot_SOURCE_DIR}/implot_demo.cpp)

# ---- GUI client (Windows, DirectX 11)
if(WIN32)
    add_library(imgui_lib STATIC ${IMGUI_CORE_SOURCES}
        ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp ${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp)
    target_include_directories(imgui_lib PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends ${implot_SOURCE_DIR})
    target_link_libraries(imgui_lib PUBLIC d3d11 d3dcompiler dxgi dwmapi)
    if(MSVC)
        target_compile_options(imgui_lib PRIVATE /utf-8)
    endif()

    add_executable(ltsim_client WIN32
        src/main_win32.cpp ${LTSIM_APP_SOURCES})
    target_link_libraries(ltsim_client PRIVATE ltsim_core imgui_lib comdlg32 shell32 ole32)
    set_property(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT ltsim_client)
endif()

# ---- GLFW/OpenGL client (Linux/macOS): same UI, used for screenshots and smoke tests
option(LTSIM_GLFW "Build the GLFW/OpenGL client (non-Windows)" ON)
if(NOT WIN32 AND LTSIM_GLFW)
    find_package(OpenGL REQUIRED)
    find_package(glfw3 QUIET)
    if(NOT glfw3_FOUND)
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(GLFW REQUIRED IMPORTED_TARGET glfw3)
        add_library(glfw ALIAS PkgConfig::GLFW)
    endif()
    add_library(imgui_glfw STATIC ${IMGUI_CORE_SOURCES}
        ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp)
    target_include_directories(imgui_glfw PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends ${implot_SOURCE_DIR})
    target_link_libraries(imgui_glfw PUBLIC glfw OpenGL::GL ${CMAKE_DL_LIBS})
    add_executable(ltsim_client_glfw src/main_glfw.cpp ${LTSIM_APP_SOURCES})
    target_link_libraries(ltsim_client_glfw PRIVATE ltsim_core imgui_glfw)
endif()

# ---- headless client (any OS, no window/GPU): software-rendered scripted screenshots
option(LTSIM_HEADLESS "Build the headless screenshot client" ON)
if(LTSIM_HEADLESS)
    add_library(imgui_headless STATIC ${IMGUI_CORE_SOURCES})
    target_include_directories(imgui_headless PUBLIC ${imgui_SOURCE_DIR} ${implot_SOURCE_DIR})
    if(MSVC)
        target_compile_options(imgui_headless PRIVATE /utf-8)
    endif()
    add_executable(ltsim_client_headless src/main_headless.cpp ${LTSIM_APP_SOURCES})
    target_link_libraries(ltsim_client_headless PRIVATE ltsim_core imgui_headless)
    if(WIN32)
        target_link_libraries(ltsim_client_headless PRIVATE comdlg32 shell32 ole32)
    endif()
endif()

# ---- core tests (any OS): needs python3 + the ltsim server, see tests/run_tests.sh
option(LTSIM_BUILD_TESTS "Build test_core" OFF)
if(LTSIM_BUILD_TESTS)
    add_executable(test_core tests/test_core.cpp)
    target_link_libraries(test_core PRIVATE ltsim_core)
endif()
