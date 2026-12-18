# Jde.Opc.PlcEmulator

A stand-in for a UA-enabled PLC, feeding the OpcServer's pump tags, or the gateway directly.  Three things a real
device does, in one process:

- **its own OPC UA server** (`PlcServer`) holding the same NodeSet2 the OpcServer loads
  (`apps/OpcServer/config/nodesets/pumps.NodeSet2.xml`), on the UA server library's endpoint (`Jde.Opc.UAServer`):
  the OpcServer's security policies, a trust list, and sessions logged in through the hub.  Under `-transport=server`
  it is the whole device - a gateway group collects from it as from a real PLC, and the run commands arrive as writes
  to its own nodes;
- **a Part 14 publisher** (`PubSub::Writer`, UADP over UDP) sampling those local nodes and publishing the contract in
  `apps/OpcServer/config/pubsub/pumps.libsonnet` - the OpcServer's `DataSetReader` imports the same file, so the
  DataSetMetaData both ends build cannot drift;
- **a client session on the OpcServer** (`EmulatorClient`) for the run commands the web UI writes (`status`),
  subscribed, and for any tag the contract does not publish, written.

The process values are generated (`Signals`).  The modes are:

- `sine`, `ramp`, `randomWalk`, `counter`, `toggle`;
- `on`: a bool that stays on, held off only by the device's stops.  The demo machines' `status` uses it;
- `follow`: a motor lagging towards `ratedRpm` while the device's `status` is on, and towards 0 when it is not; with
  `follows` naming a `production` tag of the device, towards that count's pace in units a minute, where `ratedRpm`
  would be;
- `production`: a count that advances by one every `cycle`, give or take `jitter`, while the device's `status` is on,
  and a `reject` share of those units counted on a second tag too, `rejectTag`;
- `command`: not generated, subscribed from the OpcServer.

Which tag does what is `/emulator/devices` in the config.

A device's `status` is its bool tag of that name: the run command where it is a `command`, its own value where it is
a `toggle` or `on`.  A device's `stops` list holds a generated `status` off through each stop and writes the stop's
`code` to `reasonCode` meanwhile, 0 otherwise.  A stop with no `code` is one with no reason: `reasonCode` reads 0
through it.  Where stops overlap, any holds `status` off and the first coded one in the list gives `reasonCode`, so an
uncoded stop never hides a coded one's reason.

A stop is a window on the device's clock, which starts with the emulator, in one of four shapes - the slow periods' and
the tags' `quality` windows' too:

- `{start, for}`: once, from `start` (0) for `for`.
- `{start, every, for}`: from `start` and again every `every`, for `for`, the shorter.  `start` left out, the first is
  at `every`, not at 0.  `for` is a Jsonnet keyword, so a config spells the key `"for"`.
- `{mean, min, max}`: a random stop.  It starts after a gap from the last one's end, drawn about `mean`, exponential,
  and lasts a length drawn from `min` to `max`.
- `{at, for}`: from a time of day, `06:00` or `06:00:00`, in the emulator's `zone`, for `for`, under 23 hours.  One
  under way when the emulator starts is in force from the start.  A time the clocks skip is the instant they jump to,
  and one they repeat is its first.  The time of day is the wall clock's, read each period, so a pause the steady
  clock misses, a suspend or a paused VM, doesn't move it.

A device's `slow` list has the same shapes, each with a `factor` where a stop has its `code`: a performance loss
with `status` left on.  Through it the device runs at 1/`factor` of its pace: a `production` count's cycle takes
`factor` times as long, and a `follow` tag lags towards that share of its target.

The random stops and slow periods draw from an engine of the device's own.  A device's `seed` fixes it, so the same
ones come in every run; without one it is seeded from the start time and the device's place in the list, and the seed
is logged at startup, so the run can be drawn again.

A period that crosses a stop's or a slow period's start or end is cut there, so the counts hold to it whatever `period`
is.  A `counter` and a `randomWalk` still step once a period, whatever the cuts.  `status` and `reasonCode` are
published once a period, and a stop, or the run between two, that isn't longer than the period is warned of at
startup: an `{at, for}` stop's run on a 23-hour day, and a random stop's mean gap.

