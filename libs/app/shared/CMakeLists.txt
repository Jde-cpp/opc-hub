cmake_minimum_required( VERSION ${MIN_REQ_CMAKE_VERSION} )
include( ${CMAKE_CURRENT_LIST_DIR}/../../../build/functions.cmake )
project( Jde.App.Shared VERSION ${JDE_VERSION} LANGUAGES CXX )
include( ${jdeRoot}/build/dependencies.cmake )

set( targetName Jde.App.Shared )
add_library( ${targetName} )
compileOptions( ${targetName} )
#Jde.Web.Client also orders its protoc step first: the PCH below includes its Web.FromServer.pb.h.
target_link_libraries( ${targetName} Jde.QL Jde.Access Jde.Web.Client Boost::json fmt::fmt )

file(GLOB sources CONFIGURE_DEPENDS *.cpp proto/*.cpp log/*.cpp )
set( includeDir ${jdeRoot}/include/jde/app )
file(GLOB headers CONFIGURE_DEPENDS *.h log/*.h ${includeDir}/*.h ${includeDir}/log/*.h ${includeDir}/proto/*.h )
file(GLOB protos CONFIGURE_DEPENDS proto/*.proto )
target_sources( ${targetName} PRIVATE ${sources} ${headers} ${protos} )

if( WIN32 )
	find_package( OpenSSL REQUIRED )
	target_link_libraries( ${targetName} OpenSSL::SSL )
endif()
#absl and protobuf arrive through Jde (via Jde.QL), which links the shared protobuf PUBLIC.

#######################################################
target_precompile_headers(${targetName}
  PUBLIC
	<jde/web/client/proto/Web.FromServer.pb.h>
	<jde/fwk.h>
	PRIVATE
	pc.h
)

#Generated out-of-source, under the build tree's include root (see jdeGeneratedIncludeDir in build/functions.cmake): a
#.pb.h in the source tree is both a protoc output and a header other targets #include, so a consumer's dep-scan can hold
#it open while protoc rewrites it - fatal on windows ("Invalid argument"), latent on linux.  The output dir mirrors the
#include layout, so `<jde/app/proto/X.pb.h>` resolves through the exported root - no source-tree symlinks.
set( protoOutDir ${jdeGeneratedIncludeDir}/jde/app/proto )
file( MAKE_DIRECTORY ${protoOutDir} )
#Stale-output purge:  Common.proto moved to libs/fwk/src/proto, and a build dir configured before it still holds this
#dir's generated copy, which App.From*.pb.h's `#include "Common.pb.h"` finds first, in its own directory.  Remove after 2027-01-31.
file( REMOVE ${protoOutDir}/Common.pb.h ${protoOutDir}/Common.pb.cc )
protobuf_generate(
	TARGET ${targetName}
	IMPORT_DIRS proto ../../web/client/proto ${jdeRoot}/libs/fwk/src/io/records/proto ${jdeRoot}/libs/fwk/src/proto
	PROTOC_OUT_DIR ${protoOutDir}
)
suppressProtoWarnings( "${protos}" ${protoOutDir} )
#The root for `<jde/app/proto/X.pb.h>`; ${protoOutDir} because the hand-written proto/*.cpp and protoc's own siblings include
#by bare name ("Log.pb.h"); the web/client proto dir because the generated App.*.pb.h import Web.FromServer.proto and so
#include its header by bare name too.  Their "Common.pb.h" resolves through Jde's own PUBLIC jde/fwk/proto.  All PUBLIC:
#consumers include the generated headers, and the PCH above is PUBLIC.
target_include_directories( ${targetName} PUBLIC ${jdeGeneratedIncludeDir} ${protoOutDir} ${jdeGeneratedIncludeDir}/jde/web/client/proto )