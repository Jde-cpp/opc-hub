# Demo site spec

2026-10-21, drafted from a three-line ask: a demo site with two lines and five PLCs, reachable from anywhere, with a page that maps the factory floor and outlines each machine by its state, with its OEE. Nothing here is built. Open questions #1 to #11 were ruled 2026-10-21, each as recommended; #12, the name and the host, was ruled 2026-11-15: `opchub.trypoply.com` on a Vultr `vc2-2c-4gb` in New Jersey; the name became `demo.opcuahub.com` 2026-12-18. Its review's thirteen findings ([`demo-spec-review.md`](../../../reviews/demo-spec-review.md)) were ruled fix as recommended and folded in the same day, one of them into the OEE spec's *Live* as well. Its plan is [`plan.md`](plan.md) (2026-10-21), whose review ([`demo-plan-review.md`](../../../reviews/demo-plan-review.md)) was ruled fix as recommended and folded the same day, here where it touched the spec. Its issues are [#476](https://github.com/Jde-cpp/opc-hub/issues/476), the parent, and #477 to #487, one per plan phase.

## Overview

The product is easiest to judge running. The demo is one small plant, live, at a public name. It is a site with two lines, Bottling and Packing, and five machines, each behind a PLC of its own that speaks OPC UA. The hub's gateway connects to the five as it would to any server, the historian keeps their signals, and the OEE engine turns them into stops and figures. Anyone with a browser, anywhere, opens the site without an account, onto a map of the plant's floor. Each machine is drawn where it stands, outlined in the colour of its state, with its OEE for the shift inside it, and each line is drawn around its machines with the line's own figures.

Most of it is planned elsewhere, so the demo comes after those plans:

