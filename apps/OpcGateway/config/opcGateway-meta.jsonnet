// The `gateway` schema: server_connections, the OPC servers the site connects to, plus `sessions` and `search`,
// read-only names with no table behind them that the QL grafts live data onto (opcSessions, search).  Mounted by name
// from an args file's catalog (`gateway:{ meta: <this file>, prefix: … }`) - this app's args, the hub's, and the test
// configs that embed a gateway - and synced by DB::SyncSchema on start.  `common-meta.libsonnet` beside it is a link
// the build makes to libs/db/config/common-meta.libsonnet.  The insert proc is config/sql/<dialect>, compiled into
// Jde.DB.Sqlite.OpcGateway for sqlite.  Of the two .mutation files here, the installer applies
// release-opcServer.mutation (renamed gateway_opcServer.mutation: the bundled server as the default connection) and
// skips access-opcGateway.mutation, whose createRole shape the seed does not apply; the dev args list no dataPaths, so
// neither runs in a dev tree.
local common = import 'common-meta.libsonnet';
//Part 11's HistoricalDataConfiguration as columns, from column order `i`.
local thresholds( i ) = {
	exceptionDeviation: common.types.float+{ nullable:true, i:i, comment:"Part 11's ExceptionDeviation.  Null inherits:  a group node's from its template member, then its group, then none, which stores every change." },
	exceptionDeviationFormat: common.types.uint8+{ nullable:true, i:i+1, comment:"UA_ExceptionDeviationFormat's value:  0 AbsoluteValue, 1 PercentOfValue, 2 PercentOfRange, 3 PercentOfEURange.  Null inherits." },
	minTimeInterval: common.types.float+{ nullable:true, i:i+2, comment:"Part 11's MinTimeInterval, in milliseconds as UA's Duration is.  Null inherits." },
	maxTimeInterval: common.types.float+{ nullable:true, i:i+3, comment:"Part 11's MaxTimeInterval, the heartbeat, in milliseconds.  0 is off.  Null inherits." },
	stepped: common.types.bit+{ nullable:true, i:i+4, comment:"Part 11's Stepped.  Null inherits, and the default is true." }
};
//What a node's server says of it (docs/servers/spec.md *Address space*), from column order `i`:  read once the collector has the
//node's item and written to the row by HistGroupHost::Describe directly, at every create that changes them, so a reconnect
//refreshes them and a restart serves the address space from the rows before any source is up.  Neither insertable nor updateable:
//the QL never writes them.  Null until the server has described the node.
local attributes( i ) = {
	displayName: common.types.varchar+{ length:256, nullable:true, insertable:false, updateable:false, i:i, comment:"The node's DisplayName, its text alone:  empty where the server gives an empty one, null until it has been read." },
	description: common.types.varchar+{ length:2048, nullable:true, insertable:false, updateable:false, i:i+1, comment:"The node's Description, its text alone;  null for none." },
	dataType: common.types.varchar+{ length:672, nullable:true, insertable:false, updateable:false, i:i+2, comment:'The DataType served for the node, spelled as `node` is (HistNodeText):  the source\'s where that is a namespace-0 type, abstract or not, else the built-in its values encode as, the historian\'s rule - an enumeration Int32, a structure Structure.' },
	valueRank: common.types.int+{ nullable:true, insertable:false, updateable:false, i:i+3, comment:"The node's ValueRank:  -1 a scalar, 1 a one-dimensional array, and the rest of Part 3's values." },
	arrayDimensions: common.types.varchar+{ length:256, nullable:true, insertable:false, updateable:false, i:i+4, comment:"The node's ArrayDimensions as a json list, [4];  null for none." },
	accessLevel: common.types.uint8+{ nullable:true, insertable:false, updateable:false, i:i+5, comment:"The source's AccessLevel bits:  1 CurrentRead, 2 CurrentWrite, 4 HistoryRead, …" },
	euRange: common.types.varchar+{ length:128, nullable:true, insertable:false, updateable:false, i:i+6, comment:'The EURange property as json, {"low":0,"high":3000}, a non-finite bound as Part 6 spells it, "NaN", "Infinity" or "-Infinity";  null where the node has none.' },
	engineeringUnits: common.types.varchar+{ length:1024, nullable:true, insertable:false, updateable:false, i:i+7, comment:'The EngineeringUnits property, Part 8\'s EUInformation, as json:  {"namespaceUri":"http://www.opcfoundation.org/UA/units/un/cefact","unitId":4404,"displayName":"rpm","description":"revolutions per minute"};  null where the node has none.' },
	path: common.types.varchar+{ length:4096, nullable:true, insertable:false, updateable:false, i:i+8, comment:"The node's browse path from the Objects folder over the inverse HierarchicalReferences, in a template member's spelling (HistPathText, hist_template_nodes.path), each parent's segment with its node's id, its nsu left out where it is the segment's:  the endpoint's node for it (servers spec *Namespaces*);  null for a node outside that tree, deeper than 64 (ParentPathsAwait::MaxDepth), or with a browse name on the way whose name or namespace URI is empty." }
};
{
	local tables = self.tables,
	tables:{
		server_connections:{
			columns: {
				server_connection_id: common.pkSequenced,
				is_default: common.types.bit+{i:101, default:false},
				default_browse_ns: common.types.uint16+{i:102, nullable:true},
				certificate_uri: common.types.varchar+{nullable:true, length:2048,i:103},
				url: common.types.varchar+{length:2048, i:104},
				//docs/clients/spec.md *Connection settings*:  how the gateway's client connects, null meaning the gateway's own rule or setting.
				security_mode: common.types.varchar+{ nullable:true, length:16, i:105, comment:"The message security mode pinned for the channel, UA's name:  None, Sign or SignAndEncrypt.  Null keeps the floor:  SignAndEncrypt with a certificate_uri, None without.  Sign or SignAndEncrypt needs a certificate_uri (ServerCnnctnMAwait)." },
				security_policy: common.types.varchar+{ nullable:true, length:256, i:106, comment:"The security policy uri pinned for the channel, http://opcfoundation.org/UA/SecurityPolicy#Basic256Sha256;  one the gateway carries (ClientSecurity::SecuredPolicyUris), or None's.  Null takes the strongest the two sides share." },
				session_timeout: common.types.uint+{ nullable:true, i:107, comment:"The session timeout requested at CreateSession, in milliseconds as UA's Duration is (UA_ClientConfig::requestedSessionTimeout).  Null is open62541's default." },
				request_timeout: common.types.uint+{ nullable:true, i:108, comment:"How long a service call may take before the client fails it, in milliseconds (UA_ClientConfig::timeout), and a UA row's test connect's deadline:  an Open Protocol row's test runs on the session's reply timeout.  Null is /gateway/requestTimeout." },
				ping_interval: common.types.uint+{ nullable:true, i:109, comment:"The keep-alive's period, in milliseconds (AsyncRequest::Ping).  Null is /gateway/pingInterval, or half of session_timeout where that is set alone and shorter." },
				ttl: common.types.uint+{ nullable:true, i:110, comment:"How long an idle client lives before the gateway closes it, in milliseconds.  Null is /gateway/ttl." },
				locale: common.types.varchar+{ nullable:true, length:256, i:111, comment:"The session's preferred locale ids, a comma-separated list, en-US,de (UA_ClientConfig::sessionLocaleIds):  a server with several locales answers DisplayName and Description in the first it has.  Null sends none." },
				//docs/open-protocol/spec.md *The row*:  what the row connects to, and its kind's own settings.
				kind: common.types.varchar+{ nullable:true, length:16, i:112, comment:"What the row connects to:  ua, an OPC UA server, open-protocol, a tightening controller, which the gateway serves through a driver's UA server of its own on loopback, or flow, the gateway's flow server, the one row the gateway makes itself.  Null is ua.  The save holds the row to its kind's rules (ServerCnnctn::KindError);  a kind whose server is the gateway's own stores no certificate_uri, default_browse_ns, security_mode or security_policy, the first two being ServerCnnctn's to supply and the channel fixed." },
				driver: common.types.varchar+{ nullable:true, length:4096, i:113, comment:'A driver kind\'s settings, a json object\'s text;  null for none, and for a ua row.  open-protocol:  {"timeZone":"Europe/Stockholm","revisions":{"0061":3}}, the IANA zone the controller\'s clock keeps and a MID\'s highest revision to ask (OpenProtocolRow).' }
			}+common.slugColumns+{
				slug: common.slugColumns.slug+{updateable:false, comment:"The connection's identity everywhere but this table:  the url segment, the key the live UAClient sits under (UM), the sessions join key.  The QL refuses an update that names a non-updateable column, so a rename never leaves the running gateway keyed by a name the row no longer has.  Only here - users/roles/groups may rename."}
			},
			customInsertProc:true,
			naturalKeys: common.slugNKs
		},
		//The gateway historian's groups and templates (libs/historian/docs/spec.md, *Collection* and *Templates*).  a hist_group_nodes row id is the node's node_index in the group's files for good.  The live side
		//of every change here - the group's files, its monitored items - is src/hist, run by ql/HistGroupQLAwait, which GatewayQL routes every edit of these tables to.
		histTemplates:{
			comment: "A named node set, as browse paths from a root, that a group applies to one root on one server",
			columns: {
				histTemplateId: common.pkSequenced
			}+common.slugColumns,
			naturalKeys: common.slugNKs
		},
		histTemplateNodes:{
			comment: "A template's member:  a browse path relative to the group's root, with its thresholds",
			columns: {
				histTemplateNodeId: common.pkSequenced,
				histTemplateId: tables.histTemplates.columns.histTemplateId+{ pkTable: "hist_templates", sk:null, i:1 },
				path: common.types.varchar+{ length: 672, i:2, comment:'The member\'s browse path from the group\'s root over HierarchicalReferences, a json list of browse names by namespace URI:  [{"nsu":"urn:…","name":"Motor"},…].  672 characters:  with the fk, under mysql\'s 3072-byte key limit at four bytes a character, as access_resources\' criteria is.' }
			}+thresholds( 3 ),
			naturalKeys: [["hist_template_id", "path"]]
		},
		histGroups:{
			comment: "A node group the gateway historizes:  a template applied to one root on one server, or an ad hoc node list on one",
			columns: {
				histGroupId: common.pkSequenced,
				guid: common.types.guid+{ updateable:false, i:1, comment:"Generated when the group is created (HistGroupMAwait), unique, and the stem of the group's files, so a group made after the database is restored never writes into an older group's files, and the criteria of the group's own access row (spec *Authorization*, #357), which no later group inherits either.  Not updateable:  a rename would orphan them. QL reads and writes its text, 0f8fad5b-d9cb-469f-a165-70867728950e, which names the files." },
				serverConnectionId: tables.server_connections.columns.server_connection_id+{ pkTable: "server_connections", sk:null, updateable:false, i:2, comment:"The connection's key, a foreign key as the access tables declare identity_id:  the database refuses to delete a connection that still has groups.  A group never spans servers." },
				histTemplateId: tables.histTemplates.columns.histTemplateId+{ pkTable: "hist_templates", sk:null, nullable:true, updateable:false, i:3 },
				root: common.types.varchar+{ length: 672, nullable:true, updateable:false, i:4, comment:'Where the template\'s paths start, an ExpandedNodeId as json with its namespace URI (HistNodeText):  {"nsu":"urn:…","i":5001}.  Null is the Objects folder.' },
				retention: common.types.varchar+{ length:16, nullable:true, i:11, comment:"The group's own age, as /gateway/hist/retention spells one, P90D or P1Y6M, P2D or more:  a day of its files past it goes at a midnight's sweep, in place of hist.retention, longer or shorter, and with none there.  Null takes hist.retention.  HistGroupMAwait refuses one it can't read, and an update that names it needs the group's id and Delete on the group:  it removes history.  A deleted group keeps it;  once the row is purged its files take hist.retention.  i:11, after name's 10." }
			}+thresholds( 5 )+common.slugColumns,
			naturalKeys: [common.valuesNK, ["slug"], ["guid"]]
		},
		histGroupNodes:{
			comment: "A group's member, resolved from its template or added by hand; the row id is the node's index in the group's files",
			columns: {
				histGroupNodeId: common.pkSequenced,
				histGroupId: tables.histGroups.columns.histGroupId+{ pkTable: "hist_groups", sk:null, updateable:false, i:1 },
				serverConnectionId: tables.server_connections.columns.server_connection_id+{ pkTable: "server_connections", sk:null, updateable:false, i:2, comment:"The group's connection, repeated here for the unique index below:  a node belongs to at most one group per server, so its thresholds have one answer." },
				node: common.types.varchar+{ length: 672, updateable:false, i:3, comment:'An ExpandedNodeId as json with its namespace URI, never an index, so a server that renumbers its namespaces does not re-point history (HistNodeText):  {"nsu":"urn:…","i":6042}.' },
				histTemplateNodeId: tables.histTemplateNodes.columns.histTemplateNodeId+{ pkTable: "hist_template_nodes", sk:null, nullable:true, updateable:false, i:4 }
			}+thresholds( 5 )+attributes( 10 ),
			//The unique (connection, node) index.  No `deleted`:  a node leaves its group by purge, which frees the index for another
			//group, and rejoining is a new row and so a new node_index (spec *Collection*).
			naturalKeys: [["server_connection_id", "node"]]
		},
		//OEE on the historian (docs/oee/spec.md *Machines*, *Stops*, *Intervals*, *Reasons and codings*).  Every edit of the six, and of the lines' two after them, is
		//routed by Gateway::CustomMutation, the hub's HubQL too, to ql/OeeMAwait, which checks the row with libs/oee's rules, refuses
		//every generic mutation of the engine's three - oeeStops, oeeIntervals, oeeCodings - and runs the live side in src/oee.  A time
		//the engine writes is a `long` of UA DateTime ticks, 100 ns from 1601 UTC, as the group's records are stamped:  a dateTime
		//column holds whole seconds on sqlite and mysql, and a stop begins and ends at a record's source time.  `finish` and `width`
		//are the spec's end and interval:  SQL Server reserves END and mysql INTERVAL, and column names are emitted unquoted.
		oeeMachines:{
			comment: "A machine:  one historian group whose members are given roles (oee_machine_signals), with its thresholds, its rows' width and its shift calendar",
			purgeProc: "oee_machine_purge", //its stops, intervals, codings, signals, line memberships and floor shapes go with it, in one transaction:  codings are operator-entered and nothing restores them.
			columns: {
				oeeMachineId: common.pkSequenced,
				histGroupId: tables.histGroups.columns.histGroupId+{ pkTable: "hist_groups", sk:null, updateable:false, i:1, comment:"The group whose records the engine reads, a foreign key and unique:  a group has at most one machine, deleted ones counted.  OeeMAwait refuses the group's delete and purge while the row stands;  the key is the backstop.  Not updateable:  purge the machine and create it again." },
				calendarId: common.types.uint+{ nullable:true, i:2, comment:"The AppServer calendar's id as a value, not a foreign key:  the calendar is another schema's row and, in a split deployment, another process's.  Checked against the calendar client's cache when set.  Null plans every minute." },
				idealCycle: common.types.float+{ nullable:true, i:3, comment:"Milliseconds per unit, as UA's Duration is.  Null measures no performance." },
				countUnit: common.types.varchar+{ length:64, nullable:true, i:4, comment:"What a count is, for the pages:  bottles, cases." },
				smallStop: common.types.uint+{ default:300000, i:5, comment:"Milliseconds:  a stop shorter than this is a small stop, a performance loss.  Applied when a figure is read." },
				idleTimeout: common.types.uint+{ nullable:true, i:6, comment:"Milliseconds without a count before a machine with no State signal is stopped, from its last count.  Required without a State signal." },
				width: common.types.uint+{ default:60000, i:7, comment:"The spec's interval:  the width of the machine's oee_intervals rows in milliseconds, 1, 2, 3, 4, 5, 6, 10, 12, 15, 20, 30 or 60 minutes.  A change takes effect at the next boundary both widths share." },
				processed: common.types.dateTime+{ nullable:true, insertable:false, updateable:false, i:8, comment:"The end of the last interval the engine wrote, where a restart resumes:  the `from` a create names, to the second, now by default, then a boundary of the width.  Written by the engine alone." }
			}+common.slugColumns,
			naturalKeys: [common.valuesNK, ["slug"], ["hist_group_id"]]
		},
		oeeMachineSignals:{
			comment: "A machine's signal:  a member of its group in a role.  No deleted - a signal leaves by purge",
			columns: {
				oeeMachineSignalId: common.pkSequenced,
				oeeMachineId: tables.oeeMachines.columns.oeeMachineId+{ pkTable: "oee_machines", sk:null, updateable:false, i:1 },
				role: common.types.varchar+{ length:8, updateable:false, i:2, comment:"State, Total, Rate, Good, Reject or Reason;  one row per role." },
				histGroupNodeId: tables.histGroupNodes.columns.histGroupNodeId+{ pkTable: "hist_group_nodes", sk:null, i:3, comment:"The member, which must be the machine's group's:  a foreign key, so a member a machine uses cannot leave its group until the signal does.  OeeMAwait refuses the member's purge first." },
				running: common.types.varchar+{ length:1024, nullable:true, i:4, comment:"A State signal's values that mean running, a json list of Booleans, numbers and strings:  [2,3] for a code.  Null is [true]." },
				ratePeriod: common.types.uint+{ default:60000, i:5, comment:"A Rate signal's time unit in milliseconds:  60000 for a per-minute rate." }
			},
			naturalKeys: [["oee_machine_id", "role"]]
		},
		//noSelect:  the engine's three take no generic select, which knows nothing of the group's gate (TableQL::AuthorizeRead).
		local oeeReads = "the OEE engine's rows are read through oee, oeeStops, oeeLosses and oeeTimeline, each past its machine's group's gate.",
		//noMutation:  a table that takes no generic mutation, for this reason.  QL refuses each one, whatever the caller's rights,
		//and __schema lists none.
		local oeeWrites = "the OEE engine alone writes the table.",
		oeeStops:{
			comment: "The engine's:  a machine's stop, from the record that left running to the record that returned, or with unknown a span of unknown time.  No generic mutation",
			noSelect: oeeReads,
			noMutation: oeeWrites,
			columns: {
				oeeStopId: common.pkSequenced,
				oeeMachineId: tables.oeeMachines.columns.oeeMachineId+{ pkTable: "oee_machines", sk:null, updateable:false, i:1 },
				start: common.types.long+{ i:2, comment:"UA ticks:  the source time of the record that left running, or of the Bad record or the gap's start." },
				finish: common.types.long+{ nullable:true, i:3, comment:"The spec's end, UA ticks;  null while the stop is in progress." },
				code: common.types.long+{ nullable:true, i:4, comment:"The Reason signal's value at the stop's start when that is non-zero, else its first non-zero value before the stop's end." },
				unknown: common.types.bit+{ default:false, i:5, comment:"True for a span of unknown time, which is not a stop:  the reads' sums never count it." }
			},
			naturalKeys: [["oee_machine_id", "start"]]
		},
		oeeIntervals:{
			comment: "The engine's:  one row per machine per interval, every one written.  An absent row means the engine has not reached it.  No generic mutation",
			noSelect: oeeReads,
			noMutation: oeeWrites,
			columns: {
				oeeIntervalId: common.longSequenced,
				oeeMachineId: tables.oeeMachines.columns.oeeMachineId+{ pkTable: "oee_machines", sk:null, updateable:false, i:1 },
				start: common.types.long+{ i:2, comment:"UA ticks:  a boundary of the row's width, but for a machine's first row, which starts where its engine did." },
				ms: common.types.uint+{ i:3, comment:"The row's width in milliseconds." },
				run: common.types.uint+{ i:4, comment:"Milliseconds running;  run, stop and unknown sum to ms." },
				stop: common.types.uint+{ i:5, comment:"Milliseconds stopped." },
				unknown: common.types.uint+{ i:6, comment:"Milliseconds unknown." },
				total: common.types.float+{ i:7, comment:"The count in the row, a float since a Rate integrates fractions." },
				good: common.types.float+{ i:8, comment:"Signed as the signals give it:  a reject recorded a row after its count makes that row's negative, and a read nets a bucket." },
				reject: common.types.float+{ i:9 }
			},
			naturalKeys: [["oee_machine_id", "start"]]
		},
		oeeReasons:{
			comment: "A stop reason, one list per gateway:  its category and the code the Reason signal reports for it",
			columns: {
				oeeReasonId: common.pkSequenced,
				category: common.types.varchar+{ length:16, i:1, comment:"Unplanned, Planned or Excluded." },
				code: common.types.long+{ nullable:true, i:2, comment:"The Reason signal's value for it, unique among the reasons, deleted ones counted, since a deleted reason keeps resolving.  OeeMAwait's check, not an index:  SQL Server's unique index holds one null." }
			}+common.slugColumns,
			naturalKeys: common.slugNKs
		},
		oeeCodings:{
			comment: "An operator's reason over a range of a machine's time.  Written by codeOee and uncodeOee alone;  the engine never touches one.  No generic mutation, and no deleted",
			noSelect: oeeReads,
			noMutation: "a coding is written by codeOee and uncodeOee alone.",
			columns: {
				oeeCodingId: common.pkSequenced,
				oeeMachineId: tables.oeeMachines.columns.oeeMachineId+{ pkTable: "oee_machines", sk:null, updateable:false, i:1 },
				start: common.types.long+{ i:2, comment:"UA ticks.  A machine's codings do not overlap." },
				finish: common.types.long+{ i:3, comment:"The spec's end, UA ticks, after start." },
				oeeReasonId: tables.oeeReasons.columns.oeeReasonId+{ pkTable: "oee_reasons", sk:null, i:4 },
				comment: common.types.varchar+{ length:2048, nullable:true, i:5 },
				identityId: common.types.uint+{ i:6, personal:true, comment:"The operator's identity as a value, the historian's identity rule:  never a key into the access schema, which a split gateway's database does not hold.  0 for an anonymous session." },
				userName: common.types.varchar+{ length:256, i:7, personal:true, comment:"The operator's name as it was then." },
				created: common.slugColumns.created+{ i:8 }
			},
			naturalKeys: [["oee_machine_id", "start"]]
		},
		//Lines (docs/oee/spec.md *Lines*):  a named set of machines and of lines at a level of the ISA-95 hierarchy.  OeeMAwait holds
		//the two to libs/oee's rules over the graph as a mutation would leave it - no line reaching itself or a machine by two paths,
		//no member line above its parent's level - and tells OeeHost, which holds the graph for the reads and the live feed.
		oeeLines:{
			comment: "A line:  a named set of machines and of lines (oee_line_members), whose figures are its members' combined",
			purgeProc: "oee_line_purge", //its memberships go with it, as a parent and as a member, its floor with that floor's shapes, and the Line shapes that name it.
			columns: {
				oeeLineId: common.pkSequenced,
				level: common.types.varchar+{ length:8, i:1, comment:"Site, Area, Line or Cell, ISA-95's below the enterprise:  a member line's is no higher than its parent's.  It changes no figure." },
				calendarId: common.types.uint+{ nullable:true, i:2, comment:"As a machine's:  the AppServer calendar's id as a value, for the line's buckets and its current shift.  Each machine's planned time is its own calendar's.  Null begins the line's days at midnight UTC." }
			}+common.slugColumns,
			naturalKeys: common.slugNKs
		},
		oeeLineMembers:{
			comment: "A line's member:  a machine or a line, one of the two.  No deleted - a member leaves by purge",
			columns: {
				oeeLineMemberId: common.pkSequenced,
				oeeLineId: tables.oeeLines.columns.oeeLineId+{ pkTable: "oee_lines", sk:null, updateable:false, i:1 },
				oeeMachineId: tables.oeeMachines.columns.oeeMachineId+{ pkTable: "oee_machines", sk:null, nullable:true, updateable:false, i:2 },
				memberLineId: tables.oeeLines.columns.oeeLineId+{ pkTable: "oee_lines", name: "member_line_id", sk:null, nullable:true, updateable:false, i:3, comment:"The member when it is a line.  A member is this or oee_machine_id;  once in a line, which is OeeMAwait's check, not an index:  SQL Server's unique index holds one null." },
				sort: common.types.uint+{ default:0, i:4, comment:"The members' order on the pages, and of a line's machines in oeeTimeline." }
			}
		},
		//The floor (docs/demo/spec.md *The floor*):  a line's map, the machines and the lines it reaches drawn where they stand among
		//the fixtures, in metres from the floor's top-left.  OeeMAwait holds the two to libs/oee's floor rules over the host's graph:
		//a new Machine shape's machine reached by the floor's line, a Line shape's line reached and not the floor's own, neither
		//deleted, each once on a floor, the points a kind takes and every one on or inside the floor;  an update its points alone.
		//Neither has a deleted:  a floor leaves by purge, its line's purge taking it, and a shape by purge, its machine's, its line's
		//or its floor's taking it.  A shape the floor's line no longer reaches, after a member's purge, is kept, as a deleted
		//machine's is, and the map leaves it out.  Read through the generic queries, gated as tables are.
		oeeFloors:{
			comment: "A line's floor:  the hall its machines are drawn in, in metres.  Named by its line, so no slug columns, and no deleted - a floor leaves by purge, and its line's purge takes it",
			purgeProc: "oee_floor_purge", //its shapes go with it.
			columns: {
				oeeFloorId: common.pkSequenced,
				oeeLineId: tables.oeeLines.columns.oeeLineId+{ pkTable: "oee_lines", sk:null, updateable:false, i:1, comment:"The line the floor maps, a foreign key and unique:  a line has at most one floor, which is OeeMAwait's refusal with the index as the backstop.  Not updateable:  purge the floor and make it again." },
				width: common.types.float+{ i:2, comment:"Metres, above zero:  x runs from the floor's left to it." },
				height: common.types.float+{ i:3, comment:"Metres, above zero:  y runs from the floor's top to it." },
				grid: common.types.float+{ default:0.5, i:4, comment:"The editor's snap in metres, above zero:  half a metre by default." },
				version: common.types.uint+{ nullable:true, insertable:false, updateable:false, i:5, comment:"Up by one with each write of the floor's size or of a shape, OeeMAwait's alone:  a save names the one it read, and is refused where the floor has been written since.  Null until the first." }
			},
			naturalKeys: [["oee_line_id"]]
		},
		oeeFloorShapes:{
			comment: "A floor's shape:  a Machine or a Line drawn where it stands, or a fixture - a Zone, a Wall, an Aisle or a Label.  No deleted - a shape leaves by purge, and its machine's, its line's or its floor's purge takes it",
			columns: {
				oeeFloorShapeId: common.pkSequenced,
				oeeFloorId: tables.oeeFloors.columns.oeeFloorId+{ pkTable: "oee_floors", sk:null, updateable:false, i:1 },
				kind: common.types.varchar+{ length:8, updateable:false, i:2, comment:"Machine, Line, Zone, Wall, Aisle or Label.  Machine, Line and Zone are closed polygons of three points or more enclosing an area, Wall and Aisle open polylines of two or more not all one point, and a Label one point.  Not updateable, nor the two keys:  purge the shape and make it again." },
				oeeMachineId: tables.oeeMachines.columns.oeeMachineId+{ pkTable: "oee_machines", sk:null, nullable:true, updateable:false, i:3, comment:"A Machine shape's machine, standing and one the floor's line reaches when the shape is made, once on the floor;  null on every other kind.  A deleted machine keeps its shape, which the map leaves out until its restore, as it does one its line no longer reaches." },
				memberLineId: tables.oeeLines.columns.oeeLineId+{ pkTable: "oee_lines", name: "member_line_id", sk:null, nullable:true, updateable:false, i:4, comment:"A Line shape's line, standing and one the floor's line reaches other than itself when the shape is made, once on the floor;  null on every other kind." },
				points: common.types.text+{ i:5, comment:"The shape's points as json, [[x,y],…] in metres from the floor's top-left, each on or inside the floor.  A floor shrinks no further than its shapes." },
				label: common.types.varchar+{ length:256, nullable:true, i:6, comment:"A fixture's text, or a name that overrides the machine's or line's on the map." },
				sort: common.types.uint+{ default:0, i:7, comment:"The drawing order within its kind." }
			}
		},
		//Flows (docs/flows/spec.md *Flows*, *Context*, *Replay*).  A flow's create, update, delete, restore and purge are routed by
		//Gateway::CustomMutation, the hub's HubQL too, to ql/FlowMAwait, whose live side is src/flows.  The other three take no generic
		//mutation:  deployFlow, the host and a replay write them, and publish nothing.
		flows:{
			comment: "A flow:  a graph of nodes the gateway runs, deployed as versions (flow_versions)",
			purgeProc: "flow_purge", //its context, runs and versions go with it, in one transaction:  a purge that fails leaves the flow whole, to start again.
			columns: {
				flowId: common.pkSequenced,
				guid: common.types.guid+{ updateable:false, i:1, comment:"Generated when the flow is created (FlowMAwait), unique, and the criteria of the flow's own access row (spec *Rights*), which no later flow inherits, as a group's is.  QL reads and writes its text." },
				enabled: common.types.bit+{ default:true, i:2, comment:"Whether the flow runs:  an enabled flow starts with the gateway from its current version, and a change here starts it or stops it." },
				trace: common.types.varchar+{ length:8, nullable:true, i:3, comment:"The flow's trace level, off, counts, errors or hops (spec *Trace*).  Null takes the gateway's." },
				version: common.types.uint+{ nullable:true, insertable:false, updateable:false, i:4, comment:"The current version's number, a flow_versions row's:  written by deployFlow alone.  Null until the first deploy." }
			}+common.slugColumns+{
				slug: common.slugColumns.slug+{ updateable:false, comment:"The directory of the flow's trace under /gateway/flows/path, so it never changes:  purge the flow and create it again." }
			},
			naturalKeys: [common.valuesNK, ["slug"], ["guid"]]
		},
		flowVersions:{
			comment: "A deploy of a flow:  its graph, who deployed it and when.  Written by deployFlow alone.  No generic mutation, and no deleted",
			columns: {
				flowVersionId: common.pkSequenced,
				flowId: tables.flows.columns.flowId+{ pkTable: "flows", sk:null, updateable:false, i:1 },
				version: common.types.uint+{ updateable:false, i:2, comment:"Counting from one within the flow." },
				graph: common.types.text+{ updateable:false, i:3, comment:'The graph as json text, Node-RED\'s shape:  {"nodes":[{"id":"n1","type":"inject","name":"","x":0,"y":0,"props":{},"wires":[["n2"]]}]}.' },
				deployed: common.types.dateTime+{ updateable:false, i:4 },
				identityId: common.types.uint+{ updateable:false, i:5, personal:true, comment:"The deployer's identity as a value, the historian's identity rule:  never a key into the access schema, which a split gateway's database does not hold.  The flow runs under this identity's rights, checked again as they change." },
				userName: common.types.varchar+{ length:256, updateable:false, i:6, personal:true, comment:"The deployer's name as it was then." },
				comment: common.types.varchar+{ length:2048, nullable:true, updateable:false, i:7 }
			},
			naturalKeys: [["flow_id", "version"]],
			noMutation: "a version is written by deployFlow alone."
		},
		flowContexts:{
			comment: "A context value (spec *Context*):  a node's, a flow's or the gateway's own.  Written by the host as the flows set them.  No generic mutation, and no deleted",
			columns: {
				flowContextId: common.pkSequenced,
				flowId: tables.flows.columns.flowId+{ pkTable: "flows", sk:null, nullable:true, updateable:false, i:1, comment:"Null for the global scope, the gateway's." },
				nodeId: common.types.varchar+{ length:256, caseSensitive:true, updateable:false, i:2, comment:"The node's id in the graph;  empty for the flow's own scope, and for the global one." },
				name: common.types.varchar+{ length:256, caseSensitive:true, updateable:false, i:3, comment:"The key, case-sensitive as the flow's store is:  under a server's default collation count and Count were one row.  With the two before it, under mysql's 3072-byte key limit at four bytes a character." },
				value: common.types.text+{ i:4, comment:"The value as json text." }
			},
			naturalKeys: [["flow_id", "node_id", "name"]],
			noMutation: "the context is the flows' own, written as they set it, and setFlowContext's."
		},
		flowRuns:{
			comment: "A replay of a flow over its sources' history (spec *Replay*).  Written by the replay alone.  No generic mutation, and no deleted",
			columns: {
				flowRunId: common.pkSequenced,
				flowId: tables.flows.columns.flowId+{ pkTable: "flows", sk:null, updateable:false, i:1 },
				version: common.types.uint+{ updateable:false, i:2, comment:"The version replayed." },
				start: common.types.dateTime+{ updateable:false, i:3, comment:"The spec's from:  where the replay's range starts.  FROM is reserved, and column names are emitted unquoted." },
				finish: common.types.dateTime+{ updateable:false, i:4, comment:"The spec's to." },
				mode: common.types.varchar+{ length:8, updateable:false, i:5, comment:"dry or commit." },
				started: common.types.dateTime+{ updateable:false, i:6 },
				finished: common.types.dateTime+{ nullable:true, i:7, comment:"Null while the run is under way." },
				identityId: common.types.uint+{ updateable:false, i:8, personal:true, comment:"Who ran it, as a version's deployer is held." },
				userName: common.types.varchar+{ length:256, updateable:false, i:9, personal:true },
				status: common.types.varchar+{ length:2048, nullable:true, i:10, comment:"How the run ended;  null while it is under way." }
			},
			noMutation: "a run is a replay's to write."
		}
	},
	//The gateway's other two Authorize::Test gates (reviews/m2-closing.md #8).  `opcSessions` and `search` are QL *system*
	//tables - live state, nothing in the database - so no table declared their resource, ResourceSyncAwait created no row, and
	//Test() passes whatever it finds no active row for:  neither gate could be enforced from the product, and with
	//gateway/serverConnections enforced an ungranted user was still told who holds which credential on which connection.
	//Declared outright, as the OpcServer's nodeIds is, so both are created like serverConnections - shipped unenforced, there
	//for an admin to enforce on the Resources page.  Read is all either offers:  it is all either gate asks.
	resources:{
		sessions:{ ops:["Read"] }, //opcSessions{…}, and the opcSessions/opcConnections/connectionStatus grafts on serverConnections (OpcSessionsQLAwait)
		search:{ ops:["Read"] }, //search(…) - the navbar's node search (SearchQLAwait)
		endpoint:{ ops:["Read"] } //endpoint{…} - the gateway's own OPC UA endpoint, its Endpoint tab and a group's served nodes (EndpointQLAwait)
	}
}