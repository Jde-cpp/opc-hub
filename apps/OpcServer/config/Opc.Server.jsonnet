// The OpcServer's settings, the base every overlay here imports as a function: Opc.Server.Hub.jsonnet (against a hub),
// Opc.Server.Install.jsonnet (the installed service), Opc.Server.Emulator.jsonnet and Opc.Server.Emulator.Hub.jsonnet
// (plus the PubSub reader), and the soak harness's Opc.Server.Soak.jsonnet.  Loaded directly only by the standalone
// Jde.Opc.Server against a split AppServer (`-settings=<this file> -include=args/<dialect>`).  `sync` is the `-sync`
// flag (schema sync on start); `args.libsonnet` is whichever config/args/<dialect> the `-include` names - there is no
// default.  The keys someone would touch: /opcServer (port, address, configFiles - the nodesets that are the address
// space - slug, description, ssl), /opc (tokenTypes, the opt-in users list, userTokenPolicyUri),
// /access/trustedCertDirs (the UA trust list - see the note at that key), /http (the 1970 listener, whose certificate
// is the hub login), /web/client/ssl/caFile (that login's TLS anchor, what the Hub overlay swaps), /workers and
// /logging.
local args = import 'args.libsonnet';
local logsDir = args.logsDir;
local hostNames = if std.objectHas(args, 'hostNames') then std.join('', [',DNS:' + n for n in args.hostNames]) else '';
function( sync=false )
{
	instanceName: args.instanceName,
	dbServers:{
		dataPaths: args.dbServers.dataPaths,
		scriptPaths: args.dbServers.scriptPaths,
		sync: sync,
		localhost: args.dbServers.localhost
	},
	logging:{
		stack:: { default: "Warning" },//open62541's lines (LogStack):  which walk the stack for their file, line and function.
		spd:{
			flushOn: "Information",
			tags: {
				default:: "Information",
				test:: "Information",
				app:: "Information",
				io: "Warning",
				ql:: "Information",
				settings:: "Information",
				"http.client.read":: "Information",
				"http.client.write":: "Information",
				"socket.client.read":: "Information",
				"socket.client.write":: "Information",
				sql:: "Information",
				threads:: "Information",
				"opc.access":: "Information",
				uaEvent:: "Information",
				uaNet:: "Information",
				uaSession:: "Information",
				uaServer:: "Information",
				uaUser:: "Information",
				uaSecurity:: "Information",
				uaClient:: "Information",
				uaSecure:: "Information"
			},
			sinks:{
				console:{},
				file:{ path: logsDir, md: false }
			}
		},
		proto:{//without this ProtoLog::Init is a no-op, there is no binary archive, and the `logs` query 500s on GetLogger<ProtoLog> - which is what the web ui's Logs tab reads.
			path: logsDir + "/opc-server",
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
		}
	},
	//the AppServer this process logs in to, `host` and `port` at localhost and 1967 when absent.  isSsl:  its socket over TLS, held to
	//web.client.ssl.caFile as the login always is;  false is ws://, in clear, for an AppServer on this machine.  An overlay over
	//this hidden key shows it only with `:::`.
	server:{ isSsl:: false },
	web:{
		client:{ ssl:{ caFile: args.certsDir("AppServer")+"/AppServer.pem" } }//the AppServer is its own root - without an anchor the client rejects localhost:1967's self-signed cert.  The stem is App.Server.jsonnet's visible commonName; if that or its `path::` un-hides, this anchor must follow.
	},
	http:{
		host: "localhost",//advertised to the AppServer registry - the frontend fetches this host, and allowOrigin 'sameHost' requires it to match the page's host (localhost:4200).
		port: 1970,
		trustedProxies:: [], //the addresses of the fronts before this listener, whose X-Forwarded-For names the caller - App.Server.jsonnet.
		ioTimeout:: "PT30S", //how long a peer may take over each step of a request - App.Server.jsonnet.
		ssl:{
			certificate:{
				commonName: args.instanceName + ".web"
			},
			privateKey:{ passcode: "$(JDE_PASSCODE)" }
		}
	},
	opcServer:{
		slug: "TestServer",
		resource: args.buildTarget,
		description: "Test OPC",
		ssl:{
			local fileName = args.instanceName + (if std.get(args, "buildTarget")=="debug" then ".debug" else "") + ".webServer.pem", //the code's default commonName, as none is set here.
			certificate: {
				path:: "$(ProgramData)/Jde-Cpp/$(PRODUCT_NAME)/ssl/certs/" + fileName,
				//The URI is the applicationUri the endpoint advertises (libs/opc/server UAConfig.cpp), which a gateway connection's
				//certificateUri and the emulator's serverApplicationUri must match.  The names are what a client holds the url's host
				//to;  args.hostNames (args/install) adds the others it reaches the server by, as DNS entries.  A changed SAN re-issues
				//the certificate on the same key at the next start.
				subjectAltName: "URI:urn:$(HostName):Jde-Cpp:$(PRODUCT_NAME),DNS:localhost,DNS:$(HostName),IP:127.0.0.1" + hostNames,
				company:: "Jde-Cpp",
				country: "US",
			},
			privateKey: {
				path:: "$(ProgramData)/Jde-Cpp/$(PRODUCT_NAME)/ssl/private/" + fileName,
				passcode: "$(JDE_PASSCODE)" //encrypts the key at rest; empty/unset = cleartext (the startup log says which). Change only with the key deleted.
			},
			publicKey:{
				path:: "$(ProgramData)/Jde-Cpp/$(PRODUCT_NAME)/ssl/public/" + fileName
			},
			dh:: "$(ProgramData)/Jde-Cpp/$(PRODUCT_NAME)/ssl/dh.pem",
		},
		configFiles: [
			"$(UA_NODE_SETS)/DI/Opc.Ua.Di.NodeSet2.xml",
			"$(UA_NODE_SETS)/IA/Opc.Ua.IA.NodeSet2.xml",
			"$(UA_NODE_SETS)/IA/Opc.Ua.IA.NodeSet2.examples.xml",
			args.repoSourceDir + "/apps/OpcServer/config/nodesets/pumps.NodeSet2.xml" //the PLC emulator's tags - urn:jde:pumps
		],
		//The history of the variables a nodeset marks Historizing="true", each under its HA Configuration object
		//(libs/historian/docs/spec.md, *OpcServer*).  Without this block the server keeps none and answers HistoryRead
		//Bad_NotSupported.  The other keys, at their defaults:  delay "PT1M", maxBuffer 67108864, readLimit 10000 and
		//timeZone "UTC", an IANA name that must not change once `path` holds files;  and OpcServer's own, editTimeout "PT5S",
		//how long a HistoryUpdate waits, holding the service lock, for the flush that writes it before it answers Bad_Timeout.
		hist:{
			path: logsDir + "/hist/opc-server",
			scanLimit:: 100000, //the records one HistoryRead callback's nodes may scan between them while it holds the service lock.
			retention:: null, //a day older than this is removed, `delay` after start and at each midnight of timeZone, and StartOfArchive follows:  whole years, months, weeks and days, as P1Y6M or P90D, P2D or more.  null keeps every day.
			zip:: null //a day's archive older than this age, written as retention's, is gzipped to server.binpb.gz at the same sweep, once its last write is that old too:  "P30D" say.  Reads, edits and late records go on as before.  null zips no day, and leaves one that already is.
		},
		//No `pubsub` key here, deliberately.  A DataSetReader writes its target variables through the server-internal path -
		//no session, no OpcAuthorize - so any UADP publisher that can reach the url and carries the contract's three ids
		//drives those nodes.  That is a demo affordance, not a production one: the PLC-emulator overlays
		//(Opc.Server.Emulator.jsonnet, Opc.Server.Emulator.Hub.jsonnet) add it, and PubSub::Reader WARNs when they do.
		port: 4840
	},
	//the UA server's trust list.  UAConfig reads /access/trustedCertDirs, not /opcServer/trustedCertDirs - anchoring it
	//under opcServer leaves the server with zero anchors and every secured client rejected BadCertificateUntrusted.
	access:{
		trustedCertDirs: args.access.trustedCertDirs
	},
	workers:{
		executor:{ threads:  2 },
		drive:{ threads:  2 }
	}
}