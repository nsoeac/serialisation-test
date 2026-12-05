cmake_minimum_required(VERSION 4.5.1 FATAL_ERROR)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
project("serialisation-test")
add_executable(${CMAKE_PROJECT_NAME} "src2/main.cpp")
target_compile_options(${CMAKE_PROJECT_NAME} PRIVATE /utf-8 /W4 /std:c++20) # For Android compatibilty.
target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE SERIALISATION_TEST_STANDALONE)