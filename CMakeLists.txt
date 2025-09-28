cmake_minimum_required(VERSION 3.16)
project(srtla_rec VERSION 1.0.0)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/cmake/Modules")

find_package(spdlog REQUIRED)

# Windows-specific libraries and settings
if(WIN32)
    set(WINDOWS_LIBS ws2_32 advapi32)
    add_definitions(-DNOMINMAX -D_WIN32_WINNT=0x0601)
else()
    set(WINDOWS_LIBS "")
endif()

add_library(common_obj OBJECT
    src/common.c
    src/common.h)

# Link Windows libraries to common_obj if needed
if(WIN32)
    target_link_libraries(common_obj PRIVATE ${WINDOWS_LIBS})
endif()

add_executable(srtla_rec
    src/receiver.cpp
    src/receiver.h)

target_include_directories(srtla_rec PRIVATE
    "deps/argparse/include")

if(WIN32)
    target_link_libraries(srtla_rec PRIVATE
        common_obj
        spdlog::spdlog
        ${WINDOWS_LIBS}
    )
else()
    target_link_libraries(srtla_rec PRIVATE
        common_obj
        spdlog::spdlog
        -Wl,-rpath,/usr/local/lib
    )
endif()

target_compile_features(srtla_rec PRIVATE cxx_std_17)
#target_compile_options(srtla_rec PRIVATE -Wall -Wextra)
target_compile_definitions(srtla_rec PUBLIC VERSION="${CMAKE_PROJECT_VERSION}")

add_executable(srtla_send
    src/sender.cpp
    src/sender.h)

target_include_directories(srtla_send PRIVATE
    "deps/argparse/include")

if(WIN32)
    target_link_libraries(srtla_send PRIVATE
        common_obj
        spdlog::spdlog
        ${WINDOWS_LIBS}
    )
else()
    target_link_libraries(srtla_send PRIVATE
        common_obj
        spdlog::spdlog
        -Wl,-rpath,/usr/local/lib
    )
endif()

target_compile_features(srtla_send PRIVATE cxx_std_17)
#target_compile_options(srtla_send PRIVATE -Wall -Wextra)
target_compile_definitions(srtla_send PUBLIC VERSION="${CMAKE_PROJECT_VERSION}")

set(CMAKE_BUILD_TYPE RelWithDebInfo)
install(TARGETS srtla_rec srtla_send RUNTIME DESTINATION bin)
