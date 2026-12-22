# Copyright (C) 2026 Lubos Dolezel
# SPDX-License-Identifier: GPL-3.0-or-later
#
# AppleScript.component for Darling: the language core and the OSA component of
# this repository, built against Darling's CoreServices, with the Component
# Manager entry point and host services of this directory. Darling adds this
# directory from its Carbon frameworks; it is not part of the standalone build.

project(AppleScriptComponent CXX)
include(darling_bundle)

set(AS_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/..")
set(AS_COMPONENT_DIR libexec/darling/System/Library/Components/AppleScript.component/Contents)

add_darling_bundle(AppleScriptComponent ""
	${AS_SOURCE_DIR}/src/core/text.cpp
	${AS_SOURCE_DIR}/src/core/lexer.cpp
	${AS_SOURCE_DIR}/src/core/parser.cpp
	${AS_SOURCE_DIR}/src/core/value.cpp
	${AS_SOURCE_DIR}/src/core/interp.cpp
	${AS_SOURCE_DIR}/src/core/ops.cpp
	${AS_SOURCE_DIR}/src/core/dates.cpp
	${AS_SOURCE_DIR}/src/core/builtins.cpp
	${AS_SOURCE_DIR}/src/core/scpt.cpp
	${AS_SOURCE_DIR}/src/osa/aedesc.cpp
	${AS_SOURCE_DIR}/src/osa/component.cpp
	${AS_SOURCE_DIR}/src/osa/store.cpp
	${AS_SOURCE_DIR}/src/host/posix_host.cpp
	darling_host.cpp
	dialogs.mm
	entry.cpp
)
target_include_directories(AppleScriptComponent PRIVATE
	${AS_SOURCE_DIR}/src
	# the request codes shared with OpenScripting
	${CMAKE_SOURCE_DIR}/src/frameworks/Carbon/OpenScripting/private-include
)
target_compile_definitions(AppleScriptComponent PRIVATE AS_DARLING)
target_compile_options(AppleScriptComponent PRIVATE -std=c++17 -fexceptions -frtti -fvisibility=hidden)
set_source_files_properties(dialogs.mm PROPERTIES LANGUAGE CXX COMPILE_FLAGS "-fblocks -fobjc-exceptions")
target_link_libraries(AppleScriptComponent cxx system objc CoreFoundation CoreServices)
set_target_properties(AppleScriptComponent PROPERTIES OUTPUT_NAME "AppleScript" PREFIX "" SUFFIX "")

# The 'thng' resource that registers the component (component_rsrc.py)
find_package(Python3 COMPONENTS Interpreter REQUIRED)
set(AS_RSRC "${CMAKE_CURRENT_BINARY_DIR}/AppleScript.rsrc")
add_custom_command(OUTPUT "${AS_RSRC}"
	COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_CURRENT_SOURCE_DIR}/component_rsrc.py" "${AS_RSRC}"
	DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/component_rsrc.py"
	COMMENT "Writing AppleScript.rsrc")
add_custom_target(AppleScriptComponentResources ALL DEPENDS "${AS_RSRC}")
add_dependencies(AppleScriptComponent AppleScriptComponentResources)

install(TARGETS AppleScriptComponent DESTINATION ${AS_COMPONENT_DIR}/MacOS)
install(FILES Info.plist DESTINATION ${AS_COMPONENT_DIR})
install(FILES "${AS_RSRC}" DESTINATION ${AS_COMPONENT_DIR}/Resources)
