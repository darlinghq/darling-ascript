# Copyright (C) 2026 Lubos Dolezel
# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.13)
project(applescript CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

# The language core: no OS dependencies beyond the C++ standard library.
add_library(ascore STATIC
	src/core/text.cpp
	src/core/lexer.cpp
	src/core/parser.cpp
	src/core/value.cpp
	src/core/interp.cpp
	src/core/ops.cpp
	src/core/dates.cpp
	src/core/builtins.cpp
	src/core/scpt.cpp
)
target_include_directories(ascore PUBLIC src)
target_compile_options(ascore PRIVATE -Wall -Wextra -Wno-unused-parameter)

# POSIX host and the osascript-like test driver.
add_executable(asrun src/host/posix_host.cpp src/asrun/main.cpp)
target_link_libraries(asrun ascore pthread)
target_compile_options(asrun PRIVATE -Wall -Wextra -Wno-unused-parameter)

# The OSA scripting component.  Inside Darling it is built against CoreServices with
# AS_DARLING defined; here its unit tests run against an in-memory Apple Event Manager.
add_library(asosa STATIC src/osa/aedesc.cpp src/osa/component.cpp src/osa/store.cpp)
target_link_libraries(asosa ascore)
target_compile_options(asosa PRIVATE -Wall -Wextra -Wno-unused-parameter)
add_executable(osa_test tests/osa_test.cpp tests/ae_memory.cpp src/host/posix_host.cpp)
target_link_libraries(osa_test asosa pthread)

enable_testing()
add_test(NAME osa COMMAND osa_test ${CMAKE_SOURCE_DIR}/corpus/scpt)
add_test(NAME corpus COMMAND python3 ${CMAKE_SOURCE_DIR}/tools/corpus.py run $<TARGET_FILE:asrun>)
add_test(NAME scpt-decompile COMMAND python3 ${CMAKE_SOURCE_DIR}/tools/corpus.py decompile $<TARGET_FILE:asrun>)
add_test(NAME scpt-run COMMAND python3 ${CMAKE_SOURCE_DIR}/tools/corpus.py run $<TARGET_FILE:asrun>)
set_tests_properties(scpt-run PROPERTIES ENVIRONMENT SCPT=1)
add_test(NAME scpt-state COMMAND python3 ${CMAKE_SOURCE_DIR}/tools/scpt-state-test.py $<TARGET_FILE:asrun>)
