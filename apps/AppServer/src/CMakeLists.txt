cmake_minimum_required( VERSION ${MIN_REQ_CMAKE_VERSION} )
include( ${CMAKE_CURRENT_LIST_DIR}/../../../build/functions.cmake )
project( Jde.App.ServerLib )

include( ${jdeRoot}/build/dependencies.cmake )

set( targetName Jde.App.ServerLib )
add_library( ${targetName} )
compileOptions( ${targetName} )
file(GLOB sources CONFIGURE_DEPENDS *.cpp */*.cpp )
get_filename_component( main_cpp ${CMAKE_CURRENT_SOURCE_DIR}/main.cpp ABSOLUTE )
list( REMOVE_ITEM sources ${main_cpp} )
file( GLOB headers CONFIGURE_DEPENDS *.h */*.h ${jdeRoot}/include/jde/app/server/*.h ${jdeRoot}/include/jde/app/server/ql/*.h )
target_sources( ${targetName} PRIVATE ${sources} ${headers} )

dbDriverDependencies( ${targetName} Jde.DB.Sqlite.AppServer ) #config/args/sqlite + the 'Debug - sqlite' launch config load these
linkConfigFile( "${jdeRoot}/libs/db/config/common-meta.libsonnet" "${jdeRoot}/apps/AppServer/config/common-meta.libsonnet" ) #here, not in an exe:  the AppServer's, the hub's, the OPC suites' and the superbuild all configure this dir.

target_link_libraries( ${targetName} Jde.Access Jde.Web.Server Jde.App.Shared Jde.CalendarLib ) #the calendar tables' validation (CalendarMAwait) on the QL's mutation ladder.

target_precompile_headers( ${targetName} PRIVATE
	<jde/fwk.h>
	<jde/fwk/io/protobuf.h>
	externals.h
	<jde/app/server/usings.h>
)