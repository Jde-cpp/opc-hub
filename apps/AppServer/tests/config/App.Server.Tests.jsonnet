local args = import 'args.libsonnet';
local logsDir = args.logsDir;
{
	testing:{
		tests:: "*",
		recreateDB: std.parseJson( std.extVar("recreateDB") )
	},
	dbServers: {
		scriptPaths: [
			args.repoSourceDir + "/apps/AppServer/config/sql/"+args.sqlType,
			args.repoSourceDir + "/libs/access/config/sql/"+args.sqlType
		],
		dataPaths: [args.repoSourceDir + "/apps/AppServer/config", args.repoSourceDir + "/libs/access/config"],
		sync:: false,
		localhost:{
			driver: args.dbServers.localhost.driver,
			connectionString: args.dbServers.localhost.connectionString,
			username: args.dbServers.localhost.username,
			password: args.dbServers.localhost.password,
			schema: args.dbServers.localhost.schema,
			catalogs: args.dbServers.localhost.catalogs
		}
	},
	access:{
		guest: "webSessionGuest", //#483, WebGuestTests:  a user the suite creates and purges at its end, so a start finds the slug unresolved.
		trustedCertDirs: [ "$(ProgramData)/Jde-Cpp/$(PRODUCT_NAME)/ssl/certs" ] //this process's own web certificate, so a jwt it signs enrolls (WebGuestTests.ASignInReplacesTheGuest) - as the hub's suite trusts its own.
	},
	http:{
		//1972: unique to this suite - 1967 collides with a running Jde.AppServer, 2067 with the gateway suite, 1976 with the opcServer suite.
		app:{ port: 1972, ssl:{ certificate:{ subjectAltName: "DNS:localhost,IP:127.0.0.1", commonName: args.instanceName + ".appServer.tests.web" } } },//TLS clients match the SAN - without it host_name_verification rejects the generated cert.
		clientSettings:{
			googleAuthClientId: "app-server-tests-google-client-id"//served by GET /GoogleAuthClientId and ql setting(target:"googleAuthClientId").
		}
	},
	logging:{
		breakLevel: "Critical",
		spd:{
			tags: {
				default: "Information",
				test: "Trace",
				app: "Trace",
				ql: "Debug",
				settings: "Debug",
				scheduler: "Debug",
				sql: "Debug",
				threads: "Information",
				"http.client.write": "Trace",
				"http.client.read": "Trace",
				"http.server.write": "Debug",
				"http.server.read": "Debug",
				"socket.client.write": "Debug",
				"socket.client.read": "Debug",
				"socket.server.write": "Debug",
				"socket.server.read": "Debug"
			},
			sinks:{
				console:{},
				file:{ path: logsDir, md: false }
			}
		},
		memory:{
			tags:{ default: "Trace" }//the suite's capture (jde/tests/Capture.h) reads /logging/memory/tags alone:  a bare `default` is not read.
		},
		subscribe:{}//as App.Server.jsonnet:  without it there is no SubscribeLog, and a `logs` subscription is refused (LogSubscriptionTests).
	},
	workers:{
		executor: {threads: 2}
	}
}