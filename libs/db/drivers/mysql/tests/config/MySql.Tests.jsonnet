//Dialect coverage for the mysql driver, MySqlSyntax being header-only, and PoolTests (#733), which load the driver.  Most of
//those need a server:  args/mysql names it, and args/sqlite, the suite's own run, none.
local args = import 'args.libsonnet';
local logsDir = std.extVar("logsDir");
{
	testing:{
		tests:: "*",
		mysql: args.mysql
	},
	instanceName: "MySqlTests",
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