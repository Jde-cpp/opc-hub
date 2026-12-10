// A demo PLC (docs/demo/spec.md *The PLCs*):  Opc.PlcEmulator.Install.jsonnet for PLC `n`, 1 to 5, with its machine's figures -
// `machine` is { cycle, jitter, reject, stops, slow }, the spec's PLC table, which each plc<N>.jsonnet passes so the soak tunes a
// machine in its own file.  Launch:  `-settings=config/demo/plc<N>.jsonnet -include=../args/install` (`../args/dev` on a dev box,
// the nodeset from the source tree);  the include is relative to the settings file's dir.
//
// Each PLC has two certificates in two product dirs, since productName chooses the dir and the CN the file (CryptoSettings.cpp):
// the login's under $(ProgramData)/Jde-Cpp/PlcEmulator.plc<N> (http.ssl, CN plc<N>, the hub user it enrolls as), which the hub's
// access.trustedCertDirs lists, and the channel's under PlcEmulator.plc<N>.opc (emulator.ssl, CN plc<N>.opc, SAN the applicationUri,
// the PLC server's pair too through plc.ssl's default), which the gateway's trustedCertDirs lists - no dir in both.  The log goes
// beside the login certificates:  five processes in one dir would share one Opc.PlcEmulator.log.
//
// PLC 1 to 4 each hold one of the demo's four torque tools too (docs/demo/spec.md *The tools*), a tightening station on Open
// Protocol port 4544+n, loopback's, for the hub's connection tool<N> (setup/demo/seed.py TOOLS):  a process has one station, and
// the tools are no machine's.  Their figures are here and not in plc<N>.jsonnet, which the box's owner tunes and an upgrade keeps.
local args = import 'args.libsonnet';
// A tool's rundowns and its parameter sets, the first selected and the only one a result names, no one on the demo holding
// the right to select another:  a torque in Nm and a final angle in degrees, each target inside its limits.
local tools = [
	{ cycle: "PT8S", jitter: "PT2S", reject: 0.03, psets: [
		{ id: 1, name: "M6 cover", target: 10, min: 9, max: 11, batchSize: 4, angle: { target: 45, min: 35, max: 55 } },
		{ id: 2, name: "M6 clamp", target: 8, min: 7, max: 9, batchSize: 6, angle: { target: 40, min: 30, max: 50 } }
	] },
	{ cycle: "PT10S", jitter: "PT2S", reject: 0.02, psets: [
		{ id: 1, name: "M8 flange", target: 25, min: 23, max: 27, batchSize: 4, angle: { target: 60, min: 45, max: 75 } },
		{ id: 2, name: "M8 bracket", target: 22, min: 20, max: 24, batchSize: 2, angle: { target: 55, min: 40, max: 70 } }
	] },
	{ cycle: "PT12S", jitter: "PT3S", reject: 0.04, psets: [
		{ id: 1, name: "M10 bracket", target: 48, min: 45, max: 51, batchSize: 6, angle: { target: 90, min: 70, max: 110 } },
		{ id: 2, name: "M10 mount", target: 55, min: 51, max: 59, batchSize: 4, angle: { target: 100, min: 80, max: 120 } }
	] },
	{ cycle: "PT15S", jitter: "PT3S", reject: 0.05, psets: [
		{ id: 1, name: "M12 hub", target: 85, min: 80, max: 90, batchSize: 8, angle: { target: 120, min: 95, max: 145 } },
		{ id: 2, name: "M12 frame", target: 95, min: 89, max: 101, batchSize: 4, angle: { target: 130, min: 105, max: 155 } }
	] }
];
function( n, machine ) (import '../Opc.PlcEmulator.Install.jsonnet') + {
	local name = "plc"+n,
	local uri = "urn:jde:demo:"+name,
	local product = "PlcEmulator."+name, //the login's product dir, the log's too;  the channel's is product+".opc".
	instanceName: name, //the PLC server's ApplicationName names it, "Jde-Cpp PlcEmulator [plc1]".
	http+:{ ssl+:{ productName: product, certificate+:{ commonName: name } } },
	emulator+:{
		applicationUri: uri,
		zone::: "America/New_York", //the plant's, the seed's calendar's (spec *The plant's rows*): the `at` stops' and slow periods' clock.
		namespace::: "urn:jde:demo", //the device path's, demo.NodeSet2.xml's.
		ssl+:{ productName: product+".opc", certificate+:{ commonName: name+".opc", subjectAltName: "URI:"+uri } },
		plc+:{
			port: 4841+n, //4842 to 4846, on plc.address's loopback default:  only this box's gateway dials them.
			nodeset: args.nodesetsDir+"/demo.NodeSet2.xml",
			//beside the channel's certificates, not the process's data root the five share:  a refused certificate is named by its
			//thumbprint alone, so the dir says which PLC refused it.
			rejectedCertDir::: args.companyDir+"/"+product+".opc/ssl/rejected",
			//every visitor on a PLC's node browser holds a session of its own beside the collector's:  above open62541's 100.
			limits+::: { maxSessions: 200, maxSecureChannels: 250 }
		},
		//Torque tool n, the base's block under its own port, names and figures;  a key the base hides takes `:::` to show.  A work
		//piece's VIN is seventeen characters, the prefix's seven and its number's ten.
		[if n<=std.length(tools) then "tightening"]+: tools[n-1] + {
			port::: 4544+n, //4545 to 4548, on address's loopback default:  only this box's gateway dials them.
			controllerName::: "PF6000 tool "+n,
			stationId::: n,
			stationName::: "Torque tool "+n,
			toolSerialNumber::: "JDE-ST61-000"+n,
			vin::: "JDET"+n+"00"
		},
		[if n>std.length(tools) then "tightening"]:: null, //PLC 5 has no tool:  the base's station hidden, 4545 being tool 1's.
		//The one machine, demo.NodeSet2.xml's Machine (spec *Production*):  `status` is on but for the stops, the count runs at the
		//machine's cycle with its reject share on rejectCount, `speed` lags towards the count's pace in units a minute, and the parser
		//adds reasonCode for the stops.  No seed:  each run draws its random stops afresh and logs the seed it drew.
		devices: [ {
			path: "Machine",
			stops: machine.stops,
			slow: machine.slow,
			tags: [
				{ name: "status", mode: "on" },
				{ name: "totalCount", mode: "production", cycle: machine.cycle, jitter: machine.jitter, reject: machine.reject },
				{ name: "speed", mode: "follow", follows: "totalCount", tau: "PT5S" }
			]
		} ]
	},
	logging+:{ spd+:{ sinks+:{ file+:{ path: args.companyDir+"/"+product } } } }
}