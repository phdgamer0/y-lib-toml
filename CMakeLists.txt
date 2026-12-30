cmake_minimum_required(VERSION 3.16)
project(y-lib-toml CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
# toml++ (header only): the installed package, else a download
find_package(tomlplusplus 3 CONFIG QUIET)
if(NOT tomlplusplus_FOUND)
    include(FetchContent)
    FetchContent_Declare(tomlplusplus
        URL https://github.com/marzer/tomlplusplus/archive/refs/tags/v3.5.3.tar.gz
        URL_HASH SHA256=0ba539d97d351fb66484f8331ba5225706d4ec7060dfa544738efa2846675919)
    FetchContent_MakeAvailable(tomlplusplus)
endif()
# y-- source tree to compile against; yenv passes its installed toolchain
set(YLANG_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../y---lang" CACHE PATH "y-- source directory")
set(YLIB_KIT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../y-lib-kit" CACHE PATH "folder of ymmlib.hpp")
add_library(y-toml SHARED module.cpp)
# symbols come from the ymm process at load time
if(APPLE)
    target_link_options(y-toml PRIVATE -undefined dynamic_lookup)
endif()
# headers of others are system includes: only our own code is held to -Wall -Wextra
target_include_directories(y-toml SYSTEM PRIVATE ${YLANG_DIR}/include ${YLANG_DIR}/include/ylang ${YLANG_DIR}/src ${YLIB_KIT_DIR})
target_link_libraries(y-toml PRIVATE tomlplusplus::tomlplusplus)
if(NOT MSVC)
    target_compile_options(y-toml PRIVATE -Wall -Wextra)
endif()
