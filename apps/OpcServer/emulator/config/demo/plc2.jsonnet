// PLC 2, the Capper, Bottling (docs/demo/spec.md *The plant*):  a bottle a second, 0.5 % rejects;  faults, and a slow hour at
// about 70 % speed each shift - two hours in, clear of the calendar's break four hours in, which plans no time.  Tuned in the
// soak (2026-12-01) to an OEE of about 70 % a shift.
(import 'demo.libsonnet')( 2, {
	cycle: "PT1S", jitter: "PT0.2S", reject: 0.005,
	stops: [
		{ mean: "PT23M", min: "PT5M", max: "PT12M", code: 3 } //Fault
	],
	slow: [
		{ at: "08:00", "for": "PT1H", factor: 1.4 }, { at: "16:00", "for": "PT1H", factor: 1.4 }, { at: "00:00", "for": "PT1H", factor: 1.4 }
	]
} )