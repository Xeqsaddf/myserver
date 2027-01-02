# minimum CMake version 3.16
cmake_minimum_required(VERSION 3.16)

# project name, version, language
project(myserver VERSION 1.0.0 LANGUAGES CXX)

# strict C++17, generate compile_commands.json
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# compiler warnings and debug symbols, GNU/Clang only
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(-Wall -Wextra -g)
endif()

# SQLite3 and threads
find_package(SQLite3 REQUIRED)
find_package(Threads REQUIRED)

# sources except main.cpp, shared by myserver and tests
set(MYSERVER_SOURCES
    src/Logger.cpp
    src/HttpRequest.cpp
    src/HttpResponse.cpp
    src/Router.cpp
    src/Database.cpp
    src/HttpServer.cpp
)

# executable, include directories, link libraries
add_executable(myserver src/main.cpp ${MYSERVER_SOURCES})
target_include_directories(myserver PRIVATE include)
target_link_libraries(myserver PRIVATE SQLite::SQLite3)
target_link_libraries(myserver PRIVATE Threads::Threads)

# unit tests, skipped when Google Test is not installed
find_package(GTest)
if(GTest_FOUND)
    enable_testing()

    add_executable(unit_tests test/test_main.cpp ${MYSERVER_SOURCES})
    target_include_directories(unit_tests PRIVATE include)
    target_link_libraries(unit_tests PRIVATE GTest::gtest_main SQLite::SQLite3 Threads::Threads)

    add_test(NAME unit_tests COMMAND unit_tests)
else()
    message(STATUS "Google Test not found, tests skipped. Install: sudo apt install libgtest-dev")
endif()

# configuration summary
message(STATUS "Project version: ${PROJECT_NAME} ${PROJECT_VERSION}")
message(STATUS "SQLite3 version: ${SQLite3_VERSION}")
message(STATUS "C++ Standard:    C++${CMAKE_CXX_STANDARD}")
