//Connect-failure coverage for the odbc driver (install-issues #66): a DSN that does not exist fails where an
//unreachable server does, so no SQL Server is needed.  The SQL Server dialect is the base DB::Syntax, pinned in
//Jde.DB.Tests.  PoolTests (#733) need a server:  args/sqlServer names its DSN, and args/sqlite, the suite's own run, none.
local args = import 'args.libsonnet';
local logsDir = std.extVar("logsDir");
{
	testing:{
		tests:: "*",
		sqlServer: args.sqlServer
	},
	instanceName: "OdbcTests",
	logging:{
		spd:{
			tags: {
				default: "Information",
				app: "Trace",
				exception: "Trace",
				test: "Trace",
				settings: "Debug",
				sql: "Debug"
			},
			sinks:{
				console:{},
				file:{ path: logsDir, md: false }
			}
		}
	},
	workers:{
		executor: {threads: 2}
	}
}