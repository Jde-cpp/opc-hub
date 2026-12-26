cmake_minimum_required( VERSION ${MIN_REQ_CMAKE_VERSION} )
include( ${CMAKE_CURRENT_LIST_DIR}/../../../build/functions.cmake )
project( Jde.Web.Shared VERSION ${JDE_VERSION} LANGUAGES CXX )
include( ${jdeRoot}/build/dependencies.cmake )

if( WIN32 )
	set( ZLIB_ROOT ${CMAKE_INSTALL_PREFIX}/zlib )
endif()
find_package( ZLIB REQUIRED )

#What the client and the server library share, include/jde/web/*.h.  Its pc.h is private:  the historian links this for its gzip
#streams (jde/web/Gzip.h) and compiles no beast or asio.
set( targetName Jde.Web.Shared )
add_library( ${targetName} )
compileOptions( ${targetName} )
file( GLOB sources CONFIGURE_DEPENDS *.cpp )
file( GLOB headers CONFIGURE_DEPENDS *.h ${jdeRoot}/include/jde/web/*.h )
target_sources( ${targetName} PRIVATE ${sources} ${headers} )

target_link_libraries( ${targetName} PUBLIC Jde ZLIB::ZLIB Boost::json OpenSSL::SSL fmt::fmt )
target_precompile_headers( ${targetName} PRIVATE pc.h )