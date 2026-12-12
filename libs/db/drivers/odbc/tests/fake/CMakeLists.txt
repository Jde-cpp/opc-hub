cmake_minimum_required( VERSION ${MIN_REQ_CMAKE_VERSION} )
include( ${CMAKE_CURRENT_LIST_DIR}/../../../../../../build/functions.cmake )

set( targetName Jde.DB.Odbc.Fake.Tests )
project( ${targetName} VERSION ${JDE_VERSION} LANGUAGES CXX )
include( ${jdeRoot}/build/dependencies.cmake )

#The ODBC driver's sources, built on Linux against unixODBC's headers (unixodbc-dev) with FakeOdbc.cpp defining the API, so
#nothing links libodbc.  JDE_ODBC_INCLUDE_DIR can point at headers unpacked elsewhere, with unixodbc.h under its arch folder.
find_path( JDE_ODBC_INCLUDE_DIR sql.h )
find_path( JDE_ODBC_ARCH_INCLUDE_DIR unixodbc.h HINTS ${JDE_ODBC_INCLUDE_DIR} PATH_SUFFIXES ${CMAKE_LIBRARY_ARCHITECTURE} )
if( NOT JDE_ODBC_INCLUDE_DIR OR NOT JDE_ODBC_ARCH_INCLUDE_DIR )
	message( STATUS "${targetName} skipped:  no unixODBC headers (apt install unixodbc-dev, or set JDE_ODBC_INCLUDE_DIR)." )
	return()
endif()

find_package( GTest REQUIRED )
find_package( Threads REQUIRED )

set( driverDir ${CMAKE_CURRENT_LIST_DIR}/../../src )
file( GLOB driverSources CONFIGURE_DEPENDS ${driverDir}/*.cpp ${driverDir}/MsSql/*.cpp )
add_executable( ${targetName} FakeOdbc.cpp ${driverSources} )
compileOptions( ${targetName} )
target_compile_definitions( ${targetName} PRIVATE Jde_DB_Odbc_EXPORTS )
target_include_directories( ${targetName} SYSTEM PRIVATE ${JDE_ODBC_INCLUDE_DIR} ${JDE_ODBC_ARCH_INCLUDE_DIR} )
target_include_directories( ${targetName} PRIVATE ${driverDir} )
target_precompile_headers( ${targetName} PRIVATE ${driverDir}/pc.h )
target_link_libraries( ${targetName} GTest::gtest Threads::Threads Jde.DB Jde )

#No settings and no database, so not addJdeTest's args.
add_test( NAME ${targetName} COMMAND ${targetName} WORKING_DIRECTORY ${CMAKE_BINARY_DIR}/Testing )
set_tests_properties( ${targetName} PROPERTIES TIMEOUT ${JDE_TEST_TIMEOUT} )