// Soak-client config. No database - the client only speaks to the AppServer (:1967) and the gateway's WebSocket (:1968), or
// with `hub` (Opc.Soak.Hub.jsonnet, soak.sh --hub) to a Jde.Opc.Hub, which serves both on 1967.
// Durations/paths under `soak` are defaults; soak.sh overrides per-run via CLI flags (-duration=… beats the setting).
// `soak.servers` lists the gateway connections to drive; an entry with `flag` only runs when that CLI arg is present
// (-external here - soak.sh --external), so Linux/CI runs are unchanged. For the flagged entry, -externalUrl=/
// -externalUri=/-externalUser=/-externalPwd= override url/certificateUri/user/password (never commit a real password).
local logsDir = std.extVar("logsDir");
local paths = import '../../../../libs/db/config/paths-common.libsonnet'; //certsDir - the one spelling of the company root.
local soakLogging = import 'soak-logging.libsonnet';
function( hub=false )
	local gatewayProduct = if hub then "OpcHub" else "OpcGateway"; //must match the gateway process's ProductName - that is whose cert tree -createCert writes into.
	local appServerCert = if hub then paths.certsDir("OpcHub")+"/OpcHub.pem" else paths.certsDir("AppServer")+"/AppServer.pem"; //the http certificate's commonName, Opc.Hub.jsonnet's or App.Server.jsonnet's.
{
	//-createCert pre-creates the gateway's per-leg client certs through UAClient's own helpers, so this block has to
	//resolve to the same files the gateway process would: its product (not the soak exe's "Opc.Soak") and the CN
	//Opc.Gateway.jsonnet configures, `args.instanceName` = <product>.<buildTarget>.  The passcode likewise matches - both
	//sides read $(JDE_PASSCODE), so a key -createCert writes here is one the gateway can open, encrypted or not.
	//The block's productName is the tree all three keys move into (withDefaultProductName) - another process's.
	gateway:{
		issuedCerts:{
			productName: gatewayProduct,
			certificate:{
				commonName: gatewayProduct+"."+std.extVar("buildTarget"),
				subjectAltName: "URI:urn:$(HostName):Jde-Cpp:"+gatewayProduct //the gateway's own applicationUri, spelled as Opc.Gateway.jsonnet's resolves in the gateway process - $(PRODUCT_NAME) here would be the soak exe's.  A different SAN and the gateway re-issues at its first connect, voiding the trust set up before the run (security-matrix #8).
			},
			privateKey:{ passcode: "$(JDE_PASSCODE)" }
		}
	},
	server:{
		host: "localhost",
		port: 1967,
		isSsl: false
	},
	web:{
		//the AppServer is its own root - without this anchor the client rejects the self-signed cert localhost:1967 presents on the /login call
		//(the same entry Opc.Gateway.jsonnet carries;  a hub's, as Opc.Server.Hub.jsonnet's).
		client:{ ssl:{ caFile: appServerCert } }
	},
	soak:{
		gatewayHost: "localhost",
		gatewayPort: if hub then 1967 else 1968, //a hub's gateway socket is the one listener's, on the `/opc` path GatewayClientSocket::Open asks for.
		duration: "PT24H",
		writePeriod: "PT1S",
		pushTimeout: "PT5S",
		writeRetries: 2, //extra attempts a failed updateVariable gets (same value) before it counts as a writeFailure; retries are reported separately.
		missRetries: 2, //extra rounds a cycle gets when the write was acked but no push arrived within pushTimeout - each re-sends a fresh value; reported separately too.
		retryDelay: "PT1S",
		statusPeriod: "PT1M",
		quietInterval: "PT6H",
		quietPeriod: "PT10M",
		flow:: false, //-flow (soak.sh --flow):  a flow from the primary leg's node through a Function node to flowNode, judged at the end.
		flowNode:: { ns: 4, id: 6003 }, //the flow's `opc out` target:  Lamp2.Intensity, a Float as 6017 is.  Default:  6003 in the primary node's namespace.
		openProtocol:: false, //-openProtocol (soak.sh --open-protocol):  the emulator's tightening station as a connection of kind open-protocol.
		tighteningSlug:: "SoakTightening",
		tighteningUrl:: "open-protocol://127.0.0.1:4545", //-tighteningUrl= beats it:  the emulator's station (Opc.PlcEmulator.jsonnet's tightening block).
		oee:: false, //-oee (soak.sh --oee):  an OEE machine on pump2's signals under a UTC calendar.
		servers: [
			{
				slug: "OpcSoak", name: "Soak test server", description: "Soak test connection",
				certificateUri: "urn:$(HostName):Jde-Cpp:OpcServer", //the OpcServer's applicationUri (Opc.Server.jsonnet), on this box.
				url: "opc.tcp://127.0.0.1:4840",
				nodes: [ { ns: 4, id: 6017 } ] //writable numeric var from IA examples nodeset - same node SubscribeTests uses.
			},
			{
				flag: "-external", //leg active only when this CLI arg is present.
				slug: "ExternalSoak", name: "External soak server",
				description: "Externally-managed OPC-UA server (not launched/monitored by soak.sh)",
				certificateUri: "", //set via -externalUri= to the server's application URI (raw; %20-encoded at use) - required for a secured session; empty falls back to SecurityPolicy None - no client cert on the channel, the login still encrypted.
				url: "opc.tcp://127.0.0.1:49320",
				user: "soak", //server account with tag-write access - presence of `user` makes the leg log in.
				password: "", //set via -externalPwd=.
				nodes: [ { ns: 2, s: "Data Type Examples.16 Bit Device.K Registers.Long1" } ] //writable static Int32 tag - an Int16 tag overflows the PT1S counter at ~9.1h.
			}
		]
	},
	http:{
		ssl:{
			productName: "Opc.Soak" //keys under $(companyDir)/Opc.Soak/ssl on every OS - windows has no .rc ProductName for this exe.
		}
	},
	logging:{
		spd:{
			tags: soakLogging.ua,
			sinks:{
				console:{},
				file:{ path: logsDir, md: false }
			}
		}
	},
	workers:{
		drive:{ threads: 1 },
		executor:{ threads: 2 }
	}
}