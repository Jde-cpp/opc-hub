cmake_minimum_required( VERSION ${MIN_REQ_CMAKE_VERSION} )
include( ${CMAKE_CURRENT_LIST_DIR}/../../../build/functions.cmake )
project( Jde.Web.Server VERSION ${JDE_VERSION} LANGUAGES CXX )
include( ${jdeRoot}/build/dependencies.cmake )

set( targetName Jde.Web.Server )
add_library( ${targetName} )
compileOptions( ${targetName} )

file( GLOB sources CONFIGURE_DEPENDS *.cpp )
file( GLOB headers CONFIGURE_DEPENDS   *.h ${jdeRoot}/include/jde/web/server/*.h )
target_sources( ${targetName} PRIVATE ${sources} ${headers} )

target_link_libraries( ${targetName} protobuf::libprotobuf ) #the imported target on every platform:  the one shared protobuf, which Jde links too.
target_link_libraries( ${targetName} Jde.QL Jde.Web.Shared Jde.Web.Client ) #the client:  its Web.FromServer.proto, and a server's certificate is an anchor for this process's clients (Internal::Start).  Not Jde.Access or Jde.App.*, which build on this (IRequestHandler.h, ISessionAuthority.h).

target_precompile_headers( ${targetName}
  PRIVATE
	"pc.h"
)