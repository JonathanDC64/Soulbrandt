# The Mac, after linking (CMakeLists.txt, ffx_mac_loader): FILE names the Vulkan loader it was linked with by
# that loader's own path (Homebrew's); point it at @rpath/libvulkan.1.dylib instead and sign the file again
# (install_name_tool breaks the signature, and Apple silicon loads no unsigned code).
#
#   cmake -DFILE=<library or program> -P mac_loader.cmake
execute_process(COMMAND otool -L "${FILE}" OUTPUT_VARIABLE deps RESULT_VARIABLE rc)
if(rc)
  message(FATAL_ERROR "otool -L ${FILE} failed (${rc})")
endif()
string(REGEX MATCH "[\t ]([^\t (]*libvulkan[^\t (]*\\.dylib)" found "${deps}")
set(old "${CMAKE_MATCH_1}")
if(NOT old)
  message(FATAL_ERROR "${FILE} names no Vulkan loader:\n${deps}")
endif()
if(NOT old STREQUAL "@rpath/libvulkan.1.dylib")
  execute_process(COMMAND install_name_tool -change "${old}" "@rpath/libvulkan.1.dylib" "${FILE}" RESULT_VARIABLE rc)
  if(rc)
    message(FATAL_ERROR "install_name_tool on ${FILE} failed (${rc})")
  endif()
  execute_process(COMMAND codesign --force --sign - "${FILE}" RESULT_VARIABLE rc)
  if(rc)
    message(FATAL_ERROR "codesign on ${FILE} failed (${rc})")
  endif()
endif()
