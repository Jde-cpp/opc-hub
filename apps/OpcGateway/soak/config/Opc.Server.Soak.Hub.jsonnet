// Opc.Server.Soak.jsonnet against a Jde.Opc.Hub (soak.sh --hub):  the login TLS anchor is the hub's http cert, as
// Opc.Server.Hub.jsonnet's.  Unlike that overlay the OpcServer keeps its own history:  --emulator's historizing pump tags
// and the client's -passthrough read them, as against the split processes.
// Launch as Opc.Server.Soak.jsonnet:  -include=../../../OpcServer/config/args/sqlite (relative to this file) and -arg path=<run>/db/opc.db.
local paths = import '../../../../libs/db/config/paths-common.libsonnet';
(import 'Opc.Server.Soak.jsonnet') + {
	web+:{ client+:{ ssl+:{ caFile: paths.certsDir("OpcHub")+"/OpcHub.pem" } } }
}