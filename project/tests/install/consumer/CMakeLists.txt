cmake_minimum_required(VERSION 3.18)
project(monitor LANGUAGES C)

find_package(IRONBark 2 CONFIG REQUIRED)

add_executable(monitor monitor.c)
target_link_libraries(monitor PRIVATE IRONBark::ironbark)
