cmake_minimum_required(VERSION 3.16)
project(SyphiceWebServer VERSION 0.1.3 LANGUAGES CXX)

# CI may build with an auto-incremented release version without touching the
# source tree (e.g. -DSWS_VERSION_OVERRIDE=0.1.4).
if(DEFINED SWS_VERSION_OVERRIDE AND NOT SWS_VERSION_OVERRIDE STREQUAL "")
    if(NOT SWS_VERSION_OVERRIDE MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)$")
        message(FATAL_ERROR
            "SWS_VERSION_OVERRIDE must be MAJOR.MINOR.PATCH, got '${SWS_VERSION_OVERRIDE}'")
    endif()
    set(SyphiceWebServer_VERSION "${SWS_VERSION_OVERRIDE}")
    set(SyphiceWebServer_VERSION_MAJOR "${CMAKE_MATCH_1}")
    set(SyphiceWebServer_VERSION_MINOR "${CMAKE_MATCH_2}")
    set(SyphiceWebServer_VERSION_PATCH "${CMAKE_MATCH_3}")
    message(STATUS "Using version override ${SyphiceWebServer_VERSION}")
endif()

# Match the MSVC runtime against static vcpkg triplets (x64-windows-static uses /MT).
option(SWS_STATIC_MSVC_RUNTIME "Use the static MSVC runtime (/MT) for MSVC builds" OFF)
if(MSVC AND SWS_STATIC_MSVC_RUNTIME)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ---------------------------------------------------------------------------
# Drogon framework dependency
# ---------------------------------------------------------------------------
# Prefer system-installed Drogon; fall back to FetchContent auto-download.
#   FORCE_FETCHCONTENT=ON           → always build Drogon from source
#   FETCHCONTENT_UPDATES_DISCONNECTED=ON → offline mode: skip network download
option(FORCE_FETCHCONTENT "Always download & build Drogon from source" OFF)
option(FETCHCONTENT_UPDATES_DISCONNECTED "Skip FetchContent downloads (offline / CI-cache)" OFF)
if(FETCHCONTENT_UPDATES_DISCONNECTED)
    set(FETCHCONTENT_UPDATES_DISCONNECTED ON CACHE BOOL "" FORCE)
endif()

set(DROGON_MIN_VERSION 1.9.0)

if(NOT FORCE_FETCHCONTENT)
    find_package(Drogon ${DROGON_MIN_VERSION} QUIET)
endif()

if(Drogon_FOUND)
    message(STATUS "Using system-installed Drogon ${Drogon_VERSION}")
else()
    if(FORCE_FETCHCONTENT)
        message(STATUS "FORCE_FETCHCONTENT is ON — downloading Drogon via FetchContent...")
    else()
        message(STATUS
            "Drogon >= ${DROGON_MIN_VERSION} not found in system "
            "— downloading via FetchContent..."
        )
    endif()

    include(FetchContent)

    # Disable Drogon sub-projects we don't need to speed up the build
    set(BUILD_CTL OFF CACHE BOOL "" FORCE)
    set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(BUILD_ORM OFF CACHE BOOL "" FORCE)
    set(BUILD_TESTING OFF CACHE BOOL "" FORCE)

    FetchContent_Declare(drogon
        GIT_REPOSITORY  https://github.com/drogonframework/drogon.git
        GIT_TAG         v1.9.11
        GIT_SHALLOW     TRUE
        GIT_SUBMODULES  "trantor"
        GIT_PROGRESS    TRUE
    )
    FetchContent_MakeAvailable(drogon)

    if(NOT TARGET drogon AND NOT TARGET Drogon::Drogon)
        message(FATAL_ERROR
            "Failed to build Drogon from source.\n"
            "Check the output above for errors, or try:\n"
            "  - Install Drogon system-wide and reconfigure\n"
            "  - Set FETCHCONTENT_UPDATES_DISCONNECTED=OFF to force a fresh download"
        )
    endif()

    message(STATUS "Drogon v1.9.11 built successfully from source.")
endif()

# ---------------------------------------------------------------------------
# Source files
# ---------------------------------------------------------------------------
set(SOURCES
    src/main.cpp
    src/ConfigManager.cpp
)

set(HEADERS
    src/IniParser.h
    src/Config.h
    src/ConfigManager.h
    src/PathUtils.h
    src/ProxyUtils.h
)

# ---------------------------------------------------------------------------
# Generate version header from template
# ---------------------------------------------------------------------------
configure_file(
    ${CMAKE_SOURCE_DIR}/src/Version.h.in
    ${CMAKE_BINARY_DIR}/generated/Version.h
    @ONLY
)

# ---------------------------------------------------------------------------
# Executable
# ---------------------------------------------------------------------------
add_executable(sws ${SOURCES} ${HEADERS})

# System-installed Drogon exports the target as Drogon::Drogon;
# FetchContent builds export it as the bare drogon target.
if(TARGET Drogon::Drogon)
    target_link_libraries(sws PUBLIC Drogon::Drogon)
    message(STATUS "Linking sws against Drogon::Drogon (system package)")
elseif(TARGET drogon)
    target_link_libraries(sws PUBLIC drogon)
    message(STATUS "Linking sws against drogon (FetchContent)")
else()
    message(FATAL_ERROR
        "Neither Drogon::Drogon nor drogon CMake target is available.\n"
        "This should not happen — please report this as a bug."
    )
endif()

target_include_directories(sws PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_BINARY_DIR}/generated
)

# ---------------------------------------------------------------------------
# Unit tests (do not depend on Drogon)
# ---------------------------------------------------------------------------
option(SWS_BUILD_TESTS "Build SWS unit tests" ON)
if(SWS_BUILD_TESTS)
    enable_testing()
    add_executable(sws_core_tests
        tests/test_core.cpp
        src/ConfigManager.cpp
        ${HEADERS}
    )
    target_include_directories(sws_core_tests PRIVATE
        ${CMAKE_SOURCE_DIR}/src
    )
    add_test(NAME sws_core_tests COMMAND sws_core_tests)
endif()

# ---------------------------------------------------------------------------
# Install rules
# ---------------------------------------------------------------------------
install(TARGETS sws RUNTIME DESTINATION bin)
install(FILES sws.ini DESTINATION etc/sws)
install(DIRECTORY sites/ DESTINATION etc/sws/sites)
