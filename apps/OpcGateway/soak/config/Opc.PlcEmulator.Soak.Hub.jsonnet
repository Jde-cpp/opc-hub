// Opc.PlcEmulator.Soak.jsonnet against a Jde.Opc.Hub (soak.sh --hub --emulator):  the login TLS anchor is the hub's http
// cert, as Opc.PlcEmulator.Hub.jsonnet's.  The hub's dev args trust the emulator's certs dir already.
local paths = import '../../../../libs/db/config/paths-common.libsonnet';
(import 'Opc.PlcEmulator.Soak.jsonnet') + {
	web+:{ client+:{ ssl+:{ caFile: paths.certsDir("OpcHub")+"/OpcHub.pem" } } }
}