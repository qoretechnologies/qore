cmake_minimum_required(VERSION 3.16)
project(minuteoverlap VERSION 1.0 LANGUAGES CXX)

find_package(Qore CONFIG REQUIRED)
qore_wrap_qpp_value(generated overlap.qpp)
add_library(minuteoverlap MODULE module.cpp ${generated})
target_compile_features(minuteoverlap PRIVATE cxx_std_20)
target_include_directories(minuteoverlap PRIVATE ${QORE_INCLUDE_DIRS})
qore_external_binary_module(minuteoverlap ${PROJECT_VERSION})
