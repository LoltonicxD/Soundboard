cmake_minimum_required(VERSION 3.15)
project(soundboard CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Threads REQUIRED)

if(WIN32)
  add_executable(soundboard src/main.cpp src/audio_win.cpp)
  target_compile_definitions(soundboard PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _WINSOCK_DEPRECATED_NO_WARNINGS)
  target_link_libraries(soundboard PRIVATE winmm ws2_32)
else()
  add_executable(soundboard src/main.cpp src/audio_file.cpp)
endif()
target_link_libraries(soundboard PRIVATE Threads::Threads)

# L'interface web est copiée à côté de l'exécutable
add_custom_command(TARGET soundboard POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/web $<TARGET_FILE_DIR:soundboard>/web)
