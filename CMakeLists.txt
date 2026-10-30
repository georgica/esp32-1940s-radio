# ESP-IDF Project for 40s Radio
cmake_minimum_required(VERSION 3.16)

if(NOT DEFINED PROJECT_VER)
    set(PROJECT_VER "1.5.4")
endif()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(40s_radio)

