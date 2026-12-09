cmake_minimum_required(VERSION 3.24)

# Must be set before project() so CUDA compiler detection targets Ampere (A6000), Ada (4090), Blackwell (5090)
set(CMAKE_CUDA_ARCHITECTURES "86;89;120" CACHE STRING "CUDA SM architectures")

project(AbuXRStudio
    VERSION 0.0.0.1
    DESCRIPTION "Abu XR Studio — Native C++20/Vulkan 1.3/CUDA Virtual Production Suite"
    LANGUAGES C CXX CUDA
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_CUDA_STANDARD 17)
set(CMAKE_CUDA_STANDARD_REQUIRED ON)
set(CMAKE_CUDA_EXTENSIONS OFF)

if(WIN32)
    add_compile_definitions(WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
endif()

if(MSVC)
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/W4> $<$<COMPILE_LANGUAGE:CXX>:/permissive-> $<$<COMPILE_LANGUAGE:CXX>:/utf-8> $<$<COMPILE_LANGUAGE:CXX>:/MP>)
    set(CMAKE_CUDA_FLAGS "${CMAKE_CUDA_FLAGS} --allow-unsupported-compiler")
endif()

find_package(CUDAToolkit REQUIRED)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

# Optional Blackmagic DeckLink SDK detection
set(ABUXR_DECKLINK_SDK_DIR "$ENV{ABUXR_DECKLINK_SDK_DIR}" CACHE PATH "Path to Blackmagic DeckLink SDK Win/include")
find_path(DECKLINK_INCLUDE_DIR
    NAMES DeckLinkAPI_h.h DeckLinkAPI.h
    PATHS
        "${ABUXR_DECKLINK_SDK_DIR}"
        "${ABUXR_DECKLINK_SDK_DIR}/Win/include"
        "C:/Program Files/Blackmagic Design/DeckLink SDK/Win/include"
        "C:/Blackmagic/DeckLink SDK/Win/include"
    NO_DEFAULT_PATH
)

if(DECKLINK_INCLUDE_DIR)
    message(STATUS "AbuXRStudio: DeckLink SDK found at ${DECKLINK_INCLUDE_DIR}")
    set(ABUXR_HAS_DECKLINK_SDK 1)
else()
    message(STATUS "AbuXRStudio: DeckLink SDK not found (building with Synthetic 4K24 GPU SDI + runtime-ready DeckLink backend stub)")
    set(ABUXR_HAS_DECKLINK_SDK 0)
endif()

# -----------------------------------------------------------------------------
# Pinned Dependencies via FetchContent (Zero LunarG SDK install required)
# -----------------------------------------------------------------------------
include(FetchContent)
set(FETCHCONTENT_QUIET OFF)

FetchContent_Declare(
    vulkan_headers
    GIT_REPOSITORY https://github.com/KhronosGroup/Vulkan-Headers.git
    GIT_TAG        v1.3.296
    GIT_SHALLOW    TRUE
)

set(VOLK_STATIC_DEFINES "VK_USE_PLATFORM_WIN32_KHR" CACHE STRING "" FORCE)
set(VOLK_PULL_IN_VULKAN OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    volk
    GIT_REPOSITORY https://github.com/zeux/volk.git
    GIT_TAG        vulkan-sdk-1.3.296.0
    GIT_SHALLOW    TRUE
)

set(GLFW_BUILD_DOCS     OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL        OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    glfw
    GIT_REPOSITORY https://github.com/glfw/glfw.git
    GIT_TAG        3.4
    GIT_SHALLOW    TRUE
)

FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG        docking
    GIT_SHALLOW    TRUE
)

FetchContent_Declare(
    glm
    GIT_REPOSITORY https://github.com/g-truc/glm.git
    GIT_TAG        1.0.1
    GIT_SHALLOW    TRUE
)

FetchContent_Declare(
    nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG        v3.11.3
    GIT_SHALLOW    TRUE
)

FetchContent_MakeAvailable(vulkan_headers volk glfw imgui glm nlohmann_json)

# Ensure volk sees the fetched Vulkan headers without needing LunarG VULKAN_SDK
target_link_libraries(volk PUBLIC Vulkan::Headers)

# Build Dear ImGui (Docking + GLFW + Vulkan with volk)
add_library(imgui_vk STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/imgui_demo.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_vulkan.cpp
)
target_include_directories(imgui_vk PUBLIC
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
    ${volk_SOURCE_DIR}
)
target_compile_definitions(imgui_vk PUBLIC
    VK_NO_PROTOTYPES
    VK_USE_PLATFORM_WIN32_KHR
    IMGUI_IMPL_VULKAN_USE_VOLK
)
target_link_libraries(imgui_vk PUBLIC glfw volk Vulkan::Headers)

