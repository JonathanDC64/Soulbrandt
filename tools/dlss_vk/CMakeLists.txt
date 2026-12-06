# The Vulkan DLSS bridge (spike, docs/197 section 5 step 6): ours (MIT), linked with NVIDIA's NGX library from the
# DLSS SDK folder at build time. Nothing of NVIDIA's is in the repository; a built bridge holds NVIDIA's code and
# is never shipped (built on the player's PC, like the D3D12 bridge).
#
#   cmake -S tools/dlss_vk -B <build> -G Ninja -DDLSS_SDK=<DLSS SDK folder>
cmake_minimum_required(VERSION 3.21)
project(dlss_vk_spike CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

set(DLSS_SDK "" CACHE PATH "NVIDIA's DLSS SDK folder (include/, lib/)")
if(NOT DLSS_SDK)
  message(FATAL_ERROR "set DLSS_SDK")
endif()
find_package(Vulkan REQUIRED)

if(WIN32)
  set(NGX_LIB "${DLSS_SDK}/lib/Windows_x86_64/x64/nvsdk_ngx_d.lib")
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
  set(NGX_LIB "${DLSS_SDK}/lib/Linux_aarch64/libnvsdk_ngx.a")
else()
  set(NGX_LIB "${DLSS_SDK}/lib/Linux_x86_64/libnvsdk_ngx.a")
endif()

# The bridge takes vkGetInstanceProcAddr / vkGetDeviceProcAddr from the caller: Vulkan's headers only.
add_library(des_dlss_vk_bridge SHARED bridge_vk.cpp)
target_include_directories(des_dlss_vk_bridge PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${DLSS_SDK}/include")
target_link_libraries(des_dlss_vk_bridge PRIVATE Vulkan::Headers "${NGX_LIB}" ${CMAKE_DL_LIBS})
if(NOT WIN32)
  # --exclude-libs: NGX's static library has its calls visible; only the bridge's 12 are exported.
  target_link_options(des_dlss_vk_bridge PRIVATE -Wl,--no-undefined -Wl,--exclude-libs,ALL)
endif()

add_executable(dlss_vk_smoke dlss_vk_smoke.cpp)
target_include_directories(dlss_vk_smoke PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(dlss_vk_smoke PRIVATE Vulkan::Vulkan ${CMAKE_DL_LIBS})
