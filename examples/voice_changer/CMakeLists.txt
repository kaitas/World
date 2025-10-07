cmake_minimum_required(VERSION 3.10)

set(DIRECTORY_LIB voice_changer)

# Try to find PortAudio via pkg-config (Homebrew provides portaudio-2.0.pc)
find_package(PkgConfig QUIET)
if(PKG_CONFIG_FOUND)
  pkg_check_modules(PA QUIET portaudio-2.0)
endif()

if(PA_FOUND)
  add_executable(${DIRECTORY_LIB}_live live.cpp)
  target_link_libraries(${DIRECTORY_LIB}_live PUBLIC world world_tool ${PA_LIBRARIES})
  target_include_directories(${DIRECTORY_LIB}_live PRIVATE ${PA_INCLUDE_DIRS})
  target_compile_options(${DIRECTORY_LIB}_live PRIVATE ${PA_CFLAGS_OTHER})
  set_target_properties(${DIRECTORY_LIB}_live PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/example_bin")
  message(STATUS "Building voice_changer_live (PortAudio found via pkg-config)")
else()
  message(WARNING "PortAudio not found (pkg-config portaudio-2.0). Skipping voice_changer example. Install with: brew install portaudio")
endif()

