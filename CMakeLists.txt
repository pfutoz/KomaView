cmake_minimum_required(VERSION 3.24)
project(KomaView VERSION 1.3.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    add_compile_options(/utf-8 /W4 /EHsc /permissive- /Zc:__cplusplus /Zi)
    add_link_options(/DEBUG)
    add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
endif()

include(FetchContent)

# Dear ImGui (docking branch)
FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG docking
    GIT_SHALLOW TRUE
)

# nlohmann/json
FetchContent_Declare(
    nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.11.3
    GIT_SHALLOW TRUE
)

# stb (fallback image decoder)
FetchContent_Declare(
    stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG master
    GIT_SHALLOW TRUE
)

# GoogleTest
FetchContent_Declare(
    googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG v1.15.2
    GIT_SHALLOW TRUE
)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)

FetchContent_MakeAvailable(imgui nlohmann_json stb googletest)

# Build Dear ImGui library (Win32 + DX12 backends)
add_library(imgui_dx12 STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_dx12.cpp
)
target_include_directories(imgui_dx12 PUBLIC
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
)
target_link_libraries(imgui_dx12 PUBLIC d3d12 dxgi)
if(MSVC)
    target_compile_options(imgui_dx12 PRIVATE /W0)
endif()

# External prebuilt dependencies (downloaded by scripts/setup_deps.ps1)
set(ORT_ROOT "${CMAKE_SOURCE_DIR}/third_party/onnxruntime-directml")
set(SEVENZIP_ROOT "${CMAKE_SOURCE_DIR}/third_party/7zip")
set(PDFIUM_ROOT "${CMAKE_SOURCE_DIR}/third_party/pdfium")

if(NOT EXISTS "${ORT_ROOT}/lib/onnxruntime.lib")
    message(FATAL_ERROR "ONNX Runtime DirectML not found at ${ORT_ROOT}. Run scripts/setup_deps.ps1 first.")
endif()

# ------------------------------------------------------------------------------
# Common library (shared between KomaView, KomaWorker, and tests)
# ------------------------------------------------------------------------------
add_library(koma_common STATIC
    src/common/natural_sort.cpp
    src/common/ipc_protocol.cpp
    src/common/logger.cpp
    src/common/version.cpp
    src/app/history_manager.cpp
)
target_compile_definitions(koma_common PUBLIC
    KOMA_APP_VERSION="${PROJECT_VERSION}"
)
target_include_directories(koma_common PUBLIC
    ${CMAKE_SOURCE_DIR}/src
)
target_link_libraries(koma_common PUBLIC
    shlwapi
    dbghelp
    shell32
    nlohmann_json::nlohmann_json
)

# ------------------------------------------------------------------------------
# Upscaler tile processor (reusable in unit tests without DX12)
# ------------------------------------------------------------------------------
add_library(koma_tile STATIC
    src/app/upscaler/tile_processor.cpp
)
target_include_directories(koma_tile PUBLIC
    ${CMAKE_SOURCE_DIR}/src
)

# ------------------------------------------------------------------------------
# Worker library & executable (KomaWorker.exe)
# ------------------------------------------------------------------------------
add_library(koma_worker_core STATIC
    src/worker/sevenzip_bridge.cpp
    src/worker/solid_cache.cpp
    src/worker/image_decoder.cpp
    src/worker/pdf_renderer.cpp
)
target_include_directories(koma_worker_core PUBLIC
    ${CMAKE_SOURCE_DIR}/src
    ${stb_SOURCE_DIR}
)
target_link_libraries(koma_worker_core PUBLIC
    koma_common
    windowscodecs
    ole32
    oleaut32
)

add_executable(KomaWorker
    src/worker/main.cpp
)
target_link_libraries(KomaWorker PRIVATE koma_worker_core)

# ------------------------------------------------------------------------------
# Main Viewer application (KomaView.exe)
# ------------------------------------------------------------------------------
add_executable(KomaView WIN32
    src/app/komaview.rc
    src/app/main.cpp
    src/app/app_controller.cpp
    src/app/update_manager.cpp
    src/app/vfs_manager.cpp
    src/app/prefetch_engine.cpp
    src/app/renderer/dx12_context.cpp
    src/app/renderer/texture_manager.cpp
    src/app/renderer/manga_renderer.cpp
    src/app/upscaler/dml_upscaler.cpp
    src/app/upscaler/upscale_queue.cpp
    src/app/ui/ui_manager.cpp
    src/app/ui/icon_toolbar.cpp
    src/app/ui/splash_overlay.cpp
    src/app/ui/sidebar_panel.cpp
    src/app/ui/filmstrip_bar.cpp
    src/app/ui/settings_overlay.cpp
    src/app/ui/keybind_overlay.cpp
)
target_include_directories(KomaView PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${ORT_ROOT}/include
)
target_link_libraries(KomaView PRIVATE
    koma_common
    koma_tile
    imgui_dx12
    "${ORT_ROOT}/lib/onnxruntime.lib"
    d3d12
    dxgi
    d3dcompiler
    dxguid
    windowscodecs
    ole32
    shell32
    comdlg32
    dwmapi
    winhttp
)

# Copy runtime DLLs & shaders next to executables
add_custom_command(TARGET KomaView POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${ORT_ROOT}/bin/onnxruntime.dll" "$<TARGET_FILE_DIR:KomaView>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${ORT_ROOT}/bin/DirectML.dll" "$<TARGET_FILE_DIR:KomaView>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SEVENZIP_ROOT}/7z.dll" "$<TARGET_FILE_DIR:KomaView>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PDFIUM_ROOT}/bin/pdfium.dll" "$<TARGET_FILE_DIR:KomaView>"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:KomaView>/shaders"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_SOURCE_DIR}/src/app/renderer/shaders/manga_ps.hlsl" "$<TARGET_FILE_DIR:KomaView>/shaders/manga_ps.hlsl"
)

# ------------------------------------------------------------------------------
# Automated Tests (GoogleTest / CTest)
# ------------------------------------------------------------------------------
enable_testing()
add_executable(koma_tests
    tests/test_natural_sort.cpp
    tests/test_lru_cache.cpp
    tests/test_tile_processor.cpp
    tests/test_vfs_nested.cpp
    tests/test_pdf_renderer.cpp
    tests/test_history_manager.cpp
    tests/test_version_updater.cpp
)
target_link_libraries(koma_tests PRIVATE
    koma_common
    koma_tile
    koma_worker_core
    GTest::gtest_main
)
add_custom_command(TARGET koma_tests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SEVENZIP_ROOT}/7z.dll" "$<TARGET_FILE_DIR:koma_tests>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PDFIUM_ROOT}/bin/pdfium.dll" "$<TARGET_FILE_DIR:koma_tests>"
)

add_test(NAME koma_tests COMMAND koma_tests)
