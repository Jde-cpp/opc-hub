// The AppServer's settings.  Loaded three ways: by the standalone Jde.App.Server (`-settings=<this file>
// -include=args/<dialect>`), by Opc.Hub.jsonnet, which imports it as a function and picks the keys the hub keeps, and
// by the soak harness's App.Server.Soak.jsonnet overlay.  `sync` is the `-sync` flag (schema sync on start);
// `args.libsonnet` is whichever config/args/<dialect> the `-include` names - there is no default.  An installed product
// reaches this file through the hub's config, whose args/install supplies the paths.  The keys someone would touch:
// /http address, port and accessControl (the site's origin), /http/clientSettings/googleAuthClientId (the OAuth client
// the login page serves), /access/trustedCertDirs (who may enroll by certificate), /workers (thread counts) and
// /logging.
local args = import 'args.libsonnet';
local logsDir = args.logsDir;
function( sync=false )
{
	http:{
		address: null,
		port: 1967,
		timeout: "P1D",
		socketTimeout:: "P1D",
		//the addresses of the fronts before this listener, an nginx on the same machine being "127.0.0.1":  a request or a socket from
		//one is its caller's, the last address of its X-Forwarded-For, the one the front appended, or past it where that is a listed
		//front too, so a session is tied to the visitor and the sessions pages and the log show the visitor, not the front.
		//Addresses only, no names or ranges, an entry that is none a Warning at start.  A peer not listed is the caller, whatever the
		//header says.  An overlay over this hidden key shows it only with `:::`.
		trustedProxies:: [],
		maxLogLength: 255,
		bodyLimit: 10000,
		ioTimeout:: "PT30S",//how long a peer may take over its TLS handshake, to send a request, and to take the next part of its response.  What answers the request may take longer.
		accessControl:{
			allowOrigin: "sameHost",
			allowMethods: "GET, POST, OPTIONS",
			allowHeaders:: "Content-Type, Authorization, Content-Encoding"
		},
		clientSettings:{
			googleAuthClientId:"445012155442-1v8ntaa22konm0boge6hj5mfs15o9lvd.apps.googleusercontent.com"
		},
		ssl:{
			certificate:{
				path:: "$(ProgramData)/Jde-Cpp/$(PRODUCT_NAME)/ssl/certs/AppServer.pem",
				subjectAltName: "DNS:localhost,IP:127.0.0.1",
				company:: "Jde-Cpp",
				country: "US",
				commonName: "AppServer"
			},
			privateKey:{
				path:: "$(ProgramData)/Jde-Cpp/$(PRODUCT_NAME)/ssl/private/AppServer.pem",
				passcode: "$(JDE_PASSCODE)"
			},
			publicKey:{
				path:: "$(ProgramData)/Jde-Cpp/$(PRODUCT_NAME)/ssl/public/AppServer.pem"
			},
			dh:: "$(ProgramData)/Jde-Cpp/$(PRODUCT_NAME)/ssl/dh.pem",
		},
	},
	access:{
		//a user's slug:  a session nobody signed in to acts as that user - a public site's visitor (docs/demo/spec.md *Guests*).  Resolved
		//once the access load has run and followed as the user is created, restored, deleted or purged;  a slug naming no live user is a
		//start-up warning and anonymous sessions until one appears.  null:  every session with no sign-in is anonymous.
		guest:: null,
		//operator drop-dir for enrollment trust anchors: a client cert (.pem, .crt, .der or .cer - either encoding parses)
		//copied here authorizes its key-login enrollment. Rescanned on failed verification - no restart needed.
		//Production products only.  Every cert under these dirs can enroll a user whose identity is the cert's CN, so a
		//test/dev product dir here would let anything that writes one provision an account in the production access db;
		//the test binaries anchor their own dirs in their own configs (Opc.Server.Tests.jsonnet, Opc.Tests.jsonnet).
		trustedCertDirs: [
			"$(ProgramData)/Jde-Cpp/OpcServer/ssl/certs",
			"$(ProgramData)/Jde-Cpp/OpcGateway/ssl/certs",
			"$(ProgramData)/Jde-Cpp/PlcEmulator/ssl/certs" //the PLC emulator (apps/OpcServer/emulator) logs in for a session that becomes its OPC UA issued token; like the gateway, a first-class app, not a test binary.
		]
	},
	dbServers:{
		dataPaths: args.dbServers.dataPaths,
		scriptPaths: args.dbServers.scriptPaths,
		sync: sync,
		localhost:{
			driver: args.dbServers.localhost.driver,
			connectionString: args.dbServers.localhost.connectionString,
			username: args.dbServers.localhost.username,
			password: args.dbServers.localhost.password,
			schema: args.dbServers.localhost.schema,
			catalogs: args.dbServers.localhost.catalogs
		} + { [k]: args.dbServers.localhost[k] for k in ["host", "port", "ssl", "maxSessions", "sessionWait", "sessionIdle"] if std.objectHas(args.dbServers.localhost, k) } //MySQL's server address and TLS mode (args/install-mysql), either server's session limit (args/*mysql, args/*sqlServer) and MySQL's idle close (args/*mysql); absent, the driver's localhost:3306 and ssl "enable", 32 sessions, a minute's wait and five minutes idle
	},
	logging:{
		spd:{
			flushOn: "Information",
			tags:{
				default:: "Information",
				sql:: "Information",
				exception:: "Information",
				parsing:: "Information",
				test:: "Information",
				sessions:: "Information",
				"http.client.write":: "Information",
				"http.client.read":: "Information",
				"http.server.write":: "Information",
				"http.server.read":: "Information",
				"socket.client.write":: "Information",
				"socket.client.read":: "Information",
				"socket.server.write":: "Information",
				"socket.server.read":: "Information",
				"socket.client.read.subscription":: "Information",
				"socket.client.write.subscription":: "Information",
				ql:: "Information",
				settings:: "Information"
			},
			sinks:{
				console:{},
				file:{ path: logsDir, md: false }
			}
		},
		subscribe:{},
		proto:{//without this ProtoLog::Init is a no-op, there is no binary archive, and the `logs` query 500s on GetLogger<ProtoLog> - which is what the web ui's Logs tab reads.
			path: logsDir + "/app-server",
			//no timeZone:  the archive's day directories (<path>/<yyyy>/<m>/<d>) follow the machine's zone, ProtoLog's default - a developer's "America/New_York" here shipped to every install (reviews/m4-closing.md #14).  An IANA name pins them.
			delay: "PT1M",
			retention:: "P1Y",//the archive's days older than this are removed, `delay` after start and at each midnight of its zone:  whole years, months, weeks and days, as P1Y6M or P90D;  null keeps every day.
			trim:: { P1M: { default: "Information", exception: "Debug" } },//a day older than an age here, written as retention's, keeps only what a logger at its `tags` levels would have written, and one past several only what they all keep.  With no default, a tag it doesn't name is kept whole.  null trims no day.
			zip:: null,//a day older than this age, written as retention's, is gzipped to archive.binpb.gz, which the Logs page reads as it did:  "P7D" say.  null zips no day, and leaves one that already is.
			readLimit:: 10000,//the most entries one `logs` query answers, a page, oldest first where it names no order;  a query's own `limit` can only lower it, and 0 is no limit.  Keep it at 1500 or more, the Logs page's largest read, since the page takes a short answer for the log's end.
			file:: { default: "Warning", exception: "Trace" },//which entries keep their file and line in the log files, a logger's `tags` shape:  warnings, errors and exceptions.
			"function":: { default: "None", exception: "Trace" },//...and their function:  exceptions.
			tags: {
				default:: "Information",
				exception: "Debug",
				externalLogger: "None"
			}
		},
		breakLevel: "Error"
	},
	workers:{
		drive:{threads: 1},
		executor: {threads: 2},
	}
}