// Jde.Opc.Hub - the AppServer and the OpcGateway in one process.  Composed from the two production configs so the
// role-specific blocks (gateway.*, the tag levels, the db mounts) keep tracking them; every top-level key is picked
// explicitly rather than `app + gw`, because jsonnet `+` replaces whole sub-objects (gw.access would drop the AppServer's
// trustedCertDirs, gw.logging its subscribe block).  Both imports resolve `args.libsonnet` through this file's
// -include dir (config/args/<dialect>), which mounts access + app + gateway together.
//
// One listener (/http, 1967) for both roles: the AppServer's REST and app-protocol socket at `/` (login, access, logs, the
// registry the OpcServer and the PLC emulator connect to) and the gateway's at `/opc` (the browser's OPC socket) - see
// src/WebServer.cpp.  One /graphql over access + app + gateway.  Launch: -settings=<this file> -include=args/mysql (or
// args/sqlite -arg path=…).  The soak harness's Opc.Hub.Soak.jsonnet overlay imports it with sync=true (soak.sh --hub).
local args = import 'args.libsonnet';
local logsDir = args.logsDir;
function( sync=false )
	local app = (import '../../AppServer/config/App.Server.jsonnet')( sync );
	local gw = (import '../../OpcGateway/config/Opc.Gateway.jsonnet')( sync );
	//the web certificate's names beyond localhost, this machine ($(HostName), the settings expander's built-in) and the loopback
	//ip:  args.hostNames (args/install) adds the others a browser or a split OpcServer reaches the hub by, as DNS entries.
	local hostNames = if std.objectHas(args, 'hostNames') then std.join('', [',DNS:' + n for n in args.hostNames]) else '';
{
	instanceName: args.instanceName, //"OpcHub.<buildTarget>": the process's one connections{} row, the /opcGateways instanceName, and the cert CN root.
	gateway: gw.gateway, //pingInterval/ttl/search/issuedCerts/verifyServerCertificate/trustedCertDirs - the issued OPC client certs, and ssl/servers for third-party OPC servers' certificates, land under $(ProgramData)/Jde-Cpp/OpcHub via ProductName.
	//The AppServer role's enrollment anchors (Access::Server::Trust): the OpcServer and the PLC emulator log in with their
	//client certs, and a certificate under one of these directories may create a user.  That is all this list is - the OPC
	//servers the gateway role trusts are gateway.trustedCertDirs, a list of its own since 2026-09-18, so trusting a
	//third-party server copies nothing in here (reviews/security-matrix.md #3).  No OpcGateway entry: no separate gateway
	//process logs in to this one.  The dev default names the emulator's dir; args.access (args/install) names only what is
	//installed - a dir that is never created is a warning in every log (reviews/install-issues.md, "Noise in a production log").
	access:{
		guest:: null, //as App.Server.jsonnet:  the slug of the user a session nobody signed in to acts as;  the demo's overlay sets it (docs/demo/plan.md Phase 8).
		trustedCertDirs: if std.objectHas(args, 'access') then args.access.trustedCertDirs else [ args.certsDir("OpcServer"), args.certsDir("PlcEmulator") ]
	},
	dbServers: app.dbServers, //args-driven: the hub args mount access + app + gateway and list all three script dirs.
	calendars:: { retryWait: "PT30S" }, //Calendars.cpp:  how soon a subscribe or read of the shift calendars that failed is tried again.
	logging:{
		breakLevel: "Error", // Debugging variable
		stack:: gw.logging.stack,
		//args.logFile (args/install: keep the previous starts' logs beside the file) merges into the file sink, and args.logConsole
		//(args/install: no source locations) into the console's; the dev args set neither.
		spd: app.logging.spd + { tags: app.logging.spd.tags + gw.logging.spd.tags, sinks: app.logging.spd.sinks + {
			file: app.logging.spd.sinks.file + (if std.objectHas(args, 'logFile') then args.logFile else {}),
			console: app.logging.spd.sinks.console + (if std.objectHas(args, 'logConsole') then args.logConsole else {}),
		} },
		subscribe: {}, //the AppServer's SubscribeLog - the Logs tab's live feed.
		proto: gw.logging.proto + { path: logsDir + "/opc-hub" }, //one binary archive for the process; the `logs` query reads it.
	},
	ql:{
		introspection: [ "../../OpcGateway/config/" + p for p in gw.ql.introspection ] //Settings::Directory()-relative (gatewayStartup.cpp) - the gateway's extension types.
	},
	//no `web.client.ssl.caFile`: the gateway anchors the AppServer's cert for its login - there is none here.
	http:{
		address: if std.objectHas(args, 'listenAddress') then args.listenAddress else null, //null: every interface; args/install-user binds loopback - a current-user install raises no firewall prompt (install-issues #16).
		host: "localhost", //advertised through /opcGateways.  A loopback name here reaches the hub only from its own machine, so the page rewrites it to the host it was served from (web: resolveInstanceHost) - which is also what allowOrigin 'sameHost' needs.  Set a real name only for a split deployment the page must reach elsewhere.
		port: 1967, //the AppServer's port: web/opc/site/environments/environment*.ts (applicationServer) stays as it is.
		//the Angular site, served at / by this listener (Web::Server::StaticSite - install-issues #3): the installers' <program dir>/web,
		//named by args/install; none in dev, where ng serve has it.
		site: if std.objectHas(args, 'siteDir') then args.siteDir else null,
		timeout: app.http.timeout,
		socketTimeout:: app.http.socketTimeout,
		trustedProxies:: app.http.trustedProxies, //a front before this listener, whose X-Forwarded-For names the caller - App.Server.jsonnet.
		maxLogLength: app.http.maxLogLength,
		bodyLimit: app.http.bodyLimit,
		ioTimeout:: app.http.ioTimeout,
		accessControl: app.http.accessControl,
		//the Web UI's Google login: an args file may name the site's own OAuth client id (args/install does - setup/README.md "First login"); otherwise the AppServer's.
		clientSettings: app.http.clientSettings + ( if std.objectHas(args, 'googleAuthClientId') then { googleAuthClientId: args.googleAuthClientId } else {} ),
		ssl:{
			//args/install may supply the operator's own pair in place of the product's self-signed one:  certificate:{ managed:false,
			//path:… }, privateKey:{ path:…, passcode:… } - used as found, never issued or replaced (setup/README.md "Notes").
			certificate:{
				//DNS/IP: what TLS clients (the OpcServer's login) match - localhost, this machine's own name (DNS:$(HostName), so
				//https://<machine>:1967 passes the name check from another browser once the certificate is trusted there) and the
				//loopback ip, plus args.hostNames.  A change re-issues on the same key at the next start (Crypto::ReissueReason).
				//URI: the gateway role authenticates to OPC servers with this cert too (UAClient certificate authentication signs
				//with the app client's SslSettings), and open62541 wants the application uri in the SAN - as the gateway's own web
				//cert carries it.
				subjectAltName: "URI:urn:$(HostName):Jde-Cpp:$(PRODUCT_NAME),DNS:localhost,DNS:$(HostName),IP:127.0.0.1" + hostNames, //the URI: the gateway role's own applicationUri, the one gw.gateway.issuedCerts carries - not an OPC server's (security-matrix #8).
				country: "US",
				commonName: "OpcHub" //-> $(ProgramData)/Jde-Cpp/OpcHub/ssl/certs/OpcHub.pem: what the OpcServer/PlcEmulator hub overlays anchor (web.client.ssl.caFile).
			} + (if std.objectHas(args, 'certificate') then args.certificate else {}),
			privateKey:{ passcode: "$(JDE_PASSCODE)" } + (if std.objectHas(args, 'privateKey') then args.privateKey else {})
		}
	},
	workers:{
		blocking:: { threads: 2 },//the gateway's connect pool (apps/OpcGateway/src/async/BlockingPool.h) - the build and the connect, never on the executor.
		discovery:: { threads: 2 },//the gateway's discovery pool (apps/OpcGateway/src/async/BlockingPool.h DiscoveryPool) - the discover mutation, never on the connect pool.
		flowReads:: { threads: 2 },//the gateway's trace reads' pool (apps/OpcGateway/src/async/BlockingPool.h FlowReadPool) - flowTrace, flowMessage and flowCounts, never on the executor.
		drive:{ threads: 2 },
		executor:{ threads: 4 }
	}
}