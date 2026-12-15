cmake_minimum_required(VERSION 3.10.0)
project(SwitchSimulation VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_executable(SwitchSimulation
    src/main.cpp
    src/Port.cpp
    src/Switch.cpp
    src/EndHost.cpp
    src/Simulator.cpp
    src/ThreadPool.cpp
    src/SocketNode.cpp
    src/NodeCli.cpp
    include/LoopDetect.h
    src/LoopDetect.cpp
    src/Eoam.cpp
    src/Lacp.cpp
)

include(CTest)
enable_testing()

set(CPACK_PROJECT_NAME ${PROJECT_NAME})
set(CPACK_PROJECT_VERSION ${PROJECT_VERSION})
include(CPack)

find_package(Threads REQUIRED)

add_subdirectory(libs/logger)
target_link_libraries(SwitchSimulation PRIVATE logger Threads::Threads)

target_include_directories(SwitchSimulation PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/logger
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
