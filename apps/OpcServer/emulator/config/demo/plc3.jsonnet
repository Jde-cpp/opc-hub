// PLC 3, the Labeler, Bottling (docs/demo/spec.md *The plant*):  a bottle a second, 3 % rejects;  jams, a stop with no code about
// every hour of three to ten minutes, and small stops with no code.  Tuned in the soak (2026-12-01) to an OEE of about 67 % a shift.
(import 'demo.libsonnet')( 3, {
	cycle: "PT1S", jitter: "PT0.2S", reject: 0.03,
	stops: [
		{ mean: "PT20M", min: "PT2M", max: "PT5M", code: 1 }, //Jam
		{ mean: "PT1H", min: "PT3M", max: "PT10M" }, //uncoded
		{ mean: "PT5M", min: "PT15S", max: "PT60S" } //small stops, uncoded
	],
	slow: []
} )