cmake_minimum_required( VERSION ${MIN_REQ_CMAKE_VERSION} )
enable_testing()
include( ${CMAKE_CURRENT_LIST_DIR}/../../build/functions.cmake )

project( Jde.Web VERSION ${JDE_VERSION} LANGUAGES CXX )

set( jdeLibBuildDir .. )
include( ${jdeRoot}/build/jdeCore.cmake )
if( jde_TESTS OR CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR )
	add_subdirectory( tests tests )
endif()