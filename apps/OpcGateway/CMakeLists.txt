cmake_minimum_required( VERSION ${MIN_REQ_CMAKE_VERSION} )

include( ${CMAKE_CURRENT_LIST_DIR}/../../build/functions.cmake )
project( Jde.Opc.Gateway VERSION ${JDE_VERSION} LANGUAGES CXX )
include( ${jdeRoot}/build/dependencies.cmake )
find_package( open62541 REQUIRED )

if( NOT jde_Superbuild )
	set( libDir ${jdeRoot}/libs )
	set( jdeLibBuildDir ../../libs )
	include( ${jdeRoot}/build/jdeCore.cmake )
	add_subdirectory( config/sql/sqlite )
	add_subdirectory( ${libDir}/opc/shared/src ../../libs/opc/shared/lib )
	add_subdirectory( ${libDir}/opc/openProtocol/src ../../libs/opc/openProtocol/lib ) #Jde.Opc.GatewayLib links it;  it links Jde alone.
	add_subdirectory( ${libDir}/historian/src ../../libs/historian/lib ) #Jde.Opc.GatewayLib links it.
	add_subdirectory( ${libDir}/oee/src ../../libs/oee/lib ) #Jde.Opc.GatewayLib links it;  it links the historian and the calendar, so after both.
	add_subdirectory( ${libDir}/flows/src ../../libs/flows/lib ) #Jde.Opc.GatewayLib links it;  it links the historian.
	if( NOT TARGET Jde.Opc.UAServer ) #Jde.Opc.GatewayLib links it;  a tests block adds it too.
		add_subdirectory( ${libDir}/opc/server/src ../../libs/opc/server/lib )
	endif()
	add_subdirectory( src lib )

	if( jde_TESTS )
		enable_testing()
		add_subdirectory( tests )
	endif()
endif()
findZlibAndJsonnet() #after the libs:  Jde's configure sets the JSONNET_DIR it reads.

set( targetName Jde.Opc.Gateway )

add_executable( ${targetName} )
compileOptions( ${targetName} )
set( sources src/main.cpp )
if( WIN32 )
	list( APPEND sources src/OpcGateway.rc )
	jdeVersionResource( ${targetName} ) #the .rc's version values from JDE_VERSION (build/functions.cmake)
endif()
target_sources( ${targetName} PRIVATE ${sources} )

target_link_libraries( ${targetName} Jde.Opc.GatewayLib )
linkAppRuntime( ${targetName} )

#Single TU (src/main.cpp), but the PUBLIC pc.h of Jde.Web.Client et al. propagates a ~116MB PCH into
#this target - a PCH that costs more to build than the one file it serves.  Jde.App.Server inherits the
#same header set (identical modulo include order) with identical defines and flags, so reuse its PCH
#rather than building a second copy.  Guarded: a standalone (non-superbuild) configure of this app
#does not define Jde.App.Server, and then the target keeps its own PCH.
if( TARGET Jde.App.Server )
	target_precompile_headers( ${targetName} REUSE_FROM Jde.App.Server )
endif()

if( WIN32 )
	set( appOutDir "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/${targetName}" )
	set_target_properties( ${targetName} PROPERTIES
		VS_DEBUGGER_COMMAND_ARGUMENTS "-c -tests -settings=${CMAKE_CURRENT_SOURCE_DIR}/config/Opc.Gateway.jsonnet"
		RUNTIME_OUTPUT_DIRECTORY "${appOutDir}"
		PDB_OUTPUT_DIRECTORY "${appOutDir}"
	)
endif()