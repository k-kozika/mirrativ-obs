cmake_minimum_required(VERSION 3.22)
project(obs-mirrativ VERSION 0.1.0 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
find_package(libobs 33 REQUIRED)
find_package(obs-frontend-api REQUIRED)
find_package(Qt6 REQUIRED COMPONENTS Widgets Network WebSockets Concurrent)
find_package(Threads REQUIRED)
add_library(mirrativ-core STATIC
  src/media/media.cpp
  src/network/session.cpp
  src/network/socket.cpp)
target_include_directories(mirrativ-core PUBLIC src)
target_link_libraries(mirrativ-core PUBLIC Qt6::Network Threads::Threads PRIVATE Qt6::WebSockets)
set(comment_sources
  src/comments/comments.cpp
  src/comments/commentlist.cpp)
add_library(obs-mirrativ MODULE
  src/plugin.cpp
  ${comment_sources}
  src/config/credentials.cpp
  src/config/settings.cpp
  src/media/output.cpp
  src/network/origin.cpp)
target_link_libraries(obs-mirrativ PRIVATE mirrativ-core OBS::libobs OBS::obs-frontend-api Qt6::Widgets Qt6::WebSockets Qt6::Concurrent)
set_target_properties(obs-mirrativ PROPERTIES PREFIX "")
install(TARGETS obs-mirrativ LIBRARY DESTINATION obs-mirrativ)
install(FILES data/manifest.json DESTINATION obs-mirrativ/data)
include(CTest)
if(BUILD_TESTING)
  add_executable(mirrativ-check tests/check.cpp)
  target_link_libraries(mirrativ-check PRIVATE mirrativ-core)
  add_test(NAME mirrativ-check COMMAND mirrativ-check)
  add_executable(mirrativ-comments-check tests/comments.cpp ${comment_sources})
  target_link_libraries(mirrativ-comments-check PRIVATE mirrativ-core OBS::libobs Qt6::Widgets Qt6::WebSockets)
  add_test(NAME mirrativ-comments-check COMMAND mirrativ-comments-check -platform offscreen)
endif()
