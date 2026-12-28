# Desktop audio layer: RtAudio/RtMidi drivers and VST3 hosting (VST3 SDK, RtAudio, RtMidi: all MIT, under third_party/).
set(TP ${CMAKE_SOURCE_DIR}/third_party)
set(VST3 ${TP}/vst3sdk)
set(PLUGHOST ${CMAKE_SOURCE_DIR}/src/plughost)
set(CMAKE_AUTOMOC OFF)

# ---- VST3 SDK: only the hosting side, compiled directly (no SDK cmake machinery) ----
set(VST3_SRC
    base/source/baseiids.cpp base/source/fbuffer.cpp base/source/fdebug.cpp base/source/fdynlib.cpp
    base/source/fobject.cpp base/source/fstreamer.cpp base/source/fstring.cpp base/source/updatehandler.cpp
    base/thread/source/fcondition.cpp base/thread/source/flock.cpp
    pluginterfaces/base/conststringtable.cpp pluginterfaces/base/coreiids.cpp
    pluginterfaces/base/funknown.cpp pluginterfaces/base/ustring.cpp
    public.sdk/source/common/commoniids.cpp public.sdk/source/common/memorystream.cpp
    public.sdk/source/common/commonstringconvert.cpp
    public.sdk/source/vst/vstinitiids.cpp public.sdk/source/vst/vstpresetfile.cpp public.sdk/source/vst/utility/stringconvert.cpp
    public.sdk/source/vst/hosting/connectionproxy.cpp public.sdk/source/vst/hosting/eventlist.cpp
    public.sdk/source/vst/hosting/hostclasses.cpp public.sdk/source/vst/hosting/module.cpp
    public.sdk/source/vst/hosting/parameterchanges.cpp public.sdk/source/vst/hosting/pluginterfacesupport.cpp
    public.sdk/source/vst/hosting/plugprovider.cpp public.sdk/source/vst/hosting/processdata.cpp)
if(WIN32)
  list(APPEND VST3_SRC public.sdk/source/vst/hosting/module_win32.cpp public.sdk/source/common/threadchecker_win32.cpp)
