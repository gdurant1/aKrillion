cmake_minimum_required(VERSION 3.16)
project(WagerPlatformer CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Threads REQUIRED)
find_package(OpenSSL)
if(NOT OpenSSL_FOUND)
    message(FATAL_ERROR
        "OpenSSL was not found. Install it first:\n"
        "  Ubuntu/Debian: sudo apt-get install -y libssl-dev\n"
        "  macOS:         brew install openssl, then add -DOPENSSL_ROOT_DIR=$(brew --prefix openssl)")
endif()

add_executable(wager_server main.cpp)

# The program is created next to main.cpp, so it can be started with ./wager_server
set_target_properties(wager_server PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_CURRENT_SOURCE_DIR}>")

target_compile_definitions(wager_server PRIVATE CPPHTTPLIB_OPENSSL_SUPPORT)
target_link_libraries(wager_server PRIVATE OpenSSL::SSL OpenSSL::Crypto Threads::Threads)

if(MSVC)
    target_compile_options(wager_server PRIVATE /W3 /utf-8)
else()
    target_compile_options(wager_server PRIVATE -Wall -Wextra)
endif()

# Windows needs the socket and certificate libraries for the web server code
if(WIN32)
    target_compile_definitions(wager_server PRIVATE _WIN32_WINNT=0x0A00)
    target_link_libraries(wager_server PRIVATE ws2_32 crypt32)
endif()

foreach(dir frontend Frontend)
    set(candidate "${CMAKE_CURRENT_SOURCE_DIR}/../${dir}")
    if(EXISTS "${candidate}/index.html")
        get_filename_component(WAGER_FRONTEND_PATH "${candidate}" ABSOLUTE)
        break()
    endif()
endforeach()
if(WAGER_FRONTEND_PATH)
    message(STATUS "Frontend folder: ${WAGER_FRONTEND_PATH}")
    target_compile_definitions(wager_server PRIVATE WAGER_FRONTEND_DIR="${WAGER_FRONTEND_PATH}")
else()
    message(STATUS "No frontend/index.html next to backend/. Set FRONTEND_DIR when running the server.")
endif()

# ---- BRIDGES (optional) ---------------------------------------------------------
option(WAGER_WITH_BRIDGES "Build with the BRIDGES visualizations when the library is found" ON)

if(DEFINED ENV{HOME})
    set(bridges_default "$ENV{HOME}/bridges-cxx")
elseif(DEFINED ENV{USERPROFILE})
    set(bridges_default "$ENV{USERPROFILE}/bridges-cxx")
else()
    set(bridges_default "bridges-cxx")
endif()
set(BRIDGES_DIR "${bridges_default}" CACHE PATH "Folder that holds BRIDGES include/ and lib/")

set(use_bridges OFF)
if(WAGER_WITH_BRIDGES)
    if(EXISTS "${BRIDGES_DIR}/include/Bridges.h")
        find_package(CURL)
        if(CURL_FOUND)
            set(use_bridges ON)
        else()
            message(WARNING "BRIDGES found, but libcurl was not (Ubuntu: sudo apt-get install -y libcurl4-openssl-dev). Building without BRIDGES.")
        endif()
    else()
        message(STATUS "BRIDGES not found in ${BRIDGES_DIR}; building without it")
    endif()
endif()

if(use_bridges)
    message(STATUS "BRIDGES found in ${BRIDGES_DIR}")
    target_include_directories(wager_server PRIVATE "${BRIDGES_DIR}/include")
    if(EXISTS "${BRIDGES_DIR}/lib")
        target_link_directories(wager_server PRIVATE "${BRIDGES_DIR}/lib")
    endif()
    target_link_libraries(wager_server PRIVATE CURL::libcurl)
else()
    target_compile_definitions(wager_server PRIVATE WAGER_NO_BRIDGES)
endif()