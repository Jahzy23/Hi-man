cmake_minimum_required(VERSION 3.21)
project(ReadyOrNotTool LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# The platform-independent half: projection, aim geometry, signature matching
# and the offset config. Builds anywhere, which is what makes it testable
# without the game or a Windows toolchain.
add_library(ron_core STATIC
    src/math/UEMath.cpp
    src/math/Projection.cpp
    src/math/AimMath.cpp
    src/core/PatternScan.cpp
    src/config/Offsets.cpp
    src/config/OffsetsFile.cpp
    src/features/Esp.cpp
    src/features/Aim.cpp
)
target_include_directories(ron_core PUBLIC src)

if(MSVC)
    target_compile_options(ron_core PRIVATE /W4 /permissive-)
else()
    target_compile_options(ron_core PRIVATE -Wall -Wextra)
endif()

# ---------------------------------------------------------------------------
# Tests. Always available; this is the only part that can be verified off the
# target machine.
# ---------------------------------------------------------------------------
option(RON_BUILD_TESTS "Build the unit tests" ON)

if(RON_BUILD_TESTS)
    enable_testing()
    foreach(test_name projection aimmath pattern offsetsfile features)
        add_executable(test_${test_name} tests/test_${test_name}.cpp)
        target_link_libraries(test_${test_name} PRIVATE ron_core)
        add_test(NAME ${test_name} COMMAND test_${test_name})
    endforeach()
endif()

# ---------------------------------------------------------------------------
# The injected DLL. Windows and MSVC only.
# ---------------------------------------------------------------------------
if(NOT WIN32)
    message(STATUS "Not Windows: building ron_core and the tests only. "
                   "The DLL target needs MSVC, the Windows SDK and D3D11.")
    return()
endif()

include(FetchContent)

# Pinned to tags verified to exist upstream.
FetchContent_Declare(minhook
    GIT_REPOSITORY https://github.com/TsudaKageyu/minhook.git
    GIT_TAG        v1.3.4
    GIT_SHALLOW    TRUE
)
FetchContent_Declare(imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG        v1.93.1
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(minhook imgui)

add_library(imgui_dx11 STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp
)
target_include_directories(imgui_dx11 PUBLIC
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
)
target_link_libraries(imgui_dx11 PUBLIC d3d11 dxgi dxguid)

add_library(ron_tool SHARED
    src/dllmain.cpp
    src/Tool.cpp
    src/core/Log.cpp
    src/core/SafeMemory.cpp
    src/core/ModuleInfo.cpp
    src/core/ModuleScan.cpp
    src/sdk/UeTypes.cpp
    src/sdk/NameResolver.cpp
    src/sdk/WorldSnapshot.cpp
    src/features/AimApplier.cpp
    src/hooks/Hook.cpp
    src/render/PresentHook.cpp
    src/render/Overlay.cpp
)
target_link_libraries(ron_tool PRIVATE ron_core imgui_dx11 minhook d3d11 dxgi dxguid)
target_compile_options(ron_tool PRIVATE /W4 /permissive- /MP)
# SafeMemory.cpp uses __try/__except around guarded reads.
set_source_files_properties(src/core/SafeMemory.cpp PROPERTIES COMPILE_FLAGS "/EHa")
set_target_properties(ron_tool PROPERTIES OUTPUT_NAME "ron_tool" PREFIX "")
