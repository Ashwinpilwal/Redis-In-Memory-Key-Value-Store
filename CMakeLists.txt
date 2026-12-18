cmake_minimum_required(VERSION 3.16)

project(MiniRedis)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(miniredis src/main.cpp)





# making THREAD available on this system, and make miniredis executable with threading library
find_package(Threads REQUIRED)
target_link_libraries(miniredis PRIVATE Threads::Threads)