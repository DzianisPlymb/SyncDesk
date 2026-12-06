cmake_minimum_required(VERSION 3.16)
project(SyncDesk LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(syncdesk SHARED native/engine.cpp)

enable_testing()
find_package(Python3 COMPONENTS Interpreter REQUIRED)

add_library(protocol_test SHARED native/engine.cpp)
target_compile_definitions(protocol_test PRIVATE SYNCDESK_PROTOCOL_TEST)

add_test(
    NAME real_sftp_subsystem
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/scenarios.py $<TARGET_FILE:protocol_test>
)
