#The libraries every app builds on, each after the ones it links.  The one list:  the root includes it, as do an app,
#libs/web and libs/web/tests configured alone, and a repo that builds on this one.  Their build folders go under jdeLibBuildDir, `libs`
#unless the includer sets it:  an app configured alone builds two folders down and sets `../../libs`.
if( NOT DEFINED jdeRoot )
	include( ${CMAKE_CURRENT_LIST_DIR}/functions.cmake )
endif()
#Asio picks its strand's layout by _WIN32_WINNT (BOOST_ASIO_HAS_STD_ATOMIC_WAIT from 0x0602), and a file that reaches its config
#before a Windows header gets asio's own 0x0601:  Jde.Web.Client's and Jde.App.Client's did while Jde.dll's had the SDK's 0x0A00,
#so the release emulator's ConnectAwait locked a strand of the one layout as the other and hung.  One value for every file.
#Not in the presets, which the Win2025 deps cache key hashes:  the third-party tree compiles no asio.
if( WIN32 )
	add_compile_definitions( _WIN32_WINNT=0x0A00 )
endif()
if( NOT TARGET Jde )
	if( NOT DEFINED jdeLibBuildDir )
		set( jdeLibBuildDir libs )
	endif()
	add_subdirectory( ${jdeRoot}/libs/fwk/src ${jdeLibBuildDir}/fwk/lib )
	add_subdirectory( ${jdeRoot}/libs/db/src ${jdeLibBuildDir}/db/lib )
	add_subdirectory( ${jdeRoot}/libs/db/drivers/mysql/src ${jdeLibBuildDir}/db/drivers/mysql/lib )
	if( WIN32 ) #odbc is windows-only; mysql builds everywhere.
		add_subdirectory( ${jdeRoot}/libs/db/drivers/odbc/src ${jdeLibBuildDir}/db/drivers/odbc/lib )
	endif()
	add_subdirectory( ${jdeRoot}/libs/db/drivers/sqlite/src ${jdeLibBuildDir}/db/drivers/sqlite/lib )
	add_subdirectory( ${jdeRoot}/libs/ql/src ${jdeLibBuildDir}/ql/lib )
	add_subdirectory( ${jdeRoot}/libs/access/src ${jdeLibBuildDir}/access/lib )
	add_subdirectory( ${jdeRoot}/libs/web/shared ${jdeLibBuildDir}/web/shared )
	add_subdirectory( ${jdeRoot}/libs/web/client ${jdeLibBuildDir}/web/client )
	add_subdirectory( ${jdeRoot}/libs/web/server ${jdeLibBuildDir}/web/server )
	add_subdirectory( ${jdeRoot}/libs/app/shared ${jdeLibBuildDir}/app/shared )
	add_subdirectory( ${jdeRoot}/libs/app/web ${jdeLibBuildDir}/app/web )
	add_subdirectory( ${jdeRoot}/libs/app/client ${jdeLibBuildDir}/app/client )
	add_subdirectory( ${jdeRoot}/libs/calendar/src ${jdeLibBuildDir}/calendar/lib ) #links Jde.App.Shared, so after it.
endif()