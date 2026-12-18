// The public demo's hub (docs/demo/spec.md *Guests*, *The public origin*):  Opc.Hub.jsonnet under args/demo, plus what is no
// args key.  apps/OpcHub/setup/demo lays it beside that file, where the introspection paths resolve, and its drop-in runs
// `-settings=<this file> -include=args/demo -sync`.  OEE needs nothing here:  the gateway's `hist`, `oee` and `flows` blocks come
// with Opc.Hub.jsonnet, the last for the seed's flow (setup/demo/flow.json).  The history's days, and the trace's days and cap, are set below.
local args = import 'args.libsonnet';
function( sync=false ) (import 'Opc.Hub.jsonnet')( sync ) + {
	access+:{ guest::: "guest" }, //a visitor's session acts as this user, which setup/demo/seed.sh makes, in the `visitor` role.
	gateway+:{
		//the five PLCs' channel certificates (apps/OpcServer/emulator/config/demo/demo.libsonnet), beside the base's:  no dir here is
		//among access.trustedCertDirs, the logins'.
		trustedCertDirs+: [ args.certsDir("PlcEmulator.plc"+n+".opc") for n in std.range(1, 5) ],
		//the trace of the seed's flow, every hop, some 82 MB a day (spec *The flow*):  the seven days before today's, eight day files
		//and some 0.66 GB, the cap behind that.  The days kept bound a guest's trace read, but for a replay's older days until the
		//next roll.  `:::`, the base's keys being hidden.
		flows+:{ retention::: "P7D", maxSize::: "1GiB" },
		//the history of every group, the five machines', the four tools' and the flow's, some 10 MB a day between them (spec *Seed and
		//operations*, Retention):  the ninety days before today's, some 0.9 GB.  `:::`, as above.
		hist+:{ retention::: "P90D" }
	},
	http+:{
		trustedProxies::: [ "127.0.0.1" ], //nginx, on this box:  a session is the visitor's address, not the front's.  `:::`, the base's key being hidden.
		timeout: "PT1H" //a session is minted for every call that names none:  an hour bounds how many the front's rate lets one address leave.
	},
	//The journal takes Warning and above (spec *Seed and operations*, Watching), so reading it is reading what went wrong:  a
	//visitor on a PLC's node browser is some fifty lines below that, and each value pushed to one three more.  The log file
	//beside it and the Logs page's archive keep every level.  A sink's `level` is Trace where it names none (SpdLog.cpp).
	logging+:{ spd+:{ sinks+:{ console+:{ level: "Warning" } } } }
}