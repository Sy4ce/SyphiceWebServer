cmake_minimum_required(VERSION 3.16)
project(SyphiceWebServer VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Find Drogon framework
find_package(Drogon REQUIRED)

# Source files
set(SOURCES
    src/main.cpp
    src/ConfigManager.cpp
)

set(HEADERS
    src/IniParser.h
    src/Config.h
    src/ConfigManager.h
)

# Create executable
add_executable(sws ${SOURCES} ${HEADERS})

# Link Drogon and other dependencies
target_link_libraries(sws PUBLIC Drogon::Drogon)

# Include directories
target_include_directories(sws PRIVATE ${CMAKE_SOURCE_DIR}/src)

# Install rules
install(TARGETS sws RUNTIME DESTINATION bin)
install(FILES sws.ini DESTINATION etc/sws)
install(DIRECTORY sites/ DESTINATION etc/sws/sites)
