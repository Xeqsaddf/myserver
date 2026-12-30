# 最低 CMake 版本 3.16
cmake_minimum_required(VERSION 3.16)

# 项目名、版本、语言
project(myserver VERSION 1.0.0 LANGUAGES CXX)

# C++17 严格标准，生成 compile_commands.json
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# 编译警告和调试符号，仅 GNU/Clang
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(-Wall -Wextra -g)
endif()

# SQLite3 和线程库
find_package(SQLite3 REQUIRED)
find_package(Threads REQUIRED)

# 除 main.cpp 外的源文件，myserver 和测试共用
set(MYSERVER_SOURCES
    src/Logger.cpp
    src/HttpRequest.cpp
    src/HttpResponse.cpp
    src/Router.cpp
    src/Database.cpp
    src/HttpServer.cpp
)

# 可执行文件、头文件、链接依赖
add_executable(myserver src/main.cpp ${MYSERVER_SOURCES})
target_include_directories(myserver PRIVATE include)
target_link_libraries(myserver PRIVATE SQLite::SQLite3)
target_link_libraries(myserver PRIVATE Threads::Threads)

# 单元测试，未装 Google Test 时跳过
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

# 配置摘要
message(STATUS "Project version: ${PROJECT_NAME} ${PROJECT_VERSION}")
message(STATUS "SQLite3 version: ${SQLite3_VERSION}")
message(STATUS "C++ Standard:    C++${CMAKE_CXX_STANDARD}")