- The PLC is the emulator's server transport ([`../servers/plan.md`](../servers/plan.md) *Phase 6*, [#387](https://github.com/Jde-cpp/opc-hub/issues/387)).
- The counts, rejects and stops are its production mode ([`../oee/plan.md`](../oee/plan.md) *Phase 7*, [#407](https://github.com/Jde-cpp/opc-hub/issues/407)).
- The machines, lines, reasons, figures and live feed are the OEE spec's ([`../oee/spec.md`](../oee/spec.md)).
- The shifts are the calendar spec's ([`../calendar/spec.md`](../calendar/spec.md)).

This spec adds four things:

- **The floor map:** a product page, with its tables and its editor, that every site with OEE lines gets.
- **Guest sessions:** an install setting, off by default, under which a session nobody signed in to acts as a named user.
- **The public origin:** the site reaches the hub on the port it was served from, behind a TLS front.
- **The demo itself:** the machines' nodeset, the five PLCs' settings, the deployment, the seed that builds the plant's rows, and the operations that keep it running.

The hub has little today for a public site:

- **One port.** It serves the site and both sockets on 1967, TLS or plain on that one port ([`ServerImpl.cpp:252`](../../libs/web/server/ServerImpl.cpp#L252)).
- **Its own certificate.** It uses a self-signed certificate it manages, or a pair it is given ([`install/args.libsonnet:48`](../../apps/OpcHub/config/args/install/args.libsonnet#L48)).
- **A fixed port in the page.** The page calls the hub on 1967 whatever port it came from ([`environments/environment.ts:6`](../../web/opc/site/environments/environment.ts#L6)).
- **No limits.** Nothing limits requests or connections.
- **No guest.** Every resource ships unenforced, so a table's reads and edits pass anyone ([`ResourceLoadAwait.cpp:107`](../../libs/access/src/awaits/ResourceLoadAwait.cpp#L107)), the history edits apart, which refuse until enforced. Once a resource is enforced, an anonymous session is refused it ([`Authorize.cpp:178`](../../libs/access/src/Authorize.cpp#L178)).
- **No rights on sign-in.** A user who signs in with Google is enrolled with no rights at all ([`Authorize.cpp:582`](../../libs/access/src/Authorize.cpp#L582)).

The design closes each of these for the demo without changing what an install that sets nothing gets.

Line numbers cite main at `02a75119`, re-anchored 2026-12-28 ([#652](https://github.com/Jde-cpp/opc-hub/issues/652)); a line that is gone links its file alone. It was drafted on `af6ea641`, main with the web and OpcServer refactors merged, as the Open Protocol spec was.

## Requirements

| Area | Requirement | From |
| --- | --- | --- |
| Plant | One site and two lines. Bottling has a Filler, a Capper and a Labeler; Packing has a Case packer and a Palletizer. | the ask |
| PLCs | Five OPC UA servers, one per machine, each with its own endpoint, certificate and applicationUri. The gateway has one connection to each. | the ask, *Open questions* #1 |
| Signals | Each machine has a run status, a total count, a reject count, a reason code and a speed. Every session can read them and none can write them. | this spec, *Open questions* #2 |
| Production | Counts at each machine's cycle and rejects. Stops of every OEE kind: unplanned with a code, planned, excluded, small and uncoded. Slow periods. Random stops, not on a fixed period. | OEE spec *Emulator* |
| Tools | Four torque tools, each an Atlas Copco tightening station on Open Protocol behind a connection of its own, with its results kept. On no line and no floor, with no OEE. | the owner, 2026-12-10 |
| OEE | Five machines over five historian groups, the two lines and the site, one reasons list, and a shift calendar every day. | OEE spec, calendar spec, *Open questions* #9 |
| Floor map | A page for every line that has a floor. Each machine is an outline coloured by its state, with its OEE, availability, performance, quality and state inside. Each line is an outline with its figures. The page is live, links through to the OEE pages, works on a phone, and needs no add-on. | the ask, *Open questions* #4, #5 |
| Floor editing | An editor places a line's machines and draws fixtures. A floor exports to json and imports from it. | this spec |
| Reach | The site is at a public name over HTTPS on 443, with its sockets, from anywhere. It needs no VPN and no client install. | the ask, *Open questions* #6 |
| Visitors | No sign-in. A visitor reads the plant and changes nothing. A visitor's reads of users, sessions and logs are refused. | this spec, *Open questions* #3 |
| Limits | Request and connection limits per address in front of the hub. The hub's own read and body limits still apply; its session count is bounded by `http.timeout` times the rate the front allows, not by the front. | this spec |
| Opening | The name is published after a week's soak. Before the box first deploys, every open security advisory a caller can reach without a login is closed, since the name is public from its first certificate. | this spec |
| Operations | Units restart on failure. A seed builds the plant from an empty database. Old history is removed on a schedule. A smoke test runs after every deploy, and an outside check watches the site. | this spec, *Open questions* #7, #8 |

## Design

```mermaid
flowchart LR
    V[Visitors<br/>any browser, anywhere] -->|HTTPS and WSS on 443| N[nginx<br/>TLS, limits, headers]
    N -->|HTTP on 127.0.0.1:1967| H[Hub<br/>AppServer + gateway<br/>site, app socket, /opc]
    H -->|opc.tcp, loopback| B
    H -->|opc.tcp, loopback| P
    subgraph B[Bottling]
        P1[PLC 1 Filler<br/>4842] --- P2[PLC 2 Capper<br/>4843] --- P3[PLC 3 Labeler<br/>4844]
    end
    subgraph P[Packing]
        P4[PLC 4 Case packer<br/>4845] --- P5[PLC 5 Palletizer<br/>4846]
    end
    H --> HIST[(historian files)]
    H --> DB[(sqlite)]
```

**The plant.** There is one site, `plant`, at the Site level. It holds two lines, `bottling` and `packing`, at the Line level (OEE spec *Lines*). Each machine is in one line and sits behind its own PLC on its own port:

| PLC | Port | Machine | Line | Ideal cycle | Rejects | Stops and slow periods |
| --- | --- | --- | --- | --- | --- | --- |
| 1 | 4842 | Filler | Bottling | 1 s a bottle | 1 % | Jam: random, about every 21 minutes, for 2 to 6 minutes. Small stops: about every 5 minutes, for 20 to 90 s. Changeover: at each shift's start, for 20 minutes. |
| 2 | 4843 | Capper | Bottling | 1 s a bottle | 0.5 % | Fault: random, about every 23 minutes, for 5 to 12 minutes. A slow hour each shift at about 70 % speed, two hours in. |
| 3 | 4844 | Labeler | Bottling | 1 s a bottle | 3 % | Jam: random, about every 20 minutes, for 2 to 5 minutes. A stop with no code about every hour, for 3 to 10 minutes. Small stops: about every 5 minutes, for 15 to 60 s. |
| 4 | 4845 | Case packer | Packing | 24 s a case of 24 | 0.2 % | Starved: random, about every 20 minutes, for 3 to 10 minutes. |
| 5 | 4846 | Palletizer | Packing | 60 s a layer | 0 | Starved: random, about every 19 minutes, for 3 to 8 minutes. Cleaning: at the day shift's start, for 30 minutes. No orders: an hour a day. |

The stops are the soak's, tuned on the box on 2026-12-01 toward an OEE of 60 to 85 percent a shift. Over the 57 shifts to 2026-12-20, the machines read 66 to 76 percent whole, with 12 of their 285 shifts outside the band, and Bottling and Packing read 68 and 76, none of their shifts outside it.

The reasons are the gateway's single list (OEE spec *Reasons and codings*):

- **Unplanned:** Jam 1, Starved 2 and Fault 3.
- **Planned:** Changeover 10 and Cleaning 11.
- **Excluded:** No orders 20.

A stop whose code is 0 is uncoded. The demo leaves it uncoded, since visitors code nothing, so the Uncoded badge is always somewhere on the floor. The soak tunes the numbers in the table so that each machine reads an OEE between about 60 and 85 percent and the two lines differ.

**The PLCs.** Each PLC is a `Jde.Opc.PlcEmulator` process on `-transport=server` (servers plan *Phase 6*). In that mode it runs the PLC server alone, on the server library's security, logging its sessions in through the hub, with no PubSub writer and no session on an OpcServer. There is one process per PLC (*Open questions* #1). Each has an overlay of the emulator's settings ([`Opc.PlcEmulator.jsonnet:59`](../../apps/OpcServer/emulator/config/Opc.PlcEmulator.jsonnet#L59)) under `apps/OpcServer/emulator/config/demo/`, over an installed config of its own, `Opc.PlcEmulator.Install.jsonnet`, which reads no ext var, since the dev config's are bound only under `-tests`, and which sets:

- `plc.port`, 4842 to 4846, and `plc.address`, loopback, since only the gateway on the same box dials them. 4842 is the emulator's port once servers plan 0.1 moves it ([#378](https://github.com/Jde-cpp/opc-hub/issues/378)).
- `applicationUri`, `urn:jde:demo:plc<N>`, and the channel certificate's SAN with it.
- Its own `ssl.productName`, `PlcEmulator.plc<N>` on the login's `ssl` block under `http` and `PlcEmulator.plc<N>.opc` on the channel's under `emulator`, and a `commonName` beside each, `plc<N>` and `plc<N>.opc`: `productName` chooses the directory ([`CryptoSettings.cpp:41`](../../libs/fwk/src/crypto/CryptoSettings.cpp#L41)) and the CN defaults to the process's name ([`:11`](../../libs/fwk/src/crypto/CryptoSettings.cpp#L11)), so each PLC has its own login and channel certificates, in two directories, made once by `-createCert`, and its own hub user, enrolled from the CN at its first login.
- `plc.nodeset`, the demo's nodeset.
- One device, `Machine`, with its tags.

`Opc.Hub.Demo.jsonnet` lists the five login directories in `access.trustedCertDirs`, the AppServer's enrollment anchors, which the install sets to the OpcServer's alone ([`install/args.libsonnet:31`](../../apps/OpcHub/config/args/install/args.libsonnet#L31)), and the five channel directories in `gateway.trustedCertDirs`, no directory in both, so the hub enrolls each PLC's user and the collector trusts each PLC's channel; each PLC trusts the gateway's through its own `trustedCertDirs`. A PLC that cannot log in validates no session, the collector's included, so the certificates are made before the PLC units start (*Seed and operations*). The OpcServer, the bundled first connection, is not run: the demo's servers are its five PLCs, and the OpcServer's unit, which ships disabled ([`README.md:120`](../../apps/OpcHub/setup/linux/README.md#L120)), stays so, and the seed purges its connection row.

**The machines' signals.** `demo.NodeSet2.xml` sits beside the pumps' nodeset ([`pumps.NodeSet2.xml:120`](../../apps/OpcServer/config/nodesets/pumps.NodeSet2.xml#L120)). It declares a `MachineType` with these variables:

- `status`, a Boolean, true while the machine runs.
- `totalCount` and `rejectCount`, UInt32.
- `reasonCode`, Int32.
- `speed`, a Double in units a minute, with an `EURange`.

It also declares one `Machine` object of that type under Objects, its five variables declared under it since NodeSet2 does not instantiate a type ([`pumps.NodeSet2.xml:9`](../../apps/OpcServer/config/nodesets/pumps.NodeSet2.xml#L9)), which every PLC loads. So a node's id is the same on all five PLCs, and one template resolves on each.

Every variable has `AccessLevel` 1, CurrentRead alone. The emulator writes its own nodes inside the server, which `AccessLevel` does not stop. No session can write one, a visitor's through the node browser included, whatever the server's access callback would allow.

The pumps keep the OEE spec's role as the rig for the suite and the dev box (its *Open questions* #11); this nodeset is the demo's (*Open questions* #2).

**Production.** The OEE plan's `production` mode drives `totalCount` and `rejectCount` from `status`. Its device-level `stops` list, `{every, for, code}`, holds `status` off and sets `reasonCode` ([`../oee/plan.md`](../oee/plan.md) *Phase 7*). A demo that repeats the same stop every 40 minutes looks scripted, so this spec adds two stop shapes and a slow-period list:

- **`{mean, min, max, code}`:** a random stop. Its start follows an exponential gap whose mean is `mean`, and its length is uniform between `min` and `max`. Each device gets a random engine of its own, a `std::mt19937_64` seeded from a new device key, `seed`, else from the start time, so the suite can fix it; the emulator's `Math::BitGen()` is seeded from the OS per thread ([`mathUtils.h:21`](../../include/jde/fwk/utils/mathUtils.h#L21)) and cannot be, and a seeded `absl::BitGen` is salted per process, so it repeats within one run only.
- **`{at, for, code}`:** a stop at a time of day, in the zone a new emulator key, `zone`, names, an IANA name, the calendar's, for a changeover or a cleaning at a shift's start.
- **`slow`:** a list with the same three shapes, each entry with a `factor` that stretches the cycle. It is a performance loss with no stop.

`speed` lags as the existing `follow` mode lags ([`Signals.cpp:82`](../../apps/OpcServer/emulator/Signals.cpp#L82)), whose target is `ratedRpm` or 0 by the device's command; here the target is the production mode's current rate, the cycle under the `slow` factor, or 0 in a stop. The production mode writes `reasonCode` 0 when a stop ends and the stop's code when one begins, since the engine takes a stop's code from the value held at its start or the first non-zero value before its end (OEE spec *Stops*), and a code left standing would label the next uncoded or small stop with it; a stop with code 0 so leaves `reasonCode` 0, an uncoded stop. Each machine's settings are in its overlay, so the soak tunes the figures without a build.

**The plant's rows.** The seed (*Seed and operations*) makes these through the hub's GraphQL:

- First, `owner` for the seed's own certificate user, enrolled by its first login: an enrolled user has no role ([`Authorize.cpp:582`](../../libs/access/src/Authorize.cpp#L582)) and the hub leaves the first grant to the first user ([`README.md:272`](../../apps/OpcHub/README.md#L272)), so without it the last step below would lock the seed out with everyone else. Every later step runs as that user, and so does the admin.
- Five `server_connections`, each named for its PLC's machine, `filler` to `palletizer`.
- One template over `Machine`'s five variables, and a group from it for each connection, `filler` to `palletizer`. The counters' thresholds store every change, as the OEE spec asks of a count member (*Machines*).
- The reasons.
- An AppServer calendar, `plant`, in the plant's zone, `America/New_York` in the shipped seed. It has three eight-hour shifts from 06:00 every day, each with a 30-minute break (*Open questions* #9).
- The five machines. Each has its group; its signals, State `status`, Total `totalCount`, Reject `rejectCount` and Reason `reasonCode`; its ideal cycle; `small_stop` of two minutes; the default interval; and the calendar.
- The site and its two lines, each on the `plant` calendar: a line without one keeps the UTC day for its shift (OEE spec *Lines*), and the floor's header would show that day as the shift.
- The floor (*The floor*).
- The guest user and its role (*Guests*), and a `demo-plc` role with Read on `access.users` for the five PLC users: each PLC resolves the collector's certificate by a `users` query run as its own user ([`UAAccess.cpp:238`](../../libs/opc/server/src/UAAccess.cpp#L238)), which an enforced table refuses without it. The role also holds Create on `app.registration`, which each PLC's registration with the hub takes once it is enforced. The users exist from each PLC's first login, so the seed waits for them.
- Last, every resource enforced.

The gateway runs with its `hist` and `oee` blocks from an overlay, `Opc.Hub.Demo.jsonnet`, which imports the installed settings. The overlay, with an args dir of its own, `args/demo`, also sets the loopback address, `access.guest`, `http.trustedProxies` and an `http.timeout` of an hour (*The public origin*), and the five PLCs' certificate directories in `access.trustedCertDirs` and `gateway.trustedCertDirs` (*The PLCs*). The gateway's `flows` block comes with the installed settings too, as shipped, for the demo's flow (*The flow*). The overlay hid it until 2026-12-10, while the demo ran none.

**The tools.** Four torque tools stand beside the plant, each an Atlas Copco Power Focus 6000's tightening station on Open Protocol ([`../open-protocol/spec.md`](../open-protocol/spec.md)). They show the gateway's second kind of connection.

They are no machines: on no line, on no floor and in no OEE figure (the owner, 2026-12-10).

- **Emulated in PLC 1 to 4's processes.** The emulator holds one tightening station a process (Open Protocol spec *Emulator*), so tool N is PLC N's station, on loopback's 4544+N. PLC 5 has none. No unit, certificate or trust list is added.
- **Each its own.** A station names itself: the controller `PF6000 tool N`, station N, `Torque tool N`, a tool serial number and a VIN a batch. Each result carries a torque and an angle about its parameter set's targets.
- **The figures** are a table in `demo.libsonnet`. They are not in `plc<N>.jsonnet`, which the box's owner tunes and an upgrade keeps.
- **The rows.** The seed makes each tool a `server_connections` row of kind `open-protocol`, `tool1` to `tool4`, at `open-protocol://127.0.0.1:4545` to `:4548`, and a group of its own.
- **No template.** A driver connection's namespace is its own, `urn:jde:<slug>:open-protocol`, so no template's paths serve two. Each member is made by its node: `Result.TighteningId`, `Torque`, `Angle`, `Status`, `TorqueStatus`, `AngleStatus`, `Pset`, `BatchCounter` and `Vin`, and `Counters.Total`, `Ok` and `Nok`. `TighteningId` and `Counters.Total` are stored at every result, and the others when they change: a value equal to the last result's is no data change (Open Protocol spec *Groups, history and the endpoint*). While the flow runs, `Status` and `Torque` are stored at every result too (*The flow*).
- **No time zone on the row.** The station stamps a result in its process's zone, which on one box is the gateway's own.
- **Nobody sends a command.** A command takes Execute on an enforced group's row (Open Protocol spec *Commands*), and the seed enforces no group's. A visitor's and the owner's `DisableTool` are refused alike, and each tool runs its first set.
- **Around the clock.** A station has no stops and no calendar: a rundown every cycle, through the plant's breaks.
- **A PLC's restart** starts its station's tightening ids again at 1, which the driver counts once in `_Op.LostResults`.
- **A tool's node browser** takes open62541's 100 sessions, the collector's among them. The driver's server has no limit to raise, where a PLC's has 200.

| Tool | First set | Torque, Nm | Angle, degrees | Batch | A rundown every | NOK |
| --- | --- | --- | --- | --- | --- | --- |
| 1 | M6 cover | 10, 9 to 11 | 45, 35 to 55 | 4 | 8 s | 3 % |
| 2 | M8 flange | 25, 23 to 27 | 60, 45 to 75 | 4 | 10 s | 2 % |
| 3 | M10 bracket | 48, 45 to 51 | 90, 70 to 110 | 6 | 12 s | 4 % |
| 4 | M12 hub | 85, 80 to 90 | 120, 95 to 145 | 8 | 15 s | 5 % |

Each tool has a second set, which no result names while nobody selects it.

**The flow.** One flow runs on the demo, `tool-quality`, *Torque tool quality* (the owner, 2026-12-10). It shows the gateway's flows ([`../flows/spec.md`](../flows/spec.md)) at work over the tools, which have no figure of their own.

- **What it reads.** Each tool's `Result.Status` and `Result.Torque`, an `opc in` each, eight in all. A value equal to the last is no data change, so each asks for the `statusValueTimestamp` trigger, and every result is a message.
- **The NOK rate.** A Function node makes a status 1 for NOK and 0 for OK, with the tool's slug as its topic. A sliding `window` holds each tool's last 50. A second Function, `percent`, makes the window's mean a percent to a tenth, once the window is full. A `switch` by tool writes `tool1NokRate` to `tool4NokRate`.
- **`percent` is built from blocks** ([#777](https://github.com/Jde-cpp/opc-hub/issues/777)), the one node that shows the block editor (flows spec *The Function node*). The other three Function nodes are typed. Its 12 percent test is an `if` with an `else`, each arm setting `msg.over`, so the blocks a message passed differ by message: two before the window is full, and five after, by one arm or the other.
- **The mean torque.** The same shape over the torques: each tool's last 20, their mean to a hundredth of a Nm, written as `tool1TorqueMean` to `tool4TorqueMean` from the first result.
- **The alert.** A `filter` passes a rate as it crosses 12 percent, either way, and a `log` node writes a line as it rises above. The line is at Information: the journal takes Warning and above, and is what went wrong with the box, not with a tool.
- **The variables** are the flow server's, the gateway's own UA server on loopback's 4860 (flows spec *Derived variables*). Its connection, `flow-server`, of kind `flow`, is the gateway's to make at its start. The seed makes a group over the eight, `tool-quality`, so each trends as a PLC's value does.
- **The file.** The graph is `flow.json` beside the seed, the editor's Export. The seed creates the flow and deploys it where it has no version. One with a version is the editor's, and kept, as a floor with shapes is.
- **Whose rights.** The flow runs under its deployer's, the seed's user, an owner (flows spec *Rights*).
- **A visitor reads it.** `visitor` holds Read on the flows' four tables: the canvas, the live activity, the trace and the versions. An edit, a deploy, an inject, a context value and a replay take Update, and are refused. Who deployed a version or ran a replay reads as null (*Guests*).
- **The editor's actions are greyed for a visitor,** each saying which right it lacks, and the Access tab is hidden ([#760](https://github.com/Jde-cpp/opc-hub/issues/760)). The page only shows it: the server is what refuses each.
- **A visitor opens `percent`'s blocks** two ways. On the Editor tab the node's form has **View blocks**, the workspace read-only with none lit. On the History tab a message's record at the node has **blocks passed**, the same workspace with that message's path lit: the trace is at `hops`, which records it. The flow's description names the node, since the canvas doesn't mark one built from blocks.
- **A shared item.** A flow and the collector share one monitored item a node, the stricter parameters winning (flows spec *Sources*). So while the flow runs, a tool's group stores `Status` and `Torque` at every result.
- **The trace** keeps every hop, the `flows` block's default level, for the seven days before today's and 1 GiB at most, which the demo's overlay sets in place of the block's thirty days and 10 GiB (the owner, 2026-12-10). It grows by some 82 MB a day, so some 0.66 GB over the eight day files kept. A replay's trace is written into the days it replays, so a run over older days loses its trace at the next roll, a midnight or a start, and stays listed with none. The history keeps its 90 days, the flow's group with the others (*Seed and operations*), where the log's archive is too.
- **A guest's trace reads.** `flowTrace`, `flowCounts` and `flowMessage` each decode a range of the trace's day files, on the gateway's two `flowReads` threads. nginx counts a visitor's requests, not what each costs, so a guest's wide range holds other visitors' History and Activity reads behind it. Nothing caps a guest's range: what bounds it is the trace's retention, the eight day files kept, and a replay's older days until the next roll.
- **A reset** removes the flows' traces with the history. A trace's directory is its flow's slug, and the seed's flow would take up the one before it.

**The floor.** A floor belongs to a line (*Open questions* #4). It is stored in two tables.

`oee_floors`:

- `oee_line_id`, a foreign key with a unique index, so a line has at most one floor.
- `width` and `height`, in metres.
- `grid`, in metres: the editor's snap, half a metre by default.
- `version`, up by one with each write of the floor's size or of a shape, null until the first; the gateway's alone to write.

`oee_floor_shapes`:

- `oee_floor_id`.
- `kind`: Machine, Line, Zone, Wall, Aisle or Label.
- `oee_machine_id` for a Machine shape, or `member_line_id` for a Line shape. The other four kinds, the fixtures, set neither.
- `points`, a json list of `[x, y]` in metres from the floor's top-left.
- `label`, a fixture's text, or a name that overrides the machine's or line's on the map.
- `sort`, the drawing order within its kind.

`OeeMAwait` claims the two tables' mutations, as it claims the lines' (OEE spec *Reads*), and enforces these rules:

- A mutation that names `floorVersion`, the floor's `version` as its caller read it, is refused, a 409, where the floor has been written since. A floor's create takes none.
- A Machine shape names a machine the floor's line reaches. A Line shape names a line the floor's line reaches, other than itself. Each appears at most once on a floor.
- Machine, Line and Zone shapes are closed polygons of three or more points. Wall and Aisle are open polylines of two or more points. A Label is one point. Every point is on or inside the floor.
- Purging a machine or a line takes its shapes. Purging the floor's own line takes the floor.
- A deleted machine keeps its shape, which the map leaves out until the machine is restored or purged.

The tables are read through the generic table queries and gated as tables are. The figures on the map come from the OEE feed, gated per machine (*Live*). The demo's floor is a 40 by 20 metre hall, the site's: Bottling along the north wall, Packing along the south, an aisle between them, the dock at the east end, and each line a shape of its own with room above its machines for its name and figures, which a box drawn around the machines would lay over the first of them. A start of its export:

```json
{ "width": 40, "height": 20, "grid": 0.5, "shapes": [
	{ "kind": "Wall", "points": [[0,0],[40,0],[40,20],[0,20],[0,0]] },
	{ "kind": "Aisle", "points": [[0,10],[40,10]] },
	{ "kind": "Machine", "machine": "filler", "points": [[3,3],[9,3],[9,7],[3,7]] },
	{ "kind": "Zone", "label": "Conveyor", "points": [[9,4.5],[13,4.5],[13,5.5],[9,5.5]] },
	{ "kind": "Machine", "machine": "capper", "points": [[13,3],[17,3],[17,7],[13,7]] },
	{ "kind": "Label", "label": "Dock", "points": [[38,15]] }
]}
```

**Drawing.** The page is `apps/gateways/<instance>/lines/<slug>/floor`, beside the line's OEE page, with its loader in [`opc-pages.ts:3`](../../web/opc/control/src/lib/pages/opc-pages.ts#L3). The line's OEE page and its dashboard tile link to the floor when the line has one.

The map is an SVG whose viewBox is the floor in metres, fitted to the page. Wheel and pinch zoom, drag pans, and a Fit button resets the view. It draws, bottom to top: zones as a light fill with their label, aisles as dashed floor markings, walls as thick lines, the line shapes, the machine shapes, and the labels.

A line with no shape of its own is drawn as the box around its machines' shapes, half a grid out. A floor needs line shapes only where those boxes would overlap, or where a line's name and figures want room clear of its machines: the box's text starts at its corner, over the first machine.

Each machine shape is drawn in three parts:

- **Outline:** the colour of its state, at a fixed screen width whatever the zoom, over a neutral fill.
- **Figures:** its name, its OEE for the shift in large type, and its availability, performance and quality in small type.
- **State line:** for example Running 1 h 12 m, Jam 4 m, Uncoded 2 m, Not planned, or No data.

A shape too small at the current zoom to hold all of it keeps the name and the OEE.

Each line shape is a dashed outline whose colour follows the line's machines: all running, some stopped, or all stopped. It carries the line's name, its OEE and a count, such as 2 of 3 running.

Above the map is a header with:

- the floor's line, with its name and level;
- the current shift and the time left in it, from the floor's line's status, or "no calendar" where the line has none;
- the plant's local time and zone, the floor's line's calendar's, read with the floor, or UTC for a line with none, so a visitor in another zone reads the shift right;
- the line's figures;
- a legend.

| State | From `OeeStatus` | Outline | State line |
| --- | --- | --- | --- |
| Running | running | the running colour, solid | Running, and since when |
| Stopped | stopped, with the stop's resolved reason | the reason's category colour, or the uncoded colour, solid | the reason or Uncoded, and since when |
| Short stop | stopped, the stop's `small` still true | the small-stop colour, solid | Stopped, and since when; the colour turns to the reason's once the stop passes the threshold |
| Unknown | unknown | grey, dashed | No data, and since when |
| Not planned | `planned` false | neutral, solid | Not planned |
| No access | the subscription was refused | neutral, dotted | No access |

`planned` is read first, Not planned outranking every row but No access, then the state. The colours are the Gantt chart's (OEE spec *The Gantt chart*): one set of tokens, light and dark, so the floor and the chart agree. The state is also carried by the text and the stroke's dash, never by colour alone.

Hovering, focusing or tapping a machine opens a side panel. It shows the shift's figures with the loss split, the stop in progress with its reason and start, and the time of the last count. It links to the machine's OEE page, its group's trend, and its PLC's `Machine` node in the browser. On a line, the panel shows the line's figures and links to its OEE page.

Shapes are focusable in drawing order. Each has an accessible name that states the machine, its state and its OEE.

Below 600 px wide, the page offers a list view: the dashboard's tiles for the same machines and lines, in the floor's order.

The map is SVG the page draws itself, so it loads no Highcharts. The help topic is `floor.md`, beside `gateways.md`.

**Live.** The page subscribes over the gateway's socket, as the dashboard does (OEE plan *Phase 6c*):

- `OeeSubscribe{machine}` for each Machine shape.
- `{line}` for each Line shape and each boxed line.
- `{line}` for the floor's own line.

It draws from `OeeStatus` alone and runs no read on a timer. For that the push carries two fields the OEE spec's *Live* first lacked, folded into it and into its plan's Phase 5 ([#403](https://github.com/Jde-cpp/opc-hub/issues/403)) with this spec: `planned`, whether the instant is inside the machine's planned time, since a shift's break is not planned and the shift fields alone cannot say so, and `small` on the stop in progress, as `oeeStops`' rows carry it, since `small_stop` is a machine column the page would otherwise have to read. The page ticks the "since" text each second. On the demo's floor that is eight subscriptions a visitor.

A machine's push costs nothing, since the engine keeps the shift's sums (OEE spec *Live*). A line's push is a read over its machines' rows, and the OEE plan reads it once per subscription (*Phase 8*). A hundred visitors on the floor would then read each line's rows a hundred times for every change. This spec asks *Phase 8* ([#408](https://github.com/Jde-cpp/opc-hub/issues/408)) to compute a line's status once per change and send it to every subscription of that line, a change to fold into that plan.

A subscription refused because Read on a machine's group is withheld draws that shape No access. A line's subscription is refused when any machine it reaches is refused (OEE spec *Open questions* #14).

**Editing.** A user with Update on `oee_floor_shapes` sees an Edit button; Save's creates and purges need Create and Purge on it, and a new floor Create on `oee_floors`, and without them Save is greyed with the reason. Edit mode gives:

- the floor's size and grid;
- a side list of the machines and lines the floor's line reaches that have no shape yet. Dragging one onto the floor places a rectangle of a default size;
- a palette of the four fixtures;
- select, move, resize by handles, and rotate by 90°;
- add or move a vertex, for a shape that is not a rectangle;
- delete;
- snap to the grid.

Save writes the changed rows as one batch of generic mutations, whole or not at all, and Cancel drops them. A save names the floor's `version` as it was read, and one of a floor written since is refused, a 409. The editor then reads the rows again, keeping the other user's changes to what this edit left alone, and the next Save writes what is left (#666).

Export writes the floor and its shapes as the json above, naming machines and lines by slug. Import reads the same json into an empty floor; the seed builds the demo's floor this way.

**Guests.** `access:{ guest:: null }` is a new hidden option. It names a user by slug, the natural key, since a login name is unique only with its provider ([`access-meta.jsonnet:46`](../../libs/access/config/access-meta.jsonnet#L46)). While it is set, a session minted for a caller with no login takes that user. A slug that names no user yet is a Warning and no guest until a user of that slug is created or restored, which the access listener hears, so the seed may create the guest after the hub has started. Every HTTP caller is given a session today ([`AppServer/src/HttpRequestAwait.cpp:39`](../../apps/AppServer/src/HttpRequestAwait.cpp#L39)), and this setting gives the anonymous ones a user.

Everything that follows a session is then the guest's, with no special case of its own: the rights, the app socket and `/opc` bound to the session, and the issued token the gateway presents to a PLC for the node browser. A sign-in replaces the guest, as it replaces an anonymous session today. Two readers of "has a user", `/serverSettings`' `active` ([`ServerImpl.cpp:185`](../../libs/web/server/ServerImpl.cpp#L185)) and `/opcGateways`' full answer ([`HttpRequestAwait.cpp:39`](../../apps/AppServer/src/HttpRequestAwait.cpp#L39)), now say yes for a guest, so the site's header shows a guest as Guest, with the sign-in link beside it as an anonymous session has it, which a page offering no sign-in hides with `config.json`'s `login` (*The public origin*). A guest's session is marked as one, since its user is every visitor's: what asks whether someone signed in, or whose a session is, reads the mark, so a visitor neither reads nor ends another's session as its own, writes no profile, and an OPC sign-in from its page mints a session of its own.

The guest's rights are its roles'. The seed puts it in a `visitor` role made for the demo, not the shipped `viewer`. `viewer` reads the access schema's users and the app's and gateway's sessions ([`release.roles:2`](../../libs/access/config/release.roles#L2)), which on a public site would expose names, addresses and other visitors' IP addresses. `visitor` reads what the pages read with every resource enforced: the gateway's `serverConnections`, which every web-session connect and `/opc` subscribe checks ([`ConnectAwait.cpp:94`](../../apps/OpcGateway/src/async/ConnectAwait.cpp#L94)), `histTemplates`, `histGroups` and their nodes with their history, the OEE tables and the floor's, the flows' four tables (*The flow*), the app schema's `connections`, which the route's instance lookup reads ([`app-service.ts:79`](../../web/framework/control/src/lib/services/app/app-service.ts#L79)) and which no resource gates, so the seed skips it by name, and the calendar tables, and nothing else; the list is what the suite's guest case needs to walk the floor, the OEE pages, a group's trend and the browser, and it grows only there. The shipped `viewer` lacks the historian's four tables, `histTemplates`, `histTemplateNodes`, `histGroups` and `histGroupNodes` ([`release.roles`](../../libs/access/config/release.roles)), a gap of its own to close.

**A person's name.** What `visitor` reads holds a few: who deployed a flow's version or ran its replay, `flowVersions` and `flowRuns`, who coded a stop, and who edited a history value. A guest's session reads each as null, and is refused a filter, a group or a sort by one, 403 (#725). A column of a person's is `personal` in its table's meta, which the generic select reads ([`TableQL.cpp`](../../libs/ql/src/TableQL.cpp) `ToGuestMask`); the OEE reads, the history reads and a group's live history pushes, which build their answers by hand, null `userName` and an edit's `user` themselves. A name inside a flow's message, such as a history node's modification, is the message's, and the trace keeps it.

A known user reads of `connections` what that lookup asks, the row's id, the instance's and its names, and `deleted:null`, the live rows. The rest, a process's host, pid, start, a past run's end and live status, and the hosts' own rows, take Read on `app.instances`, which `visitor` does not hold ([`AppServerQL.cpp`](../../apps/AppServer/src/ql/AppServerQL.cpp) `CustomQuery`). So do a top-level `status`'s memory, start and uptime, its zone any user's ([`AppQL.cpp`](../../libs/app/shared/AppQL.cpp) `StatusQuery`), and `/opcGateways`' pid and start, the guest getting discovery's fields alone ([`HttpRequestAwait.cpp`](../../apps/AppServer/src/HttpRequestAwait.cpp)).

A reader of `serverConnections` reads each row and whether it is up, its status' name. Its sessions, its clients, the caller's own client and the last connect's error take Read on `gateway.sessions` as well, which `visitor` does not hold ([`OpcSessionsQLAwait.cpp`](../../apps/OpcGateway/src/ql/OpcSessionsQLAwait.cpp)). Without it the two counts read null, so the gateway page's Connections list shows those two columns blank. The caller's client and the error are refused, their null already saying there is none, so a connection's page reads its client by a query of its own. A connection's certificates are its row's.

With every resource enforced, nothing a guest can call writes:

- The seed un-deletes each resource's row, which is what enforcing means ([`Authorize.cpp:95`](../../libs/access/src/Authorize.cpp#L95)).
- The history edits need a grant on an enforced resource ([#237](https://github.com/Jde-cpp/opc-hub/issues/237)).
- `codeOee`, which passes while its resource is unenforced (OEE spec *Open questions* #7), meets an enforced table.
- A flow's edits, its deploy, an inject, a context value and a replay take Update on the flow, which the visitor's Read is not.
- A resource the visitor's role is not granted is closed to the guest, and stays so across a restart. The seed's user and the admin are in `owner`, the shipped role that holds every right on every resource.

The hub's Google client id ([`install/args.libsonnet:43`](../../apps/OpcHub/config/args/install/args.libsonnet#L43)) is one registered for the origin `http://localhost:1967` alone, so a sign-in works through an SSH tunnel to the loopback hub and nowhere else, and the public page hides its button under `config.json`'s `login` (*The public origin*); the certificate login is the app client's, not a browser's. The admin signs in that way, a Google user the seed's `grant <email>` makes `owner` after its first sign-in, while the seed itself logs in as a certificate user of its own, `demo-seed` (*Seed and operations*), and the floor's Edit button is theirs. An install that leaves `guest` unset is unchanged.

**The public origin.** Two changes to the site, both useful to any install behind a front.

The first: the site reads `config.json` beside `index.html` before its services start, and falls back to the build's environment when the file is absent. It takes the file only from a 200 with a JSON content type and a body that parses; anything else is absent, with one console line: a 404 from the hub's static site ([`StaticSite.cpp:71`](../../libs/web/server/StaticSite.cpp#L71)), or the page that `nginx-opchub.conf`'s `try_files` answers for a missing file ([`nginx-opchub.conf:18`](../../apps/OpcHub/setup/linux/nginx-opchub.conf#L18)), to which that file gains `location = /config.json { try_files $uri =404; }`. It has six keys:

- `applicationServer.port`, where null means the page's own port. It applies to every instance of the hub's own process, which the hub's registry advertises on an empty or loopback host at the hub's listener port, not to the AppServer alone, and not to another process on the box at a port of its own: `/opcGateways` names the gateway as `localhost` on the listener's port ([`hubStartup.cpp:59`](../../apps/OpcHub/src/hubStartup.cpp#L59)), and the page rewrites the host to its own and, today, keeps the port ([`app-service-types.ts:28`](../../web/framework/control/src/lib/services/app/app-service-types.ts#L28)), so the floor's `/opc` would otherwise dial 1967 whatever port the page came from; `resolveInstance` takes the page's port as it takes the page's host, and an instance on another host, a split gateway, keeps its own.
- `home`, a route the empty path redirects to in place of the cards.
- `banner`, a line shown above every page.
- `login`, false hides the sign-in and names the guest as a guest.
- `closed`, the sections the origin does not offer, by their path. A closed section has no tile on the home, no navbar entry and no search result, and its url is Page not found; a page under it at a path of its own stays. The demo closes `access`, where a visitor holds no right and the home's tile asked for rows it was refused, and `apps`, the list of the processes; the gateway's page, at `apps/gateways/<instance>`, stays.
- `chat`, the path of a chat service on the page's own origin, which puts the Assistant button in the navbar. It is the chat spec's ([`../chat/spec.md`](../chat/spec.md) *The panel*), and the demo's file names none until that spec's last step.

The build ships no such file, so every install works as it does today, including the nginx site on 8071 and the Windows installer's Web UI, whose `web.config` is for an optional IIS front, which call the hub on 1967. The hub's static site serves the file with `no-cache`, as it serves pages and unhashed files ([`StaticSite.cpp:79`](../../libs/web/server/StaticSite.cpp#L79)); The demo's file is nginx's alone, at `/etc/jde-cpp/demo/config.json`, and nginx sets no `Cache-Control` of its own, so `nginx-demo.conf` sets the same; the tunnel's page, straight from the hub, has no file, falls back to the build's environment and keeps its sign-in. The demo's file:

```json
{ "applicationServer":{ "port": null }, "home": "/apps/gateways/<instance>/lines/plant/floor", "banner": "Live demo: a plant of five emulated PLCs, read-only.", "login": false, "closed": [ "access", "apps" ] }
```

The second: nginx in front. The hub binds loopback over plain HTTP, `listenAddress` 127.0.0.1, as [`install-user/args.libsonnet:10`](../../apps/OpcHub/config/args/install-user/args.libsonnet#L10) does. nginx listens on 443 and:

- terminates TLS with a Let's Encrypt certificate that certbot issues first over an 80-only site and then renews, over HTTP/2, and redirects port 80;
- proxies every path to the hub, passing `Host` through, which `allowOrigin: sameHost` needs ([`HttpRequest.cpp:49`](../../libs/web/server/HttpRequest.cpp#L49)), and `X-Forwarded-For`, which the hub reads from a peer named in `http.trustedProxies`, a new hidden option, `trustedProxies:: []`, that the demo overlay sets to `127.0.0.1`: a session is tied to the client's address ([`Sessions.cpp:270`](../../libs/web/server/Sessions.cpp#L270)) and the sessions pages and the log show it, and behind a front that reads the peer every visitor would be the front;
- honours the WebSocket upgrade on `/` and `/opc`, the app and gateway sockets ([`OpcHub/src/WebServer.cpp:17`](../../apps/OpcHub/src/WebServer.cpp#L17)), with `proxy_read_timeout` and `proxy_send_timeout` above 300 s: the hub's sockets run Boost.Beast's suggested server timeout ([`Streams.cpp:20`](../../libs/web/server/Streams.cpp#L20)), idle 300 s with a ping at 150 s, and nginx's default of 60 s would drop an idle socket;
- adds what the hub lacks: `limit_req` per address on HTTP and `limit_conn` per address on the sockets, both answering 429, HSTS, `X-Frame-Options`, gzip of the site's text, and a Content-Security-Policy, which the hub does not send and the site carries no nonces for: `default-src 'self'; script-src 'self' 'unsafe-inline' https://accounts.google.com https://apis.google.com; style-src 'self' 'unsafe-inline'; img-src 'self' data:; font-src 'self' data:; connect-src 'self' wss://<name>; worker-src 'self' blob:; frame-ancestors 'none'`, the inline allowances for Angular's component styles and the build's inlined critical CSS and its media-swap script, the `blob:` worker for the flow canvas's library, Google's origins for the sign-in scripts `index.html` loads on every page ([`index.html`](../../web/opc/site/index.html)). It ran as `Content-Security-Policy-Report-Only` through the soak, and the release's file enforces it since 2026-12-24; nonces through `ngCspNonce` are *Later*. The site loads the Google scripts only when the server reports a client id, so the demo's policy drops Google's origins and a visitor's page makes no third-party request (*Privacy*).

The hub's `readLimit` and `bodyLimit` still bound each request. A session is minted for every request without the header ([`ServerImpl.cpp:212`](../../libs/web/server/ServerImpl.cpp#L212)) and kept for `http.timeout`, `P1D` as shipped ([`App.Server.jsonnet:16`](../../apps/AppServer/config/App.Server.jsonnet#L16)), so the session count is bounded by that timeout times the rate `limit_req` allows, the one limit the front cannot add; the demo overlay sets `timeout` to an hour. The nginx site is `nginx-demo.conf`, beside the package's `nginx-opchub.conf` (*Open questions* #6), with port 80's challenge path and redirect in `nginx-demo-80.conf`, a site of its own so it can be enabled before the certificate exists.

**Hosting.** The demo runs on one VM:

- 2 vCPU, 4 GB of memory and 40 GB of disk.
- Ubuntu 26.04: the .deb is built on 24.04, the oldest release it claims ([`setup/linux/README.md:19`](../../apps/OpcHub/setup/linux/README.md#L19)), with libxml2 and ICU bundled so that build installs on 26.04 ([`:63`](../../apps/OpcHub/setup/linux/README.md#L63)).
- A static IPv4 and IPv6 address, and a DNS name, `demo.opcuahub.com`, an A and an AAAA record in the domain's zone (*Open questions* #12).
- A firewall that opens 80 and 443, allows SSH by key from the admin's addresses, and nothing else. The hub's 1967 and the PLCs' 4842 to 4846 stay on loopback. The owner holds it, and the certbot account.
- The hub's unit with 65,536 open files, over systemd's 1024: a visitor is two sockets, and one on a PLC's node browser a session to the PLC besides.
- The hub's executor pool as it is: `workers.executor.threads`, 4 ([`Opc.Hub.jsonnet:88`](../../apps/OpcHub/config/Opc.Hub.jsonnet#L88)), runs the listener ([`execution.cpp:31`](../../libs/fwk/src/process/execution.cpp#L31)); `http.threads` ([`App.Server.jsonnet`](../../apps/AppServer/config/App.Server.jsonnet)) is read by nothing, a dead key to remove.

The site is served from one region. A visitor far away pays the round trip once, on the socket's first exchange, and nothing on each update, since the updates are pushed as they happen. A site this size needs no CDN.

**Seed and operations.** The release .deb installs the hub ([`jde-opchub.service:24`](../../apps/OpcHub/setup/linux/jde-opchub.service#L24)). The emulator is not a release target ([`linux-release.yml:84`](../../.github/workflows/linux-release.yml#L84)), so the release workflow gains a second artefact, `jde-opc-demo-<version>.tar.gz`, built from `apps/OpcHub/setup/demo/`. It holds:

- `Jde.Opc.PlcEmulator`, the demo nodeset and the five overlays.
- A template unit, `jde-plc@.service`. It runs `-settings=…/plc%i.jsonnet` as `jde-cpp` with `Restart=always`, after the hub, since each PLC logs in to it.
- A drop-in that points the hub's unit at `Opc.Hub.Demo.jsonnet` under `args/demo`.
- The nginx sites, `install-demo.sh`, `seed.sh` with the plant's `floor.json` and `flow.json`, `reset.sh`, `smoke.sh` with its socket half, `smoke.py`, and that half's Python modules, and the runbook, `README.md`.

`install-demo.sh` lays them on a box that has the same release's .deb, and enables the 443 site last, after the seed has enforced: until then every caller holds every right, so the site must not front the hub. On an upgrade it takes the 443 site out first, since a table a release adds ships unenforced.

The .deb does not carry it, so a customer install never has the demo. Nor does either artefact carry the Highcharts add-on, which no installer packages ([#302](https://github.com/Jde-cpp/opc-hub/issues/302)): without it the OEE pages the panel links to are their figures and tables (OEE spec *Web*) and the trend its table. Charting them was a decision for the opening, ruled 2026-11-17: the owner holds the licence a public site needs, and the box has the add-on.

- `highcharts.sh`, in the tarball, fetches the `highcharts` npm package on the box, at the version the site is written against, checks it against that version's integrity, and lays its `esm` folder under the site's `addons/highcharts`, as the help's *Trend chart* has it for any licensed site.
- The smoke asks the site for it, and the soak runs with it, so the policy's reports are the site's as it opens.

`seed.sh` runs against the loopback hub as its admin, a certificate user of its own, `demo-seed`, logging in as the emulator's `-grant` does ([`emulator/README.md`](../../apps/OpcServer/emulator/README.md) *First run*). It is idempotent by slug, so re-running it after a partial run finishes the job. It makes the PLCs' certificates before their units start, under the units' `StateDirectory`; the hub's first start is the package's, and its enrollment anchors are rescanned on a failed verification, so each PLC's first login enrolls its user. The seed's key is root's alone, so nothing running as `jde-cpp` can log in as the owner it becomes. It purges the package's bundled `OpcServer` connection, and the demo's args read the hub's seeds from a copy without that server's, since a start applies every seed mutation again. It creates each machine with `from` set to now (OEE spec *The engine*), and its access half enforces the resources last. Its plant half, `seed.sh plant`, runs the access half first, which waits for the five PLCs' users and puts them in `demo-plc` before a group is made, since a group's members are resolved over the collector's session, which a PLC outside the role refuses. It keeps what the owner edits on the page: it makes the calendar's shifts only where it has none, finds a machine by its group before its slug, and builds the floor from `floor.json`, the editor's export, only onto a floor with no shape, one with any being the editor's, and kept. The tools come after the floor, and the flow last, deployed from `flow.json` only where it has no version (*The flow*).

The operations:

- **Deploy:** by hand at a release, following the runbook (*Open questions* #7).
- **Reset:** until the first release, no database or historian file has to survive a change, so an upgrade may need `reset.sh`. It stops the units, removes the database, the historian's directory and the flows' traces, starts the units and runs the seed, the 443 site out before it and back after, as the install's order has it. History starts again (*Open questions* #8), and so does the admin's grant, its Google user being enrolled again by the next sign-in.
- **Retention:** the historian keeps every day unless told an age (historian spec *Retention*). The overlay tells it ninety days, `retention` in `gateway.hist`, and the gateway removes the days past it `delay` after its start and at each midnight of `hist.timeZone`. The OEE rows, 7,200 interval rows a day at the minute for five machines plus the stops, are kept.
    - A month or a year a day's removal empties goes with it.
    - Ninety days is every group's, the five machines', the four tools' and the flow's (the owner, 2026-12-10): some 13 MB a day between them on the box, so some 1.2 GB. No group has a figure of its own, and `hist.zip` is off: at that size the demo needs neither ([#727](https://github.com/Jde-cpp/opc-hub/issues/727)).
    - The flow's trace has its own. The gateway trims it, at its start and at each day's roll, to the overlay's seven days and 1 GiB (*The flow*).
    - The log's archive keeps `logging.proto`'s defaults, the overlay setting neither (the owner, 2026-12-19): a year of days, and past a month only a day's Information and above and its exceptions' Debug. The box writes some 0.24 MB a day before the opening, so a year is some 90 MB; visitors will add to it ([#724](https://github.com/Jde-cpp/opc-hub/issues/724)).
- **Watching:** an outside check fetches the site every five minutes and opens a socket once a day, and alerts the admin on failure. A hosted monitor fetches the page and reads the certificate's expiry, and a scheduled workflow in the repository runs `smoke.sh --quick` for the socket (*Open questions* #12).
    - The workflow runs while a repository variable, `DEMO_WATCH`, is `on`, so it does not fail before there is a box, and takes the smoke from the latest release's tarball.
    - The hub logs Warning and above to the journal: the demo's overlay holds the console to that level, the log file and the Logs page keeping every level.
- **Smoke:** `smoke.sh` runs against the public name after every deploy. It checks that TLS is valid and that `config.json`'s `home` is the floor. It checks that a guest's socket subscribes each machine and reads its state from the ack, and hears an `OeeStatus` within `live` and a margin on the Filler, which counts every second, since a push comes only when something changed and a machine in a break or a stop is not waited on. It checks that a guest reads the floor and its shapes, by the page's own columns. It checks that a guest's reads of users, sessions and logs are refused, and that a guest's `codeOee` and `createHistory` are refused; and, through the tunnel as the owner, that `users` reads and the floor offers Edit.
    - The socket's half is Python on the distribution's websockets and protobuf packages. `--quick` is the certificate, the page, the floor and that half.
    - A machine whose PLC is down reads as it last was until the collector is back, so the smoke fails one that runs in planned time and has not counted for 30 s and three of its cycles.
    - It opens the floor's other subscriptions too, a line's each and the site's.
- **Opening:** the name is published only after a week's soak on the box, with the figures tuned in the overlays. Every open security advisory a caller can reach without a login must be closed before the box first deploys, since a Let's Encrypt certificate puts the name in Certificate Transparency at issue: the demo is the product's first public listener.
- **Privacy:** the site uses no analytics, loads no third-party script, since the Google sign-in scripts load only where a client id is served, and stores nothing on the visitor's device beyond its session. nginx's access logs are kept for 14 days, by the nginx package's own logrotate file, which the install checks. What a visitor types into the assistant, where the box runs it, is sent from the box to Anthropic, which by its terms, read 2026-12-05, deletes it within 30 days unless its systems flag it under its usage policy, and does not train its models on it; the box keeps the conversation 14 days with no address, and a visitor who never opens the panel sends nothing ([`../chat/spec.md`](../chat/spec.md) *Privacy*).

**Tests.**

- **The gateway suite**, for the floor's rules. A shape for a machine the line does not reach is refused, as are a second shape for one machine and a point outside the floor. A machine's purge takes its shapes, and a line's purge takes its floor.
- **The AppServer suite**, for guests. With `guest` unset, an anonymous session stays anonymous. With it set, the session is the guest, its rights are its roles', and a sign-in replaces it. The web library's suite, for the front: a peer in `trustedProxies` is read by `X-Forwarded-For`, one outside it is not.
- **The emulator suite**, for production. Over a fixed seed, random stops' gaps and lengths stay within their bounds. An `at` stop starts at its time in its zone. A `slow` period stretches the cycle, and `speed` lags toward the slowed rate. A coded stop then an uncoded one leaves `reasonCode` 0 for the second.
- **The web's model tests**, for the map. The state table is checked against sequences of `OeeStatus`, and the boxed line, a shape's text by its size, the header without a calendar and the list view are covered.
- **The site's config.** Absent, or answered by a page in its place, the site calls 1967 and the home is the cards. Present, the site calls the page's port and redirects home, and `/opcGateways` answering `localhost:1967` under a page at `https://demo` resolves to `demo:443`.
- **The emulator suite**, for the tools. A station's names reach MID 0002 and each result. A set's angle is inside its limits, and a reject is NOK by its torque or by its angle. A batch's results share a VIN and the next batch has the next. PLC 1 to 4's overlays each parse as a station, apart in port and names, and PLC 5's has none.
- **The deploy's smoke**, as above, the tools' half with it: each tool's group holding a result, and a visitor's command refused. The flow's half: ten connections, the flow server's among them, the flow deployed and enabled with its graph, its group holding a mean torque, and a visitor's inject refused.

**Later.**

- Coupled machines, so a downstream machine is starved when its feeder stops (*Open questions* #11).
- A backfill tool (*Open questions* #8).
- Guests who code stops, in a sandbox reset nightly (*Open questions* #3).
- An uploaded background image (*Open questions* #5).
- Replaying the floor over a past shift from `oeeTimeline`.
- The gateway's UA endpoint made public (*Open questions* #10).
- The tools as OEE machines on a line of their own, which wants stops for a station: one runs flat out, near 95 percent.
- A tool's commands for a visitor, in a sandbox.
- The flow's editor read-only for a reader, as the floor's Edit is offered only to who may use it.
- A visitor's own flow, in a sandbox.
- One floor across gateways, on the hub.
- Several floors for one line, one per storey.
- Colours set by an OEE target, which the OEE spec lists under its *Later*.
- Nonces through `ngCspNonce`, in place of the policy's `'unsafe-inline'`.

**Out of scope.** More than one region, an SLA, accounts for visitors, and anything that sells: pricing, sign-up or a contact form.

## Pieces

Sizes are the GitHub project's Size field. Piece 1 comes after #407 and #387. Pieces 2 to 4 come after the OEE plan's lines, #408 and #409. Pieces 5 and 6 can be built any time. Piece 7 comes last.

| # | Piece | Size | Notes |
| --- | --- | --- | --- |
| 1 | Demo machines | S | `demo.NodeSet2.xml`; the five overlays with their CNs; random, timed and slow stops in the production mode, `zone`, `seed`, `speed`'s target and `reasonCode` cleared |
| 2 | Floor tables | M | `oee_floors`, `oee_floor_shapes` and their sqlite twins; `OeeMAwait`'s rules and the purges |
| 3 | Floor page | L | the map, the states, the live subscriptions, the panel, the list view and the help topic; the line-status fan-out folded into #408 |
| 4 | Floor editor | M | placing machines, drawing fixtures, the handles, and export and import |
| 5 | Guest sessions | S | `access.guest` by slug, the session's user, the header's Guest, and the suite's cases |
| 6 | Public origin | M | the site's `config.json` (port for every in-process instance, home, banner, login) with its JSON-only fallback, `http.trustedProxies`, the Google scripts loaded only with a client id, and `nginx-demo.conf` with its policy |
| 7 | Deployment | M | in three PRs, the box, the plant's seed and the operations: the demo artefact in the release workflow, the units and drop-in, `Opc.Hub.Demo.jsonnet` with its trust lists, the seed with its owner grant first, reset, retention, smoke, the runbook and the soak |
| 8 | Torque tools | S | the station's names, angle, VIN and serial number in the emulator; `demo.libsonnet`'s table; the seed's four connections and groups; the smoke's half |
| 9 | The flow | S | `flow.json`; the seed's flow, its deploy and its group; the visitor's reads; the overlay's `flows` block back; the reset's traces; the smoke's half |

## Open questions

1. **What a PLC is.** Recommended: five emulator processes on `-transport=server`, one machine each, on loopback 4842 to 4846. That gives five endpoints, five certificates and five connections, which is what a plant with five PLCs looks like to the gateway, and each process is small. The alternatives are:
    - one emulator process serving five PLC servers, which means one process and a change to the emulator so it holds several servers; or
    - five OpcServers fed by today's emulator, which is available before #387 but runs five more AppServer clients, each with its own database and history.

   Ruled 2026-10-21: as recommended.
2. **The plant.** Recommended: a packaging plant on a demo nodeset. A floor map of pumps reads as a pump station, not a factory, and the nodeset is one file of five variables that the emulator drives by configuration. The alternative is the five pumps, the OEE spec's rig (its #11), with two lines named over them. That needs no nodeset, but pumps have no natural cycle or rejects. Ruled 2026-10-21: as recommended.
3. **Visitors.** Recommended: anonymous sessions act as a read-only `guest` in a `visitor` role, with no sign-in, so a visitor from anywhere is on the floor in one click. The alternatives are:
    - Google sign-in with a role granted at enrollment, which gives an identity per visitor but adds a step and needs a Google client for the demo's origin; or
    - guests who may act, coding stops or stopping a machine, in a sandbox reset nightly. That shows more, but one visitor's actions become every visitor's.

   Ruled 2026-10-21: as recommended.
4. **Where a floor belongs.** Recommended: on a line of any level, one floor per line. The line already names the machines and gates the figures, and a site's floor or an area's is its line's. The alternative is a floor as an entity of its own on the gateway, listing any machines. It is freer, but it needs a reach rule and a rights rule of its own. Ruled 2026-10-21: as recommended.
5. **Shapes.** Recommended: polygons stored, rectangles drawn, and fixtures drawn rather than an image. A floor is mostly rectangles, and the map stays crisp at every zoom and in both themes. The alternative is an uploaded background image, such as a CAD export, with shapes placed over it. It is more faithful, but the product has no file store for the web yet. Ruled 2026-10-21: as recommended.
6. **TLS and the front.** Recommended: nginx with a Let's Encrypt certificate, in front of a hub on loopback. nginx gives the limits and headers the hub lacks, and a certificate renews without a restart. The alternative is the hub on 443 with a certbot-managed pair, as [`install/args.libsonnet:49`](../../apps/OpcHub/config/args/install/args.libsonnet#L49) allows. It has one process fewer, but the hub restarts on every renewal and has no limits. Ruled 2026-10-21: as recommended.
7. **What the demo runs.** Recommended: tagged releases, deployed by hand from the runbook. The alternative is main, deployed nightly by a workflow. That is fresher, but every incompatible change resets the history. Ruled 2026-10-21: as recommended.
8. **History on day one.** Recommended: none; the site opens after a week's soak, and a reset starts it again. The alternative is a backfill tool that writes a week of generated records into the groups' files before the engine starts. That is new code against the historian's files, for a site that resets rarely. Ruled 2026-10-21: as recommended.
9. **The calendar.** Recommended: three shifts around the clock, every day, since a visitor arrives at any hour of any day in some zone. The alternative is a five-day week. That is more realistic, but a weekend visitor would see nothing planned. Ruled 2026-10-21: as recommended.
10. **The gateway's UA endpoint, public.** Recommended: later. The servers spec's endpoint ([`../servers/spec.md`](../servers/spec.md)) allows None for discovery only, so a public UA client would need an account. The alternative publishes 4841 with an anonymous read-only policy, so any UA client in the world could browse the plant. It is a strong showcase, and a second public listener. Ruled 2026-10-21: as recommended.
11. **Coupled machines.** Recommended: independent machines in the first cut. The alternative starves a downstream machine when its feeder stops. That is more realistic, but the PLC processes would have to share state, either as one process or through a link between them. Ruled 2026-10-21: as recommended.
12. **The name and the host.** The domain the site is published under, and who hosts the VM. These are the owner's to choose; nothing here depends on either. Ruled 2026-11-15:
    - the name is `demo.opcuahub.com` since 2026-12-18, where it was ruled `opchub.trypoply.com`, each a subdomain of a domain the owner holds at Squarespace Domains, whose zone takes the A and the AAAA record;
    - the VM is a Vultr `vc2-2c-4gb` in New Jersey, 2 vCPU, 4 GB and 80 GB, over the 40 GB *Hosting* asks, ordered once the demo runs locally;
    - the owner holds the firewall and the certbot account;
    - the outside check is a hosted monitor on the page and the certificate's expiry, with a scheduled workflow running `smoke.sh --quick` for the socket.

   Plain HTTP was asked about, to save a certificate's cost, and not taken: a Let's Encrypt certificate costs nothing, and Chrome asks before it opens a public `http://` page since 154, so #6 stands.