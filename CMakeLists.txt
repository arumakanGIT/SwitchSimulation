cmake_minimum_required(VERSION 3.10.0)
project(SwitchSimulation VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_executable(SwitchSimulation src/main.cpp
    include/EndHost.h
    src/EndHost.cpp
    include/Simulator.h
    src/Simulator.cpp
    include/Switch.h
    src/Switch.cpp
    include/Types.h)

include(CTest)
enable_testing()

set(CPACK_PROJECT_NAME ${PROJECT_NAME})
set(CPACK_PROJECT_VERSION ${PROJECT_VERSION})
include(CPack)

add_subdirectory(libs/logger)
target_link_libraries(SwitchSimulation PRIVATE logger)

target_include_directories(SwitchSimulation PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/logger
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
