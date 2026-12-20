// PLC 4, the Case packer, Packing (docs/demo/spec.md *The plant*):  a case of 24 every 24 seconds, 0.2 % rejects;  starved.  Tuned
// in the soak (2026-12-01) to an OEE of about 76 % a shift.
(import 'demo.libsonnet')( 4, {
	cycle: "PT24S", jitter: "PT3S", reject: 0.002,
	stops: [
		{ mean: "PT20M", min: "PT3M", max: "PT10M", code: 2 } //Starved
	],
	slow: []
} )