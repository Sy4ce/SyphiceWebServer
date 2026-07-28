cmake_minimum_required(VERSION 3.16)
project(SyphiceWebServer VERSION 0.1.2 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ---------------------------------------------------------------------------
# Drogon framework dependency
# ---------------------------------------------------------------------------
# Try system-installed Drogon first; fall back to FetchContent auto-download.
find_package(Drogon QUIET)

if(NOT Drogon_FOUND)
    message(STATUS "Drogon not found in system — downloading via FetchContent...")
    include(FetchContent)

    # Disable Drogon sub-projects we don't need to speed up the build
    set(BUILD_CTL OFF CACHE BOOL "" FORCE)
    set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(BUILD_ORM OFF CACHE BOOL "" FORCE)
    set(BUILD_TESTING OFF CACHE BOOL "" FORCE)

    FetchContent_Declare(drogon
        GIT_REPOSITORY https://github.com/drogonframework/drogon.git
        GIT_TAG        v1.9.11
        GIT_SHALLOW    TRUE
    )
    FetchContent_MakeAvailable(drogon)
    message(STATUS "Drogon v1.9.11 downloaded and built successfully.")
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
else()
    target_link_libraries(sws PUBLIC drogon)
endif()

target_include_directories(sws PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_BINARY_DIR}/generated
)

# ---------------------------------------------------------------------------
# Install rules
# ---------------------------------------------------------------------------
install(TARGETS sws RUNTIME DESTINATION bin)
install(FILES sws.ini DESTINATION etc/sws)
install(DIRECTORY sites/ DESTINATION etc/sws/sites)