elseif(APPLE)
  enable_language(OBJCXX)
  list(APPEND VST3_SRC public.sdk/source/vst/hosting/module_mac.mm public.sdk/source/common/threadchecker_mac.mm)
  set_source_files_properties(${VST3}/public.sdk/source/vst/hosting/module_mac.mm
    ${VST3}/public.sdk/source/common/threadchecker_mac.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
else()
  list(APPEND VST3_SRC public.sdk/source/vst/hosting/module_linux.cpp public.sdk/source/common/threadchecker_linux.cpp)
endif()
list(TRANSFORM VST3_SRC PREPEND ${VST3}/)
add_library(vst3sdk STATIC ${VST3_SRC})
target_include_directories(vst3sdk SYSTEM PUBLIC ${VST3})
target_compile_definitions(vst3sdk PUBLIC $<IF:$<CONFIG:Debug>,DEVELOPMENT=1,RELEASE=1>)
if(APPLE)
  target_link_libraries(vst3sdk PUBLIC "-framework Cocoa" "-framework CoreFoundation")
elseif(NOT WIN32)
  target_link_libraries(vst3sdk PUBLIC ${CMAKE_DL_LIBS})
endif()
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
  target_compile_options(vst3sdk PRIVATE -w)  # not warning-clean, not our code
endif()
if(MSVC)
  target_compile_options(vst3sdk PRIVATE /Zc:char8_t-)  # module_win32.cpp takes u8string() for a std::string
endif()

# ---- RtAudio / RtMidi ----
set(RTAUDIO_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(RTAUDIO_BUILD_STATIC_LIBS ON CACHE BOOL "" FORCE)
set(RTAUDIO_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(RTMIDI_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(RTMIDI_BUILD_STATIC_LIBS ON CACHE BOOL "" FORCE)
set(RTMIDI_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
if(WIN32)
  set(RTAUDIO_API_ASIO OFF CACHE BOOL "" FORCE)
  set(RTAUDIO_API_WASAPI ON CACHE BOOL "" FORCE)
  set(RTAUDIO_API_DS OFF CACHE BOOL "" FORCE)
  set(RTAUDIO_API_JACK OFF CACHE BOOL "" FORCE)  # cross builds must not pick up the host's JACK/Pulse
  set(RTAUDIO_API_PULSE OFF CACHE BOOL "" FORCE)
  set(RTMIDI_API_JACK OFF CACHE BOOL "" FORCE)
endif()
set(RTAUDIO_API_JACK OFF CACHE BOOL "" FORCE)  # jack_driver.cpp, which needs no library to start
set(BUILD_SHARED_LIBS OFF)
add_subdirectory(${TP}/RtAudio ${CMAKE_CURRENT_BINARY_DIR}/RtAudio EXCLUDE_FROM_ALL)
add_subdirectory(${TP}/RtMidi ${CMAKE_CURRENT_BINARY_DIR}/RtMidi EXCLUDE_FROM_ALL)

if(WIN32)  # Steinberg's ASIO SDK, under the GPL 3 since 2.3.4
  include(FetchContent)
  FetchContent_Declare(asiosdk URL https://github.com/audiosdk/asio/archive/496a0765b8bb9c26f764f22f9a9712a937177db2.tar.gz
    URL_HASH SHA256=c64c3401764a85cdc7395ed258a094e18f2eadca0cd446acbf7ba2609f0b822c DOWNLOAD_EXTRACT_TIMESTAMP OFF)
  FetchContent_MakeAvailable(asiosdk)
  # Inside rtaudio: a library of its own would have to be exported with it
  set(asio ${asiosdk_SOURCE_DIR}/common/asio.cpp ${asiosdk_SOURCE_DIR}/host/asiodrivers.cpp ${asiosdk_SOURCE_DIR}/host/pc/asiolist.cpp)
  target_sources(rtaudio PRIVATE ${asio})
  if(MSVC)
    target_compile_options(rtaudio PRIVATE /FIole2.h)  # WIN32_LEAN_AND_MEAN leaves COM out
    set_source_files_properties(${asio} TARGET_DIRECTORY rtaudio PROPERTIES COMPILE_OPTIONS /w)
  endif()
  target_compile_definitions(rtaudio PRIVATE __WINDOWS_ASIO__)
  target_include_directories(rtaudio PRIVATE asio ${asiosdk_SOURCE_DIR}/common ${asiosdk_SOURCE_DIR}/host ${asiosdk_SOURCE_DIR}/host/pc)
  target_link_libraries(rtaudio ole32 advapi32 user32)
endif()

# ---- hosting class, shared with the scanner process ----
add_library(tram_plughost STATIC ${PLUGHOST}/vst3_plugin.cpp ${PLUGHOST}/vst3_plugin.h)
target_include_directories(tram_plughost PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(tram_plughost PUBLIC vst3sdk)

# Loads one plugin and prints what it contains; a crash only takes this process down. Installed next to the app.
add_executable(tram_vst3scan vst3scan_main.cpp)
target_include_directories(tram_vst3scan PRIVATE ${TP}/json/single_include)
target_link_libraries(tram_vst3scan PRIVATE tram_plughost)
set_target_properties(tram_vst3scan PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

# ---- drivers, processor adapter, scanner, editors ----
set(CMAKE_AUTOMOC ON)
add_library(tram_audio STATIC rt_audio_driver.cpp jack_driver.cpp jack_driver.h rt_midi_driver.cpp vst3_processor.cpp vst3_processor.h
  plugin_scanner.cpp plugin_scanner.h plugin_editor.cpp plugin_editor.h plugin_host.cpp plugin_host.h)
target_include_directories(tram_audio PUBLIC ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/engine/include ${TP}/json/single_include
  PRIVATE ${TP}/RtAudio ${TP}/RtMidi)
target_link_libraries(tram_audio PUBLIC tram_lib tram_plughost rtaudio rtmidi Qt6::Core Qt6::Gui Qt6::Widgets)
add_dependencies(tram_audio tram_vst3scan)
if(WIN32)
  target_include_directories(tram_audio PRIVATE ${asiosdk_SOURCE_DIR}/common ${asiosdk_SOURCE_DIR}/host ${asiosdk_SOURCE_DIR}/host/pc)
endif()
if(UNIX AND NOT APPLE)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(XCB REQUIRED IMPORTED_TARGET xcb)  # plugin editors are X11 windows (XWayland under Wayland)
  target_sources(tram_audio PRIVATE x11_window.cpp x11_window.h)
  target_link_libraries(tram_audio PUBLIC PkgConfig::XCB)
endif()
# The drivers and the vst3: factory register themselves from static objects, so the library is always linked whole.
target_link_libraries(tram_lib PUBLIC "$<LINK_LIBRARY:WHOLE_ARCHIVE,tram_audio>")

# ---- plugins for audio_test: a gain with a sidechain, and one that crashes when it is loaded ----
set(CMAKE_AUTOMOC OFF)
if(WIN32)
  set(plug_main dllmain)
  set(plug_dir x86_64-win)
elseif(APPLE)
  set(plug_main macmain)
  set(plug_dir MacOS)
else()
  set(plug_main linuxmain)
  set(plug_dir ${CMAKE_SYSTEM_PROCESSOR}-linux)
endif()
foreach(t TramTestGain TramTestCrash)
  add_library(${t} MODULE ${PLUGHOST}/test_plugin.cpp ${VST3}/public.sdk/source/main/pluginfactory.cpp
    ${VST3}/public.sdk/source/main/moduleinit.cpp ${VST3}/public.sdk/source/main/${plug_main}.cpp
    ${VST3}/public.sdk/source/vst/vstsinglecomponenteffect.cpp ${VST3}/public.sdk/source/vst/vstbus.cpp
    ${VST3}/public.sdk/source/vst/vstparameters.cpp ${VST3}/public.sdk/source/vst/vstcomponentbase.cpp
    ${VST3}/public.sdk/source/common/pluginview.cpp ${VST3}/base/source/timer.cpp)
  target_link_libraries(${t} PRIVATE vst3sdk)
  if(MSVC)
    target_compile_options(${t} PRIVATE /Zc:char8_t-)
  else()
    target_compile_options(${t} PRIVATE -w)
  endif()
  if(UNIX AND NOT APPLE)
    target_link_options(${t} PRIVATE -Wl,--no-undefined)
  endif()
  set_target_properties(${t} PROPERTIES PREFIX "" CXX_VISIBILITY_PRESET hidden)
  if(APPLE)
    set_target_properties(${t} PROPERTIES BUNDLE TRUE BUNDLE_EXTENSION vst3 LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/testplugs)
  else()
    set_target_properties(${t} PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/testplugs/${t}.vst3/Contents/${plug_dir})
  endif()
  if(WIN32)
    set_target_properties(${t} PROPERTIES SUFFIX .vst3)
  endif()
  add_dependencies(tram_audio ${t})
endforeach()
target_compile_definitions(TramTestCrash PRIVATE TRAM_TEST_CRASH=1)
