// PLC 5, the Palletizer, Packing (docs/demo/spec.md *The plant*):  a layer a minute, no rejects;  starved, cleaning at the day
// shift's start, and an hour a day with no orders - in the night shift, the table naming no hour.  Tuned in the soak (2026-12-01)
// to an OEE of about 76 % a shift:  starved is the soak's, the table having no unplanned stop to bring it under 85 %.
(import 'demo.libsonnet')( 5, {
	cycle: "PT60S", jitter: "PT5S", reject: 0,
	stops: [
		{ mean: "PT19M", min: "PT3M", max: "PT8M", code: 2 }, //Starved
		{ at: "06:00", "for": "PT30M", code: 11 }, //Cleaning
		{ at: "02:00", "for": "PT1H", code: 20 } //No orders
	],
	slow: []
} )