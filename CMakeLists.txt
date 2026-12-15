cmake_minimum_required(VERSION 3.15)
project(Quicftp VERSION 0.3.0 LANGUAGES CXX)

# C++ standard
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Build options
option(BUILD_CLIENT "Build client library and CLI" ON)
option(BUILD_SERVER "Build server library and CLI" OFF) # Server is now Caddy (Docker)
option(BUILD_TESTING "Build unit tests" ON)

# Find Curl (Custom build or system)
# We expect the user to run scripts/build_curl_http3.sh to populate deps/dist
set(DEPS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/deps/dist")
if(EXISTS "${DEPS_DIR}")
    message(STATUS "Using custom libcurl build from ${DEPS_DIR}")
    include_directories(${DEPS_DIR}/include)
    link_directories(${DEPS_DIR}/lib)
    set(CURL_LIBRARY "${DEPS_DIR}/lib/libcurl.a")
    
    # We also need to link dependencies of static curl if not using shared
    find_package(OpenSSL REQUIRED)
    find_package(ZLIB REQUIRED)
    find_package(Threads REQUIRED)
else()
    message(STATUS "Using system libcurl")
    find_package(CURL REQUIRED)
endif()

# Include directories
include_directories(${CMAKE_CURRENT_SOURCE_DIR})

# Client library
if(BUILD_CLIENT)
    find_package(OpenSSL REQUIRED)

    add_library(quicftp_client STATIC
        quicftp_client.cc
        quicftp_ops.cc
    )
    target_link_libraries(quicftp_client PUBLIC OpenSSL::Crypto)

    if(EXISTS "${DEPS_DIR}")
        target_link_libraries(quicftp_client PUBLIC
            ${CURL_LIBRARY}
            OpenSSL::SSL
            ZLIB::ZLIB
            Threads::Threads
            dl
            pthread
        )
    else()
        target_link_libraries(quicftp_client PUBLIC CURL::libcurl)
    endif()

    add_executable(qfc quicftpclient-cli.cc qfc_interactive.cc)
    target_link_libraries(qfc PRIVATE quicftp_client)
    # Compatibility alias for scripts / CI that still call quicftpclient
    add_executable(quicftpclient quicftpclient-cli.cc qfc_interactive.cc)
    target_link_libraries(quicftpclient PRIVATE quicftp_client)
endif()

# Testing
if(BUILD_TESTING)
    enable_testing()

    include(FetchContent)
    FetchContent_Declare(
        googletest
        URL https://github.com/google/googletest/archive/refs/tags/v1.14.0.tar.gz
    )
    # Prevent overriding parent project's compiler/linker settings on Windows
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)

    add_executable(quicftp_tests
        tests/test_client.cc
        tests/test_error_types.cc
        tests/test_ops.cc
    )
    target_link_libraries(quicftp_tests
        quicftp_client
        GTest::gtest_main
    )
    target_include_directories(quicftp_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

    include(GoogleTest)
    gtest_discover_tests(quicftp_tests)
endif()

# Installation
install(TARGETS qfc quicftpclient
    RUNTIME DESTINATION bin
)

install(FILES quicftp_client.h
    DESTINATION include/quicftp
)