# -----------------------------------------------------------------------------
# HLSL 6.0 -> Vulkan 1.3 SPIR-V Header Generation
# -----------------------------------------------------------------------------
set(ABUXR_SHADER_DIR "${CMAKE_CURRENT_SOURCE_DIR}/shaders")
set(ABUXR_GENERATED_DIR "${CMAKE_BINARY_DIR}/generated")
set(ABUXR_SPV_HEADER "${ABUXR_GENERATED_DIR}/spv_shaders.h")

file(GLOB ABUXR_HLSL_FILES CONFIGURE_DEPENDS "${ABUXR_SHADER_DIR}/*.hlsl")

add_custom_command(
    OUTPUT "${ABUXR_SPV_HEADER}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/embed_spv.py"
            --shader-dir "${ABUXR_SHADER_DIR}"
            --output "${ABUXR_SPV_HEADER}"
            --tools-dir "${CMAKE_BINARY_DIR}/_tools/dxc"
    DEPENDS ${ABUXR_HLSL_FILES} "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/embed_spv.py"
    COMMENT "Compiling AbuXRStudio HLSL shaders to Vulkan 1.3 SPIR-V"
    VERBATIM
)
add_custom_target(abuxr_shaders DEPENDS "${ABUXR_SPV_HEADER}")

# -----------------------------------------------------------------------------
# Core Engine Static Library (abuxr_core)
# -----------------------------------------------------------------------------
add_library(abuxr_core STATIC
    src/clock/abu_clock_client.cpp
    src/tracking/tracking_protocol.cpp
    src/tracking/pose_ring_buffer.cpp
    src/gpu/vulkan_context.cpp
    src/gpu/vulkan_cuda_interop.cu
    src/sdi/decklink_backend.cpp
    src/sdi/synthetic_sdi_device.cpp
    src/scene/usd_scene_loader.cpp
    src/scene/blender_sync_server.cpp
    src/render/scene_renderer.cpp
)
add_dependencies(abuxr_core abuxr_shaders)

target_include_directories(abuxr_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${ABUXR_GENERATED_DIR}
    ${volk_SOURCE_DIR}
)

if(DECKLINK_INCLUDE_DIR)
    target_include_directories(abuxr_core PRIVATE ${DECKLINK_INCLUDE_DIR})
endif()

target_compile_definitions(abuxr_core PUBLIC
    VK_NO_PROTOTYPES
    VK_USE_PLATFORM_WIN32_KHR
    GLM_FORCE_DEPTH_ZERO_TO_ONE
    ABUXR_HAS_DECKLINK_SDK=${ABUXR_HAS_DECKLINK_SDK}
)

target_link_libraries(abuxr_core PUBLIC
    volk
    Vulkan::Headers
    glfw
    glm::glm
    nlohmann_json::nlohmann_json
    CUDA::cudart
    CUDA::cuda_driver
)

if(WIN32)
    target_link_libraries(abuxr_core PUBLIC
        ws2_32
        winmm
        dwmapi
        ole32
        oleaut32
    )
endif()

# -----------------------------------------------------------------------------
# Studio Workstation Executable (abu-xr-studio)
# -----------------------------------------------------------------------------
add_executable(abu-xr-studio
    src/main.cpp
    src/ui/studio_app.cpp
)
target_link_libraries(abu-xr-studio PRIVATE
    abuxr_core
    imgui_vk
)

# -----------------------------------------------------------------------------
# Automated CTest Verification Suite
# -----------------------------------------------------------------------------
enable_testing()

add_executable(test_clock_and_tracking
    tests/test_clock_and_tracking.cpp
)
target_link_libraries(test_clock_and_tracking PRIVATE abuxr_core)
add_test(NAME test_clock_and_tracking COMMAND test_clock_and_tracking)

add_executable(test_vulkan_cuda_interop
    tests/test_vulkan_cuda_interop.cpp
)
target_link_libraries(test_vulkan_cuda_interop PRIVATE abuxr_core)
add_test(NAME test_vulkan_cuda_interop COMMAND test_vulkan_cuda_interop)

add_executable(test_scene_and_usd
    tests/test_scene_and_usd.cpp
)
target_link_libraries(test_scene_and_usd PRIVATE abuxr_core)
add_test(NAME test_scene_and_usd COMMAND test_scene_and_usd)

add_executable(test_vulkan_mrt_renderer
    tests/test_vulkan_mrt_renderer.cpp
)
target_link_libraries(test_vulkan_mrt_renderer PRIVATE abuxr_core)
add_test(NAME test_vulkan_mrt_renderer COMMAND test_vulkan_mrt_renderer)
