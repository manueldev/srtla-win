cmake_minimum_required(VERSION 3.16)
project(srtla_rec VERSION 1.0.0)

# Set C++ standard
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Windows-specific libraries and settings
if(WIN32)
    set(WINDOWS_LIBS ws2_32 advapi32)
    add_definitions(-DNOMINMAX -D_WIN32_WINNT=0x0601)
    # Disable spdlog for Windows build to avoid dependency issues
    add_definitions(-DSPDLOG_DISABLED)
else()
    set(WINDOWS_LIBS "")
endif()

# Only try to find spdlog on non-Windows or when not cross-compiling
if(NOT WIN32 OR NOT CMAKE_CROSSCOMPILING)
    find_package(spdlog REQUIRED)
    set(SPDLOG_TARGET spdlog::spdlog)
else()
    # For Windows cross-compilation, create a dummy spdlog target
    add_library(spdlog_dummy INTERFACE)
    set(SPDLOG_TARGET spdlog_dummy)
endif()

add_library(common_obj OBJECT
    ../src/common.c
    ../src/common.h)

# Add Windows utilities for C++ functions
if(WIN32)
    add_library(win_utils_obj OBJECT
        ../src/win_utils.cpp)
    target_compile_features(win_utils_obj PRIVATE cxx_std_17)
endif()

target_compile_features(common_obj PRIVATE c_std_99)

add_executable(srtla_rec
    ../src/receiver.cpp
    ../src/receiver.h)

target_include_directories(srtla_rec PRIVATE
    "../deps/argparse/include")

target_link_libraries(srtla_rec PRIVATE
    common_obj
    ${SPDLOG_TARGET}
    ${WINDOWS_LIBS}
)

# Add Windows utilities for Windows builds
if(WIN32)
    target_link_libraries(srtla_rec PRIVATE win_utils_obj)
endif()

target_compile_features(srtla_rec PRIVATE cxx_std_17)
target_compile_definitions(srtla_rec PUBLIC VERSION="${CMAKE_PROJECT_VERSION}")

add_executable(srtla_send
    ../src/sender.cpp
    ../src/sender.h)

target_include_directories(srtla_send PRIVATE
    "../deps/argparse/include")

target_link_libraries(srtla_send PRIVATE
    common_obj
    ${SPDLOG_TARGET}
    ${WINDOWS_LIBS}
)

# Add Windows utilities for Windows builds  
if(WIN32)
    target_link_libraries(srtla_send PRIVATE win_utils_obj)
endif()

target_compile_features(srtla_send PRIVATE cxx_std_17)
target_compile_definitions(srtla_send PUBLIC VERSION="${CMAKE_PROJECT_VERSION}")

set(CMAKE_BUILD_TYPE RelWithDebInfo)
install(TARGETS srtla_rec srtla_send RUNTIME DESTINATION bin)