The stock config counts on pump1 and pump2, and stops pump2 for ten seconds a minute with code 1
([OEE's rig](../../../docs/oee/spec.md#design)).  The random and timed stops and the slow periods are the demo's
([its spec](../../../docs/demo/spec.md#design), *Production*), which the pumps leave out.

A device with a `command` tag is off until the first notification of it, or under `-transport=server` its node's
value, so pump1 counts nothing while the OpcServer's `status` is unknown.

The device clock keeps running while the OpcServer session is down.  A PLC does not freeze because a client left, and
it holds its last command until the session is back.

Beside the PLC, a second device on the same clock: a tightening controller on Open Protocol, for a gateway connection
of that kind.  See *Tightening station* below.

| | value |
|---|---|
| exe / tests | `Jde.Opc.PlcEmulator` / `Jde.Opc.PlcEmulator.Tests` (`tests/`, 112 units, no database or server) |
| settings / log | [`Opc.PlcEmulator.jsonnet`](config/Opc.PlcEmulator.jsonnet) and its overlays, below / `Opc.PlcEmulator.log` |
| ports | none listening for HTTP; the PLC's UA endpoint on loopback 4842 (`plc.address` `""` for every interface); UADP to the contract's url; the tightening station's Open Protocol on loopback 4545 (`tightening.address`) |
| identity | AppServer user = the login cert's CN (`PlcEmulator.debug.webServer`); OPC `applicationUri` `urn:jde:plc-emulator`, the client's and the PLC server's alike |

The settings files, under `config/`:

- [`Opc.PlcEmulator.jsonnet`](config/Opc.PlcEmulator.jsonnet): the dev config.
- [`Opc.PlcEmulator.Hub.jsonnet`](config/Opc.PlcEmulator.Hub.jsonnet): the same against a hub.
- [`Opc.PlcEmulator.Quality.jsonnet`](config/Opc.PlcEmulator.Quality.jsonnet) and `Opc.PlcEmulator.Quality.Hub.jsonnet`:
  add scheduled status codes.
- [`Opc.PlcEmulator.Install.jsonnet`](config/Opc.PlcEmulator.Install.jsonnet): the installed config and the demo PLCs'
  base.  Alone, with `-include=args/dev`, it serves the pumps on a dev box.
- `config/demo/`: the demo's five PLCs (*Demo* below).

## Run

The OpcServer needs the emulator overlay for the default transport,
[`Opc.Server.Emulator.jsonnet`](../config/Opc.Server.Emulator.jsonnet).  The
[run-services driver](../../../.claude/skills/run-services/driver.sh) starts it as `opcserver-emulator`
(`opcserver-emulator-hub` against a hub).

Started as plain `opcserver`, everything looks healthy and the samples land nowhere.  The stock config carries no
reader (see *Security* below).

`-transport=write` needs no overlay.  `-transport=server` needs no OpcServer: the gateway connects to the PLC.

`$REPO_BUILD_DIR` is the parent of the build dir (`$JDE_BUILD_DIR/$JDE_COMPILER/opc-hub`), as the
[root README](../../../README.md#building) exports it.

```bash
D=$JDE_DIR/.claude/skills/run-services/driver.sh
E=$REPO_BUILD_DIR/debug/apps/OpcServer/emulator/Jde.Opc.PlcEmulator
C=$JDE_DIR/apps/OpcServer/emulator/config/Opc.PlcEmulator.jsonnet
$D start appserver opcserver-emulator
cd $REPO_BUILD_DIR/debug/runtime
$E -c -tests -settings=$C                       # until Ctrl-C; -duration=PT10M for a bounded run
$E -c -tests -settings=$C -transport=write      # every tag over the session, no PLC server
$E -c -tests -settings=$C -transport=server     # the PLC server alone on 4842, for a gateway group; no OpcServer session
```

`-c` is console mode (without it the process detaches); `-tests` binds the jsonnet ext vars (`buildTarget`, `logsDir`) -
it is not a test mode.  Expect in the log:
`PLC server on 127.0.0.1:4842 with 'pumps.NodeSet2.xml';  publishing dataSet 'pumps' …`,
`Connected to 'opc.tcp://127.0.0.1:4840': 3 command tag(s) subscribed`, then every `statusPeriod` a
`cycles=… published=… writes=… writeFailures=… externalChanges=… reconnects=… - pump1[motorRpm=… status=…] …` line.  In
the OpcServer's log, `PubSub reader on '…' is UNAUTHENTICATED` says the overlay is in force.

Reading a value back from outside: `$D login` (a web session on this device's login cert), then
`$D ql gateway 'node(opc:"local", id:{ns:5, i:6022}){ value }'` - pump2's motorRpm through the gateway.

### Server transport

The PLC server is the device.  Expect `PLC server on 127.0.0.1:4842 with 'pumps.NodeSet2.xml'`, then the status
lines with `writes=` counting the local writes and `externalChanges=` the commands clients wrote.  To collect from it:

1. Trust, both ways.  The gateway (hub or standalone) must trust the PLC's certificate - the dev
   [`Opc.Gateway.jsonnet`](../../../apps/OpcGateway/config/Opc.Gateway.jsonnet) lists `Jde-Cpp/PlcEmulator/ssl/certs` in
   `gateway.trustedCertDirs`; an installed one needs the dir added, or the `.pem` copied into its `ssl/servers`.  The
   PLC trusts the gateway's per-connection certificates through `plc.trustedCertDirs`, which names the gateway's and the
   hub's product dirs.
2. A `server_connections` row: url `opc.tcp://127.0.0.1:4842`, `certificateUri` `urn:jde:plc-emulator` (the secured
   channel; without it the channel is None and only the token is encrypted).  A gateway on another box needs
   `plc.address` set: `""` for every interface, or the interface it dials.  The collector presents its hub session
   as the issued token; the PLC's app client asks the hub about it, so the hub must be the one this process logged
   into.
3. A template over the pump variables and a group from it, as for any server.  The group's collector logs in with the
   gateway's own certificate by default, which has to be a hub user's key: a split gateway's is, since it logged in with
   it; a hub's own certificate is not, so give that collector a username - `gateway.hist.credentials.<slug>` in the
   hub's config and the same name in `plc.users` (both are hidden keys with their defaults; an overlay un-hides one with
   `:::`, a plain `:` over a `::` key stays hidden).  A `status` written on the gateway's served node goes through to
   the PLC (write-through) and the emulator logs `[pump1]status <- false (external, user N)`.

Every node's value is open to every session - the login is the gate (`plc.tokenTypes`): anonymous is off by default, a
`username` login needs a `plc.users` entry, and a certificate token must be a hub user's key.  No session can add
references or write other attributes.  The emulator writes each generated tag as its node's DataType: Boolean, an
integer (rounded and held to its range), an enumeration, Float or Double, and Double for an abstract one; a tag on a
node of any other type is refused at startup.  A command node's value at startup is where its command starts.

### First run

```bash
$E -c -tests -settings=$C -createCert   # the AppServer login cert and the UA channel cert, under Jde-Cpp/PlcEmulator/ssl
$E -c -tests -settings=$C -grant        # once the OpcServer has booted: Read|Update|Subscribe on opc.<buildTarget>/nodeIds for this user
$D stop opcserver-emulator && $D start opcserver-emulator   # the OpcServer loads acls at startup
```

The first login enrolls the user from the login certificate's CN.  `-grant` writes the acl for *that* user through the
AppServer (`createAcl`) - it needs the OpcServer to have registered the `nodeIds` resource, so it runs after the
OpcServer's first boot, and the OpcServer only reads acls when it starts, hence the restart.  A stale acl from an older
build is cleared by deleting its rows (`access_acl`, `access_permission_rights`, `access_permissions`) and granting
again.

## Transports

| `-transport` | process values | commands | OpcServer side |
|---|---|---|---|
| `pubsub` (default) | published: the PLC server's nodes, sampled by the writer every `publishingInterval`, land in the OpcServer's target variables through its reader | subscribed over the session | needs the `Opc.Server.Emulator*` overlay |
| `write` | written over the session, one `Write` per tag per cycle | subscribed over the session | stock config; an ordinary authenticated client |
| `server` | written to the PLC server's own nodes, status included; no writer | clients' writes to the PLC's own nodes (a value callback) | none - a gateway connection to the PLC instead |

A tag named in the contract (`<device>.<tag>`) is published; `command` tags are subscribed; everything else is written -
so under `pubsub`, pump2's `status` toggle is still a session write.  Under `server` there is no contract and no
session: every tag is a node of the PLC's own server, resolved once at startup.

## Demo

The demo plant's five PLCs ([its spec](../../../docs/demo/spec.md#design), *The PLCs*) are five of these processes on
`-transport=server`, each with an overlay under `config/demo/`, [`plc1.jsonnet`](config/demo/plc1.jsonnet) to
`plc5.jsonnet`, over [`demo.libsonnet`](config/demo/demo.libsonnet) and the installed config,
[`Opc.PlcEmulator.Install.jsonnet`](config/Opc.PlcEmulator.Install.jsonnet), which reads no ext var and takes its paths
from an args dir: [`args/install`](config/args/install/args.libsonnet) on the demo's box
([its runbook](../../OpcHub/setup/demo/README.md)), [`args/dev`](config/args/dev/args.libsonnet) on a dev box, where the
nodeset is read from the source tree.  The `-include` is relative to the settings file's dir, so the overlays take
`-include=../args/<which>`.

Each PLC serves [`demo.NodeSet2.xml`](../config/nodesets/demo.NodeSet2.xml): one `Machine` of a `MachineType` whose five
variables, `status`, `totalCount`, `rejectCount`, `reasonCode` and `speed` with an `EURange`, are `AccessLevel` 1 - the
emulator writes them from inside the server, and no session can, a visitor's through the node browser included.  One hub
template over `Machine` resolves on every PLC by browse name, and the ids are the file's on each, `i=5001` the `Machine`
and `i=6001` to `i=6005` its five.  An overlay's one device is its machine: `status` in the `on` mode, held off by the
spec table's stops and slow periods in the plant's zone, `America/New_York`; the count at the table's cycle and reject
share; `speed` following the count's pace in units a minute.  The figures are the overlay's own, so the soak tunes a
machine without a build.

A PLC is `plc<N>`: port 4841+N on loopback, `applicationUri` `urn:jde:demo:plc<N>`, and two certificates in two product
dirs, since `productName` chooses the dir and the CN the file - the login's under `Jde-Cpp/PlcEmulator.plc<N>` (CN
`plc<N>`, the hub user it enrolls as) and the channel's under `Jde-Cpp/PlcEmulator.plc<N>.opc` (CN `plc<N>.opc`, SAN the
uri; the PLC server's pair too).  The hub's `access.trustedCertDirs` lists the five login dirs and its gateway's
`trustedCertDirs` the five channel dirs, no dir in both; each PLC trusts the hub's own dir, where the collector's
per-connection certificates land.  Its log is `Opc.PlcEmulator.log` beside its login certificates.  `maxSessions` and
`maxSecureChannels` are above open62541's 100: every visitor on a PLC's node browser holds a session of its own beside
the collector's.

PLC 1 to 4 each hold one of the demo's four torque tools besides, the [tightening station](#tightening-station) on Open
Protocol's 4544+N: `Torque tool N` of the controller `PF6000 tool N`, with a serial number, a VIN a batch and two
parameter sets of its own, each with an angle (demo spec, *The tools*).  Their figures are a table in `demo.libsonnet`
and not the overlays', which the box's owner tunes and an upgrade keeps.  PLC 5 has none.  The hub's seed makes each a
connection, `open-protocol://127.0.0.1:454N`, and a group over its results; a tool is no machine.

On a dev box, against a hub whose config lists the ten dirs (`$E` from *Run*; no `-tests`, the install chain binds no
ext var).  Stop the stock emulator first (`driver.sh stop opcserver-emulator`):  its station holds 4545, PLC 1's tool's
port, and PLC 1 refuses to start beside it:

```bash
D=$JDE_DIR/apps/OpcServer/emulator/config/demo
cd $REPO_BUILD_DIR/debug/runtime
for n in 1 2 3 4 5; do $E -c -settings=$D/plc$n.jsonnet -include=../args/dev -createCert; done   # ten certificates, no hub needed
for n in 1 2 3 4 5; do $E -settings=$D/plc$n.jsonnet -include=../args/dev; done                  # each detaches;  -c runs one in the foreground
```

Expect `PLC server on 127.0.0.1:484N with 'demo.NodeSet2.xml'` in each PLC's log and its login as `plcN`, and in PLC 1
to 4's `Tightening station N 'Torque tool N' on 127.0.0.1:454N`, a port past the PLC's number.  Then five
`server_connections` rows, `opc.tcp://127.0.0.1:484N` with `certificateUri` `urn:jde:demo:plcN`, a template over
`Machine`'s five variables and a group per connection - what the demo's seed does on the box (demo plan *Phase 9*).

## Tightening station

Where the config has an `/emulator/tightening` block, and the stock one does, the emulator is a tightening controller
too: Open Protocol on loopback 4545, under every transport, for a gateway connection of kind `open-protocol`
([spec](../../../docs/open-protocol/spec.md#design), *Emulator*).  It is the Open Protocol library's controller
([`Controller.h`](../../../include/jde/opc/openProtocol/Controller.h)), the one the driver's suites run against, so it
speaks the driver's own codec: it shows the product at work and says nothing of what a controller on a line does.

- **Who it says it is.**  A Power Focus 6000, system type 3, named `Jde PLC emulator`, station 1, `Tightening station`,
  unless `tightening.controllerName`, `stationId` and `stationName` say otherwise, as each of a box's stations must for
  a gateway's rows to tell them apart.  It numbers its messages (MID 0002 at revision 6), so a driver's link is
  acknowledged at link level, and it answers every MID at the codec's last revision.  Open Protocol has no login and no
  TLS: the port is the gate, loopback unless `tightening.address` says otherwise.
- **Rundowns.**  One every `cycle`, give or take `jitter`, while the tool is enabled: `production`'s keys, and in the
  stock config the pumps' own figures.  Each is a MID 0061 pushed to the clients subscribed to results and kept for
  MID 0064, the newest `keep` of them.  Its torque is about the selected set's `target`, inside its `min` and `max`, and
  OK; a `reject` share of them is NOK by a torque under the `min` or over the `max`.  The batch counts the OK ones up to
  the set's `batchSize`, says OK on the one that fills it and starts over.  The tightening ids run up from 1.  A result
  carries `toolSerialNumber` where the block has one.
- **Angle.**  A set with an `angle`, `{ target, min, max }` in whole degrees, gives each result a final angle about the
  target and inside the limits, with the limits beside it.  A reject of such a set is NOK by its torque or by its angle,
  an even toss, the other inside its limits.  A set without one sends no angle, as blanks.
- **VIN.**  With a `vin`, a prefix, each work piece has a number: the prefix and ten digits, the station's start in
  seconds for the first and one more for each piece after it, so a restart repeats none while pieces come no faster than
  one a second.  A piece is a batch, or one OK rundown of a set with no batch, and a selection leaves a piece a result
  carried, OK or NOK, for a new piece.  Every result of a piece carries its VIN, and a new one goes to the VIN's
  subscribers as MID 0052.
- **Commands.**  `SelectPset` takes a set of `psets`: the next result names it, with its name and limits, and its batch
  starts over; a set the table lacks is refused with MID 0004 code 3, as a PF6000 refuses one.  `DisableTool` stops the
  rundowns and `EnableTool` starts them again.  `SelectJob` and `DownloadVin` are refused, codes 20 and 8: the station
  has no jobs and takes no VIN, its own apart.
- **The rest** is the library's controller: the selected set pushed to its subscribers with its name, batch size and
  limits, the job and alarm subscriptions accepted with nothing to push, and the VIN's too where the block has no
  `vin`, MID 0080's clock in this process's zone, the keep-alive, and a client silent for 15 s dropped.

Expect this line at startup:

```text
Tightening station 1 'Tightening station' on 127.0.0.1:4545:  a rundown every PT2S, 5% NOK, 2 parameter set(s), 1 selected.
```

Each status line then carries `tightening[results=34 nok=2 pset=1 tool=true]`.  A command shows as
`[tightening]parameter set <- 2 (external)` or `[tightening]tool <- disabled (external)`, at the period after it.  A row
against it, on a hub:

```bash
$D login
$D ql hub 'mutation createServerConnection( slug:"tightening", name:"Tightening station", isDefault:false, url:"open-protocol://127.0.0.1:4545", kind:"open-protocol" ){id}'
$D ql hub 'nodes(opc:"tightening", id:[{ns:2,s:"_Op.Connected"},{ns:2,s:"_Op.Results"},{ns:2,s:"Result.Torque"},{ns:2,s:"Result.Status"},{ns:2,s:"Counters.Nok"}]){ id value }'
```

The hub's log then has
`(tightening) connected to 'open-protocol://127.0.0.1:4545':  MID 0002 at revision 6, acknowledged at link level.`
`tightening.log` with the `openProtocol` tag at Trace puts every frame in the emulator's log.  A gateway on another box
needs `tightening.address` set, `""` or the interface it dials.

## Config

[`Opc.PlcEmulator.jsonnet`](config/Opc.PlcEmulator.jsonnet): the keys under `/emulator`, and the command-line
overrides that beat them.

| key | override | meaning |
|---|---|---|
| `transport` | `-transport=` | `pubsub` \| `write` \| `server` |
| `url` | `-url=` | the OpcServer endpoint |
| `period` | `-period=` | the device cycle - every generator advances once per period |
| `zone` | | the IANA time zone an `at` is a time of day in (`UTC`, looked up only for an `at`, so a host without tzdata runs the rest) |
| `statusPeriod` | `-statusPeriod=` | the summary line's cadence (the final line at exit is skipped when the timed one just said it) |
| `duration` | `-duration=` | bounded run; unset = until Ctrl-C |
| `reconnectMin` / `reconnectMax` | `-reconnectMin=` / `-reconnectMax=` | the reconnect back-off's first delay and its cap |
| `opcSchema` | `-opcSchema=` | the acl schema `-grant` writes into (`opc.<buildTarget>`) |
| `applicationUri` | | this device's identity: what it advertises and the SAN of its channel certificate |
| `serverApplicationUri` | | the endpoint filter: only endpoints whose server advertises it; `""` takes any |
| `verifyServerCertificate` | | verify the OpcServer's certificate against `trustedCertDirs` before opening the session (default `true`) |
| `trustedCertDirs` | | the OPC servers this PLC trusts, one certificate per server (`.pem`, `.crt`, `.der` or `.cer`), read on every connect - the emulator's own list (`/emulator/trustedCertDirs`), not the enrollment anchors |
| `plc.port` / `plc.address` / `plc.nodeset` | | the PLC server's endpoint (4842; `address` absent = loopback, `""` = every interface) and the NodeSet2 it loads |
| `plc.ssl` | | the PLC server's certificate; absent = the device's `ssl` pair below, one identity for client and server |
| `plc.trustedCertDirs` / `plc.rejectedCertDir` | | the UA clients admitted (the gateway's and the hub's product dirs, where their per-connection certificates land); where a refused one is written as `<thumbprint>.der` |
| `plc.none` / `plc.tokenTypes` / `plc.users` / `plc.userTokenPolicyUri` | | the UA server library's login settings, as the OpcServer's `/opc` and the gateway's `/gateway/server`: a None endpoint beside the secured ones, which tokens are offered (anonymous off), the username list |
| `plc.limits` | | open62541's `maxSessions`, `maxSecureChannels` (never below `maxSessions`), `maxMonitoredItems`, `sessionTimeout`, `minSamplingInterval`, `maxAsyncOperations`; every gateway user browsing the PLC holds a session beside the collector's |
| `pubsub` | | the contract - `import` the shared file, never a copy |
| `ssl` | | the UA channel certificate's settings (SAN = `applicationUri`; re-issued on drift at start) |
| `namespace` | | the device paths' default namespace; absent = the contract's (`pubsub.dataSet.namespace`), so the write and server transports need no `pubsub` block |
| `devices[]` | | `path` (browse path under Objects, in the contract's namespace by default; `<index>~name` for another), `seed` (the random stops', slow periods' and quality windows' draws; absent = from the start time), `tags[]` (`name`, `mode`, `min`/`max`/`step`/`period`/`tau`/`ratedRpm`, for `follow` `follows` (none), and for `production` `cycle` (`PT1S`), `jitter` (none), `reject` (0) and `rejectTag` (`rejectCount`)), `stops[]` (`for` from `start` (0) once, `start`, `every` and `for`, `mean`, `min` and `max`, or `at` and `for`, each with `code` (0)) and `slow[]` (the stops' shapes, each with `factor`, over 1) |
| `tightening` | | the tightening station; absent = none |
| `tightening.port` / `tightening.address` | | its Open Protocol port (4545) and the interface it listens on (absent = loopback, `""` = every interface) |
| `tightening.cycle` / `tightening.jitter` / `tightening.reject` | | `production`'s: a rundown every `cycle` (`PT1S`), give or take `jitter` (none), a `reject` share of them NOK (0) |
| `tightening.controllerName` / `tightening.stationId` / `tightening.stationName` | | who the station says it is, MID 0002's: its controller's name (`Jde PLC emulator`), each result's too, and its station (1, `Tightening station`); a name is 25 characters at most |
| `tightening.toolSerialNumber` | | each result's, 14 characters at most (`""`, none) |
| `tightening.vin` | | the prefix of a work piece's number, 15 characters at most (`""`, no VIN) |
| `tightening.psets[]` | | the parameter sets, the first selected at the start: `id` (1 to 999), `name` (25 characters at most; none), `target`, `min` and `max`, a torque in Nm to two decimals, `batchSize` (to 99; 0, no batch), and `angle` (`{ target, min, max }` in whole degrees; none, no angle) |
| `tightening.keep` | | the results kept for MID 0064, the oldest let go past it (10000) |
| `tightening.log` | | every frame in and out at Trace under the `openProtocol` tag (`false`) |

Durations are ISO 8601 (`PT30S`).  A key of the wrong kind - `cycle: "2s"`, `reject: "0.05"` - is refused, not read
as its default.  `TagSpec` refuses `max<=min` where a range is used, non-positive `period`/`tau`, a non-positive `step`
for `randomWalk`/`counter`, and for `production` a `cycle` that is not positive, a `jitter` of the `cycle` or more and a
`reject` outside 0 to 1, at startup, naming the tag.  A `follows` is refused on a mode other than `follow`, beside a
`ratedRpm`, which it would drop, and where it names no `production` tag of its device.

A stop or a slow period is refused with two shapes, with a key of another shape's, a `factor` on a stop and
a `code` on a slow period among them, with a `for` that is not positive or not shorter than its `every`, or than 23
hours beside an `at`, with a `mean` or a `min` that is not positive, with a `max` below its `min`, and with an `at`
that is not a time of day.  A slow period is refused with a `factor` that is not over 1, and on a device with no
`production` tag.  A stop is refused on a device whose `status` is a `command` or missing - the UI's command is not
the emulator's to hold off.  A `zone` the time zone database lacks is refused.

A device is refused with two tags of one name, a reject tag (`rejectCount` unless `rejectTag` says) and a stops
list's `reasonCode` included, and with a `command` tag beside a generated `status`, which would command nothing.

A production count's reject tag takes the count's `quality` windows, one counter's faults, the random ones drawn alike,
but not its sensor range.

The tightening station is refused at startup with no parameter set, with two of one `id`, with a `target` that is not
between its `min`, 0 or more, and its `max`, with a `max` that leaves a NOK's torque no room under the field's 9999.99,
with an `angle` that lacks one of its three, whose `target` is not between its limits or whose `max` leaves a NOK's
angle no room under the field's 99999, with a name, a serial number or a `vin` longer than its field, with a `keep` of
0, with `production`'s own refusals of its three keys, and where its port is held.

## Status codes

Every reading carries a StatusCode - its data quality,
[OPC 10000-4 §7.38](https://reference.opcfoundation.org/specs/OPC-10000-4/7.38).  **The pubsub transport delivers it**:
the PLC server's node holds the whole DataValue, the writer publishes it DataValue-encoded (`PubSub::Writer`'s
`STATUSCODE` field content mask), and the OpcServer's reader writes value and status into the target variable.  A
session write carries it too, but a server only takes a non-Good status from a session with `StatusWrite` on the node's
AccessLevel *and* on the user's
([OPC 10000-3 §8.57](https://reference.opcfoundation.org/specs/OPC-10000-3/v1.05.06/8.57)); the pumps nodeset is
AccessLevel 3 and `-grant` stops at `Read|Update|Subscribe`, so the OpcServer answers `BadWriteNotSupported`, the
emulator WARNs once per tag per session and writes the value alone from there - under `-transport=write` the quality
shows in the emulator's status line and nowhere downstream.  Under `-transport=server` the PLC's own node holds the
whole DataValue, as under pubsub, and the gateway collects it with the status.

A tag is Good unless its config says otherwise, and the stock config says nothing.

[`Opc.PlcEmulator.Quality.jsonnet`](config/Opc.PlcEmulator.Quality.jsonnet) is the overlay that schedules faults.  It
shows one example of every shape the UI decodes, on a 2 min cycle with one scheduled fault at a time:

```bash
$E -c -tests -settings=$JDE_DIR/apps/OpcServer/emulator/config/Opc.PlcEmulator.Quality.jsonnet   # …Quality.Hub.jsonnet against a hub
```

| into the cycle | tag | status | code |
|---|---|---|---|
| 20-30 s | `pump2.motorRpm` | `UncertainSensorNotAccurate` - the value keeps moving | `0x40930000` |
| 30-35 s | `pumpManual.motorRpm` | `Good+SemanticsChanged` | `0x00004000` |
| 40-55 s | `pump3.motorRpm` | `BadSensorFailure` - held; the ramp runs on underneath | `0x808C0000` |
| 60-75 s | `pump1.motorRpm` | `GoodLocalOverride` - a Good sub-code | `0x00960000` |
| 80-90 s | `pump4.motorRpm` | `Good+Overflow` | `0x00000480` |
| 90-95 s | `pumpManual.motorRpm` | `Good+StructureChanged` | `0x00008000` |
| 100-115 s | `pump4.motorRpm` | `UncertainLastUsableValue+Constant` - held | `0x40900700` |
| every peak and trough | `pump2.motorRpm` | `UncertainEngineeringUnitsExceeded+High` / `+Low` - a sine of 800-1600 read by a transmitter ranged 900-1500 | `0x40940600` / `0x40940500` |

The layout the emulator composes (Tables 176/177):

| bits | field | emulated |
|---|---|---|
| 31:30 | Severity - `00` Good, `01` Uncertain, `10` Bad (`11` reserved, refused) | from `status` |
| 27:16 | SubCode | from `status` |
| 15 / 14 | StructureChanged / SemanticsChanged | `structureChanged` / `semanticsChanged` |
| 11:10 | InfoType - `01` DataValue: the info bits below apply | set whenever a limit or overflow bit is |
| 9:8 | LimitBits - `00` None, `01` Low, `10` High, `11` Constant | `limit`, or the sensor range |
| 7 | Overflow | `overflow` |
| 4:0 | historian bits | no - they describe stored data, not a live reading |

Per tag, beside `mode` (not on a `command` tag - the emulator never writes one):

| key | meaning |
|---|---|
| `sensorMin` / `sensorMax` | the transmitter's range.  A generated value outside it is published pinned at the range as `UncertainEngineeringUnitsExceeded` with LimitBits Low/High.  Not on a bool. |
| `quality[]` | scheduled faults, each a window in one of the four stop shapes at the top of this README, on the device's clock: `{start, for}` once, `{start, every, for}`, `{mean, min, max}` - drawn from an engine of the tag's own, seeded from the device's `seed` and the tag's place in `tags[]`, so the stops stay where they were - or `{at, for}` in the emulator's `zone`.  The **first active** window wins, outside them the sensor range decides, else Good.  A fault that stays is a one-shot with a long `for`.  A reading is published once a period, so a window, or the run between two, that isn't longer than the period is warned of at startup, as a stop is. |
| `quality[].status` | a name below, or any code by number (`"0x80340000"`, or the JSON number) - the rest of Table 178 |
| `quality[].hold` | publish the last reading from before the window - a blind sensor.  Default `true` for Bad and the two `…LastUsableValue` codes, else `false`.  The generator advances either way, so the reading jumps when the window closes. |
| `quality[].limit` | `none` \| `low` \| `high` \| `constant`; absent = the sensor range's limit, if pinned |
| `quality[].overflow` / `structureChanged` / `semanticsChanged` | the flag bits |

Names, spelled as the stack spells them:

- Good: `Good`, `GoodLocalOverride`, `GoodClamped`.
- Uncertain: `Uncertain`, `UncertainNoCommunicationLastUsableValue`, `UncertainLastUsableValue`,
  `UncertainSubstituteValue`, `UncertainInitialValue`, `UncertainSensorNotAccurate`,
  `UncertainEngineeringUnitsExceeded`, `UncertainSubNormal`.
- Bad: `Bad`, `BadConfigurationError`, `BadNotConnected`, `BadDeviceFailure`, `BadSensorFailure`, `BadOutOfService`,
  `BadNoCommunication`, `BadCommunicationError`, `BadWaitingForInitialData`, `BadOutOfRange`.

Downstream, the gateway renders an Uncertain (or flagged Good) reading as `{"v":…,"sc":…}` and a Bad one as `{"sc":…}` -
the code in place of the value (`Value::ToJson`); subscriptions carry `sc` beside the value.  The status line marks a
non-Good tag: `motorRpm=1500.0(UncertainEngineeringUnitsExceeded+High)`.

The web UI words it the same way.  A node's **Children** table marks a reading that is not plain Good with an icon
beside the value (error, warning or info).  The tooltip gives the name, its flags and the numeric code.

The **Status** column spells it out and takes the icon over.  It is hidden in the default view; switch it on in the
view editor.

A Bad row keeps the last value it had, dimmed and locked, until a reading that is not Bad arrives.  See
`Variable.setReading` in [`node.ts`](../../../web/opc/control/src/lib/model/node.ts), and the decoding in
[`status-code.ts`](../../../web/opc/control/src/lib/model/status-code.ts).

## Trust

Two certificates of its own, and two lists of others':

| certificate | where | trusted by |
|---|---|---|
| login (`http.ssl`, CN `PlcEmulator.debug.webServer`) | `Jde-Cpp/PlcEmulator/ssl/certs/…webServer.PlcEmulator.pem` | the AppServer: its `/access/trustedCertDirs` lists the `PlcEmulator` dir (the dev configs; an installed hub's `config/args/install` lists only the OpcServer's - add this one there); the CN becomes the user |
| UA pair (`emulator.ssl`, CN `PlcEmulator.opc`, SAN `urn:jde:plc-emulator`) - the client's channel certificate on the OpcServer and, unless `plc.ssl` says otherwise, the PLC server's own | same dir | the OpcServer: the same `trustedCertDirs` entry (again the dev args; the installed ones need it added); the gateway: `gateway.trustedCertDirs` in the dev [`Opc.Gateway.jsonnet`](../../../apps/OpcGateway/config/Opc.Gateway.jsonnet), for `-transport=server`.  Both rescan on a failed verify, so a re-issued cert is picked up |
| the OpcServer's own | `Jde-Cpp/OpcServer/ssl/certs` | this process: `/emulator/trustedCertDirs` in this config, checked before every session (`verifyServerCertificate`) - the anchors, not the OS root store |
| the gateway's per-connection certificates | `Jde-Cpp/OpcGateway/ssl/certs`, `Jde-Cpp/OpcHub/ssl/certs` | the PLC server: `plc.trustedCertDirs`, on the secured channel and as certificate tokens; a refused one is written to `plc.rejectedCertDir` |

The login TLS handshake with the AppServer is anchored separately (`web.client.ssl.caFile` = the AppServer's own cert;
the hub overlay swaps in the hub's).

## Security

The Part 14 path is a **plaintext, unauthenticated write** into the OpcServer's address space: a `DataSetReader` lands
received fields through the server-internal write - no session, no `OpcAuthorize` - and its only filter is the
`publisherId`/`writerGroupId`/`dataSetWriterId` triple in a tracked config file.  Anyone who can reach the url drives
`pump*.motorRpm`, and the default url is a multicast group (`opc.udp://224.0.0.22:4840/`), i.e. the multicast domain.
This open62541 build has no SKS.  That is why the reader lives in the `Opc.Server.Emulator*` overlays and not in
the stock OpcServer config, and why `PubSub::Reader` WARNs at startup when it is present: a demo affordance, not a
production one.  `-transport=write` has none of this - it is an authenticated session under the acl `-grant` wrote.

The PLC's own server is the UA server library's endpoint: the secured policies with the None one beside them
(`plc.none`), a trust list of client certificates, and a login through the hub - an issued token the hub vouches for,
a certificate that is a hub user's key, or a `plc.users` name.  Every node is then open to the session: the login is
the gate.  Anonymous is off unless `plc.tokenTypes.anonymous` turns it on, which opens the pump tags to anyone who can
reach the port.

The tightening station's port has no gate but its interface: Open Protocol has no login and no encryption, so any
client that reaches 4545 reads the results, selects a set and disables the emulated tool.  It listens on loopback
unless `tightening.address` widens it.

## Network

Multicast needs a route (a box with a default route has one; a bare container may not).  The unicast form
`opc.udp://127.0.0.1:<port>/` works everywhere - set it in the contract, which both ends import, or in an overlay on
each side; the test configs use it.

## Tests

`Jde.Opc.PlcEmulator.Tests` (`tests/`) runs these suites:

- `Signals`: parsing, every refusal, each generator's shape, `production`'s advance, jitter bounds and reject share, a
  rate under 1, a key of the wrong kind.
- `Quality`: the status names, the §7.38 bit layout, a one-shot window and a repeating one and their edges, a random
  one's seed, every shape's refusals, hold and the sensor range.
- `ParseDevices`: two tags of one name, a command beside a generated `status`, a `follows` tag's pace, the stops' and
  slow periods' refusals, the zone looked up for an `at` alone, a tag's included, each shape's run between two.
- `Device::Sample`, on the device clock alone: a scheduled stop's timing and code, a one-shot stop and a `start`, a
  thousand random stops over a `seed`, an `at` stop on the days New York's clocks change and through a pause, an `at`
  quality window on the wall clock, a slow period and a `follows` tag's lag, an uncoded stop beside a coded one, a
  counter stepping once a period, a period cut at its edges, nothing counted while `status` is off or before the first
  command, a held fault reaching the rejects.
- `PlcServer`, on loopback 4851 with the writer aimed at a port nothing reads: the `/emulator/plc` block and its
  defaults, a secured session with a `plc.users` login, anonymous, an issued token and a stranger's certificate refused,
  a command write reaching the emulator's queue, and the demo's nodeset on a second server, read-only to a session.
- `DemoConfig`: the five demo overlays over both args dirs with no ext var, apart in every port, uri, product name, CN,
  log, rejected and certificate dir, each machine parsed; the Install config alone serving the pumps.
- The tightening station: `TighteningSpec`'s defaults and refusals, then a station under the Open Protocol library's
  `Session`, on its own clock: results inside the limits, the block's names in MID 0002 and each result, an angle
  inside its limits and a reject by torque or by angle, a work piece's VIN, none with the tool disabled, `SelectPset`,
  the three refusals, a reject's torque, the batch, and the results kept for MID 0064.

Run it with `ctest -R Jde.Opc.PlcEmulator.Tests`.

The OpcServer suite's `PubSubTests` covers the reader end with an in-process publisher of the same shape.
`PublishedStatusLandsInTargetVariable` checks a status crossing the wire.

The end to end of `-transport=server`, a hub group collecting from the PLC, is checked by hand (*Server transport*).
That stays so until a gateway test starts the emulator in-process.

## Known limits

- `UA_Client_connect` is synchronous: a failed attempt stalls the device clock for up to the 10 s client timeout.
- A field or tag is written as a `Boolean`, an integer, an enumeration, a `Float` or a `Double`: a field as the
  contract's type, a node as its DataType, read at startup on the PLC's own server and at each connect over the
  session.  A DataType the client has no encoding for, an abstract one or a nodeset's own, goes as the mode's type: a
  `production` count `UInt32`, the stop code `Int32`, a `toggle` or `on` `Boolean`, any other number `Double`.
- A scheduled stop needs a generated `status`, a `toggle` or `on`: pump1's, the web's run command, stops only when the
  UI stops it.
- Status codes reach the OpcServer over pubsub only - a session-written tag's non-Good status is refused (no
  `StatusWrite`) and its value is written alone.  A Bad reading always carries its last value: the OpcServer's reader
  skips a field without one.  The source timestamp is not held with a held reading, and the historian bits are not
  emulated.
- The tightening station keeps nothing across a restart: its tightening ids start again at 1 and the results kept are
  gone, as on a controller whose store was cleared, so a gateway row that had results from it counts one in
  `_Op.LostResults` at its next recovery and writes the new run by its time.
- A tightening result carries its torque, and its angle where the set has one: no rundown angle, current, self-tap or
  prevail torque, which go as blanks, a value not sent.  There is one station a process, with no job or alarm of its
  own, and a VIN only as `tightening.vin` numbers its work pieces.
- A `SelectPset` or a tool command is seen at the next period, so two selections inside one period are the last one.