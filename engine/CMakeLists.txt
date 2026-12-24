cmake_minimum_required(VERSION 3.18)
project(sonora_engine CXX C)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(SONORA_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/include)

add_subdirectory(core)
add_subdirectory(dsp)

# Static libs with self-registering objects must be linked whole.
function(sonora_link_whole target lib)
  if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.24)
    target_link_libraries(${target} PRIVATE "$<LINK_LIBRARY:WHOLE_ARCHIVE,${lib}>")
  else()
    target_link_libraries(${target} PRIVATE -Wl,--whole-archive ${lib} -Wl,--no-whole-archive)
  endif()
endfunction()

function(sonora_link_modules target)
  sonora_link_whole(${target} sonora_core)
  foreach(m sonora_dsp)
    if(TARGET ${m})
      sonora_link_whole(${target} ${m})
      target_compile_definitions(${target} PRIVATE SONORA_HAS_${m}=1)
    endif()
  endforeach()
endfunction()

# ---- tests ----
if(NOT WIN32)  # they use POSIX calls; the tests of the program itself run everywhere
  enable_testing()
  add_subdirectory(tests)
endif()
