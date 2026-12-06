# AMD's FSR 3.1 upscaler and frame generation, Vulkan backend, built from AMD's MIT source as shared
# libraries for Linux and the Mac (Windows takes AMD's own signed amd_fidelityfx_*_vk.dll; this builds there
# too, for comparing). Same exported calls as AMD's DLLs (ffxCreateContext, ffxDestroyContext, ffxConfigure,
# ffxQuery, ffxDispatch). The game downloads them on demand; .github/workflows/ffx-archive.yml makes the
# downloads.
#
#   cmake -S tools/ffx -B <build> -G Ninja -DFFX_KIT=<FidelityFX SDK>/Kits/FidelityFX
#
# AMD's files are copied and patched into <build>/ffx by prepare.py; nothing of AMD's is committed.
cmake_minimum_required(VERSION 3.21)
project(ffx_portable CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

set(FFX_KIT "" CACHE PATH "AMD FidelityFX SDK's Kits/FidelityFX folder")
if(NOT FFX_KIT)
  message(FATAL_ERROR "set FFX_KIT")
endif()
option(FFX_FG_SWAPCHAIN "build AMD's Vulkan frame generation swap chain" ${WIN32})

# The shader headers are SPIR-V, the same on every platform: FFX_GEN_DIR takes ones already made
# (gen_permutations.py), so a build machine without DXC needs none.
set(FFX_GEN_DIR "" CACHE PATH "folder with *_permutations.h already made (empty: make them with DXC)")

find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_package(Vulkan REQUIRED)
set(FFX_OUT "${CMAKE_BINARY_DIR}/ffx")
if(FFX_GEN_DIR)
  set(gen_args --gen "${FFX_GEN_DIR}")
else()
  find_program(FFX_DXC dxc HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin" REQUIRED)
  find_program(FFX_SPIRV_CROSS spirv-cross HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin" REQUIRED)
  set(gen_args --dxc "${FFX_DXC}" --spirv-cross "${FFX_SPIRV_CROSS}")
endif()
option(FFX_TRACE_ERRORS "print the file:line of every error AMD's code returns (porting aid)" OFF)
if(FFX_TRACE_ERRORS)
  list(APPEND gen_args --trace)
endif()
execute_process(
  COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/prepare.py" --kit "${FFX_KIT}" --out "${FFX_OUT}"
          ${gen_args}
  RESULT_VARIABLE rc)
if(rc)
  message(FATAL_ERROR "prepare.py failed (${rc})")
endif()
set(S "${FFX_OUT}/src")

set(FFX_COMMON
  ${S}/api/internal/ffx_api.cpp
  ${S}/api/internal/ffx_assert.cpp
  ${S}/api/internal/ffx_message.cpp
  ${S}/api/internal/ffx_object_management.cpp
  ${S}/api/internal/ffx_query_fallback.cpp
  ${S}/backend/vk/ffx_vk.cpp
  ${S}/backend/vk/ffx_backends_vk.cpp)

# The Mac: the game's Vulkan loader is its own (Contents/Frameworks/libvulkan.1.dylib, opened by path), not the one
# linked here (Homebrew's, by an absolute path). So the libraries name it @rpath/libvulkan.1.dylib and look in the
# app's Frameworks folder, then beside themselves: dyld hands them the loader the game already opened.
function(ffx_mac_loader target)
  if(APPLE)
    set_target_properties(${target} PROPERTIES
      INSTALL_RPATH "@executable_path/../Frameworks;@loader_path" BUILD_WITH_INSTALL_RPATH ON)
    add_custom_command(TARGET ${target} POST_BUILD
      COMMAND "${CMAKE_COMMAND}" "-DFILE=$<TARGET_FILE:${target}>" -P "${CMAKE_CURRENT_SOURCE_DIR}/mac_loader.cmake")
  endif()
endfunction()

function(ffx_lib name)
  cmake_parse_arguments(L "" "" "SOURCES;DEFINES" ${ARGN})
  add_library(${name} SHARED ${FFX_COMMON} ${L_SOURCES})
  target_include_directories(${name} PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src" "${S}" "${S}/api/internal" "${FFX_OUT}/gen")
  # No FFX_BUILD_AS_DLL: as in AMD's DLLs, only the five FFX_API_ENTRY calls are exported.
  target_compile_definitions(${name} PRIVATE FFX_BACKEND_VK=1 ${L_DEFINES})
  target_link_libraries(${name} PRIVATE Vulkan::Vulkan)
  if(MSVC)
    target_compile_options(${name} PRIVATE "/FI${CMAKE_CURRENT_SOURCE_DIR}/src/ffx_portable_compat.h" /bigobj /W0)
    target_compile_definitions(${name} PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
  else()
    target_compile_options(${name} PRIVATE -include "${CMAKE_CURRENT_SOURCE_DIR}/src/ffx_portable_compat.h" -w
                           -fms-extensions)
  endif()
  ffx_mac_loader(${name})
endfunction()

ffx_lib(amd_fidelityfx_upscaler_vk
  SOURCES
    ${S}/upscalers/fsr3/internal/ffx_fsr3upscaler.cpp
    ${S}/upscalers/fsr3/internal/ffx_fsr3upscaler_shaderblobs.cpp
    ${S}/upscalers/fsr3/internal/ffx_provider_fsr3upscale.cpp
    src/providers_upscaler.cpp
  DEFINES FFX_UPSCALER=1)

set(FG_SOURCES
  ${S}/framegeneration/fsr3/internal/ffx_frameinterpolation.cpp
  ${S}/framegeneration/fsr3/internal/ffx_frameinterpolation_shaderblobs.cpp
  ${S}/framegeneration/fsr3/internal/ffx_opticalflow.cpp
  ${S}/framegeneration/fsr3/internal/ffx_opticalflow_shaderblobs.cpp
  ${S}/framegeneration/fsr3/internal/ffx_provider_fsr3framegeneration.cpp
  src/providers_framegeneration.cpp)
if(FFX_FG_SWAPCHAIN)
  file(GLOB FG_SWAP "${S}/framegeneration/fsr3/vk/*.cpp")
  list(APPEND FG_SOURCES ${FG_SWAP})
endif()
ffx_lib(amd_fidelityfx_framegeneration_vk SOURCES ${FG_SOURCES}
  DEFINES FFX_FRAMEGENERATION=1 FFX_FG_SWAPCHAIN=$<BOOL:${FFX_FG_SWAPCHAIN}>)

add_executable(ffx_smoke test/ffx_smoke.cpp)
target_include_directories(ffx_smoke PRIVATE
  "${S}/api/include" "${S}/upscalers/include" "${S}/framegeneration/include")
target_link_libraries(ffx_smoke PRIVATE Vulkan::Vulkan ${CMAKE_DL_LIBS})
if(MSVC)
  target_compile_definitions(ffx_smoke PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
else()
  target_compile_options(ffx_smoke PRIVATE -include "${CMAKE_CURRENT_SOURCE_DIR}/src/ffx_portable_compat.h")
endif()
# (on the Mac the smoke test takes the loader the same way, so it and the libraries share one: copy the loader
# into the build folder before running it)
ffx_mac_loader(ffx_smoke)
