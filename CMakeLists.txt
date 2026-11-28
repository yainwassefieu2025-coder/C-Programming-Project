cmake_minimum_required(VERSION 3.16)
project(LiveAuctionServer VERSION 1.0.0 DESCRIPTION "Live auction server in C" LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

option(AUCTION_WERROR "Treat compiler warnings as errors" OFF)
option(AUCTION_SANITIZE "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(AUCTION_BUILD_TESTS "Build the unit and integration tests" ON)

find_package(Threads REQUIRED)

# Warnings and POSIX feature macro shared by every target.
add_library(project_options INTERFACE)
target_compile_definitions(project_options INTERFACE _POSIX_C_SOURCE=200809L)
target_compile_options(project_options INTERFACE
  -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes
  $<$<BOOL:${AUCTION_WERROR}>:-Werror>)
if(AUCTION_SANITIZE)
  target_compile_options(project_options INTERFACE -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(project_options INTERFACE -fsanitize=address,undefined)
endif()

# Core logic shared by server, client and tests.
add_library(auction_core STATIC
  src/protocol.c
  src/auction.c
  src/items.c
  src/net.c)
target_include_directories(auction_core PUBLIC src)
target_link_libraries(auction_core PUBLIC project_options)

add_executable(auction_server src/server.c)
target_link_libraries(auction_server PRIVATE auction_core Threads::Threads)

add_executable(auction_client src/client.c)
target_link_libraries(auction_client PRIVATE auction_core Threads::Threads)

install(TARGETS auction_server auction_client RUNTIME DESTINATION bin)

if(AUCTION_BUILD_TESTS)
  enable_testing()

  foreach(name protocol auction items net)
    add_executable(test_${name} tests/test_${name}.c)
    target_link_libraries(test_${name} PRIVATE auction_core)
    add_test(NAME ${name} COMMAND test_${name})
  endforeach()
  target_compile_definitions(test_items PRIVATE
    TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")

  find_program(BASH_PROGRAM bash)
  if(BASH_PROGRAM)
    add_test(NAME integration
      COMMAND ${BASH_PROGRAM} ${CMAKE_CURRENT_SOURCE_DIR}/tests/integration_test.sh
              $<TARGET_FILE:auction_server>)
    set_tests_properties(integration PROPERTIES TIMEOUT 60)
  endif()
endif()
