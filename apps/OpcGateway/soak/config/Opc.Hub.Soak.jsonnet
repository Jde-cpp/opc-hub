// Soak overlay (soak.sh --hub): the production hub config with sync=true baked in and log tags pinned (soak-logging.libsonnet):
// Information, and open62541's categories at Warning, whatever the production map sets.  The hub is both split processes, so
// it takes both their overlays' changes:  App.Server.Soak.jsonnet's session timeout and the soak client's anchor, and
// Opc.Gateway.Soak.jsonnet's server verification off.  gateway.pingInterval/ttl stay at production values, as there.
// Launch with -include=../../../OpcHub/config/args/sqlite (relative to this file), -arg path=<run>/db/hub.db and
// -arg sessionTimeout=<duration> (soak.sh --session-timeout; P1D is the production value).
local base = (import '../../../OpcHub/config/Opc.Hub.jsonnet')(sync=true);
local sessionTimeout = std.extVar( 'sessionTimeout' );
local paths = import '../../../../libs/db/config/paths-common.libsonnet';
local soakLogging = import 'soak-logging.libsonnet';
base + {
	gateway+: {
		verifyServerCertificate: false //as Opc.Gateway.Soak.jsonnet:  a rung refused BadCertificateUntrusted is a wasted 24h, not a finding.
	},
	//the soak client's web cert, a test-only product's - App.Server.Soak.jsonnet says why it is anchored here.
	access+: { trustedCertDirs+: [ paths.certsDir("Opc.Soak") ] },
	//as App.Server.Soak.jsonnet - ':::' because the base hides socketTimeout, and ':' would inherit that.
	http+: { timeout: sessionTimeout, socketTimeout::: sessionTimeout },
	ql+: {
		//introspection paths resolve relative to the settings file's directory, and the hub's are relative to its own config dir.
		introspection: [ '../../../OpcHub/config/' + p for p in base.ql.introspection ]
	},
	logging+: {
		spd+: {
			tags: soakLogging.ua + { monitoring: "Information", processingLoop: "Information" }
		}
	}
}