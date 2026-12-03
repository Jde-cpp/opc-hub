cmake_minimum_required( VERSION ${MIN_REQ_CMAKE_VERSION} )

include( ${CMAKE_CURRENT_LIST_DIR}/../../build/functions.cmake )
project( Jde.App.Server VERSION ${JDE_VERSION} LANGUAGES CXX )
enable_testing()

if( NOT jde_Superbuild )
	set( jdeLibBuildDir ../../libs )
	include( ${jdeRoot}/build/jdeCore.cmake )
	add_subdirectory( config/sql/sqlite )
	add_subdirectory( src lib )
	if( jde_TESTS )
		add_subdirectory( tests )
	endif()
endif()

findZlibAndJsonnet()

include( ${jdeRoot}/build/dependencies.cmake )
set( targetName Jde.App.Server )

add_executable( ${targetName} )
compileOptions( ${targetName} )
set( sources src/main.cpp )
if( WIN32 )
	list( APPEND sources src/AppServer.rc )
endif()
target_sources( ${targetName} PRIVATE ${sources} )

if( NOT WIN32 )
	target_link_libraries( ${targetName} OpenSSL::SSL )
endif()
target_link_libraries( ${targetName} Jde.App.ServerLib )
linkAppRuntime( ${targetName} )

if( WIN32 )
	set( appOutDir "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/${targetName}" )
	set_target_properties( ${targetName} PROPERTIES
		VS_DEBUGGER_COMMAND_ARGUMENTS "-c -tests -settings=${CMAKE_CURRENT_SOURCE_DIR}/config/App.Server.jsonnet"
		RUNTIME_OUTPUT_DIRECTORY "${appOutDir}"
		PDB_OUTPUT_DIRECTORY "${appOutDir}"
	)
endif()