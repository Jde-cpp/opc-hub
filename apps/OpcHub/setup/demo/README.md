# Jde OpcHub - the public demo's box

The runbook for the public demo. Its design is [`demo/spec.md`](../../../../docs/demo/spec.md), built in
[`demo/plan.md`](../../../../docs/demo/plan.md) *Phases 8* to *10*.

The box is one VM, `demo.opcuahub.com`:

- the hub on loopback behind nginx;
- five emulated PLCs and the plant they make;
- a visitor who is a guest;
- the assistant, where its key is laid ([The assistant](#the-assistant)).

It takes two artefacts of one release, built by the Linux Release workflow:

- `jde-opchub_<version>_amd64.deb`, the package every install has ([`../linux/README.md`](../linux/README.md)).
- `jde-opc-demo-<version>.tar.gz`, the demo's own: the PLC emulator, the demo's settings, units, nginx sites and
  scripts, and the assistant's service. The package carries none of it, so no customer install has the demo.

## Building the tarball

```bash
apps/OpcHub/setup/linux/build-deb.sh     # the .deb, into <BuildDir>/setup
apps/OpcHub/setup/demo/build-demo.sh     # jde-opc-demo-<version>.tar.gz beside it, the .deb's version
```

The release tree needs `Jde.Opc.PlcEmulator` beside the package's targets. `build-demo.sh` takes the emulator with the
libraries it loads, as the package's tarball has its products, and the files listed in its header.

It also makes the smoke's Python modules, `proto/`, from the gateway socket's proto files.

- It takes apt's `protoc`, 3.20 or 3.21: `sudo apt install protobuf-compiler libprotobuf-dev`.
- `--protoc <path>` names another one of those versions, and `--proto-include <dir>` its `google/protobuf/*.proto`.
- The box and the watch read the modules with apt's `python3-protobuf`, which cannot read a later `protoc`'s code.
  So the build tree's own `protoc` is refused.

## Before the install

- The VM: Ubuntu 26.04, 2 vCPU, 4 GB. The name's A and AAAA records reach it: `dig +short demo.opcuahub.com`.
- The firewall first. It opens 80 and 443 and SSH by key from the admin's addresses, and nothing else.
    - Until the release and the review of the guest's surface close (plan 0.4), 443 is the admin's addresses alone.
    - The package's first start listens on every interface, 1967 and 4841, until `install-demo.sh` puts it on loopback.
- `sudo apt install nginx certbot python3-websockets python3-protobuf`. The last two are the smoke's. Where the
  assistant is to run, `python3-venv` too.

## Install

```bash
sudo apt install ./jde-opchub_<version>_amd64.deb
tar xzf jde-opc-demo-<version>.tar.gz && cd jde-opc-demo-<version>
sudo ./install-demo.sh --email <the certbot account's address>
sudo /opt/jde-cpp/demo/smoke.sh --hub http://127.0.0.1:1967
```

`install-demo.sh` refuses a tarball of another version than the installed package. It runs in this order, so the 443
site never fronts a hub whose resources are not enforced, where every caller holds every right:

1. The 443 site out, on an upgrade, before anything changes.
2. The files: the emulator and the scripts to `/opt/jde-cpp/demo`, the settings and units under `/etc`.
3. The port-80 site, which answers certbot's challenge and redirects the rest. `certbot certonly --webroot` issues the
   first certificate over it. A certificate already at certbot's path is used as found.
4. The hub restarted on the demo's config: loopback, the guest, nginx as the trusted front.
5. `seed.sh certs`: each PLC's two certificates, made as its unit would, and the seed's own pair.
6. The five PLC units enabled and started. Each logs in to the hub, which enrolls it as `plc<N>`.
7. `seed.sh plant`, below, which runs `seed.sh access` first.
8. The assistant, where `/etc/jde-cpp/demo/chat.key` is, and off where it is not ([The assistant](#the-assistant)).
9. The 443 site.

It ends by checking that nginx's own logrotate file keeps the access log 14 days, and says so where it does not.

`seed.sh access` logs in as `demo-seed`, a certificate user of its own whose key only root reads, and:

- grants itself `owner`, the shipped role that holds every right on every resource;
- purges the package's bundled `OpcServer` connection, which the demo never serves;
- creates the `guest` user and the `visitor` role with the pages' reads, and puts the guest in it;
- creates `demo-plc`, Read on `users` and Create on `app/registration`, and puts the PLCs in it;
- enforces every resource, last.

`seed.sh plant` runs `seed.sh access` first, waiting for the five PLCs' users, a minute by default, and dies where one
has not logged in. Then it makes the plant as the same user, every resource enforced, `owner` holding every right:

- five connections, each named for its PLC's machine, `filler`, `capper`, `labeler`, `case-packer` and `palletizer`, on
  `opc.tcp://127.0.0.1:4842` to `:4846`, each with its PLC's applicationUri. `filler` is the default;
- one template, `machine`, over the PLC's five variables, with no threshold, so every change is stored;
- a group from it for each connection, of the same slug;
- the reasons: Jam 1, Starved 2, Fault 3, Changeover 10, Cleaning 11 and No orders 20;
- the `plant` calendar in `America/New_York`: three eight-hour shifts from 06:00 every day, a half-hour break in each;
- the five machines, each on its group and the calendar, its rows starting at the seed's run;
- the site, `plant`, with its two lines, `bottling` and `packing`;
- the site's floor, from `floor.json` beside the script;
- the four torque tools, `tool1` to `tool4`: a connection of kind Open Protocol each, on
  `open-protocol://127.0.0.1:4545` to `:4548`, the tightening station PLC 1 to 4's process holds, and a group of its
  own over its results, with no template. A tool is no machine, so it is on no line and not on the floor;
- the flow, `tool-quality`, from `flow.json` beside the script, deployed as the seed's user: each tool's NOK rate
  over its last 50 rundowns and its mean torque over its last 20, eight variables on the hub's own flow server, the
  connection `flow-server`, and a group, `tool-quality`, over them.

Every step is looked up by slug first, so a second run changes nothing and a partial one is finished by the next.

- **What the owner edits is kept.** An upgrade's seed doesn't undo an edit made on the page.
    - A machine is found by its group, so one renamed keeps its new slug.
    - The calendar's shifts are made only where it has none. One with any is the owner's.
- **The floor.** `floor.json` is the floor editor's export. To change the shipped floor, edit it on the page, export
  it, and replace the file in the repository.
    - A floor with no shape takes the file's.
    - A floor with any shape is kept as the editor left it, a shape deleted on the page included. A run that died
      part-way through the floor leaves it part-made: delete its shapes on the page and run `seed.sh plant` again.
- **The flow.** `flow.json` is the flow editor's Export. To change the shipped flow, edit it on its page, deploy,
  export it, and replace the file in the repository.
    - A flow with no version takes the file's graph, deployed.
    - A flow with a version is kept as its last deploy left it. For the file's again, purge the flow on its
      Properties tab and run `seed.sh plant`: its trace goes with it.
    - The group's members are the file's variables. One a later deploy no longer writes stays, and stores nothing.

## The first sign-in

The admin signs in with Google, through an SSH tunnel: the hub's client id is registered for `http://localhost:1967`
alone, and the public page offers no sign-in.

1. `ssh -L 1967:127.0.0.1:1967 <the box>`, then browse to `http://localhost:1967`. The page comes straight from the
   hub, which has no `config.json`, so it keeps its sign-in.
2. Sign in with Google. The first sign-in enrolls the user, with no role.
3. On the box: `sudo /opt/jde-cpp/demo/seed.sh grant <the Google address>`. The user is now an `owner`.

The owner's half of the smoke from the admin's machine, through the tunnel, takes a signed-in browser's session:
`JDE_SESSION=<session> ./smoke.sh --hub http://localhost:1967`.

## Upgrade

```bash
sudo systemctl stop nginx
sudo apt install ./jde-opchub_<version>_amd64.deb
tar xzf jde-opc-demo-<version>.tar.gz && cd jde-opc-demo-<version>
sudo ./install-demo.sh
sudo /opt/jde-cpp/demo/reset.sh --yes     # until the first release, where it changed the tables or the history's files
sudo /opt/jde-cpp/demo/smoke.sh --hub http://127.0.0.1:1967
```

- From a release before the flow: an `Opc.Hub.Demo.jsonnet` edited on the box is kept, and still hides the gateway's
  `flows` block. `seed.sh plant` then stops at the flow, naming the `flow-server` connection it lacks. Take the
  release's `.new` for the file, which also sets the trace's days and cap, restart the hub, and run `install-demo.sh`
  again.
- From a release before the historian's retention: `install-demo.sh` removes the old timer, and an
  `Opc.Hub.Demo.jsonnet` edited on the box is kept, with no `retention` for the history, which then keeps every
  day. Take the `hist+:` line from the release's `.new` and restart the hub.
- From a release whose PLC connections were `plc1` to `plc5`: rename them before `install-demo.sh`, or its seed makes
  five more beside them, the default among them. The page can't change a connection's slug, and its login provider
  carries the slug too, so it is done in the database, with the hub stopped.

  The script also adds the floor's `version` column where the database has none. The hub adds no column to a table that
  exists, and without this one the floor's page fails. From a build of 2026-12-20 or later no other table changed, so
  the reset isn't needed and the history is kept:

  ```bash
  sudo systemctl stop jde-opchub
  sudo python3 - <<'EOF'
  import sqlite3
  db = sqlite3.connect( '/var/lib/Jde-Cpp/OpcHub/OpcHub.db' )
  names = [ 'Filler', 'Capper', 'Labeler', 'Case packer', 'Palletizer' ]
  for n, name in enumerate( names, 1 ):
      slug = name.lower().replace( ' ', '-' )
      db.execute( 'update gateway_server_connections set slug=?, name=? where slug=?', (slug, name, f'plc{n}') )
      db.execute( 'update access_providers set slug=? where slug=?', (slug, f'plc{n}') )
  if 'version' not in [c[1] for c in db.execute( 'pragma table_info(gateway_oee_floors)' )]:
      db.execute( 'alter table gateway_oee_floors add column version INTEGER' )
  db.commit()
  EOF
  sudo systemctl start jde-opchub
  ```
- nginx stops first. The package's upgrade restarts the hub, and a table a release adds ships unenforced until the
  seed runs. `install-demo.sh` starts nginx on port 80 alone, runs the seed, and enables the 443 site last.
- Until the first release, a release may change the database's tables or the historian's files with no conversion.
  Where it did, take the reset, below, after `install-demo.sh`.
    - Where `install-demo.sh` stopped because the hub does not start on the old database, reset, then run
      `install-demo.sh` again: it enables the 443 site.
- A file under `/etc` that was edited on the box is kept. The release's copy lands beside it as `.new`, and the script
  names each one: merge by hand.

## Reset

```bash
sudo /opt/jde-cpp/demo/reset.sh --yes
sudo /opt/jde-cpp/demo/smoke.sh --hub http://127.0.0.1:1967
```

The plant from nothing. Until the first release no database or historian file has to survive a change.

- It removes the hub's database, `/var/lib/Jde-Cpp/OpcHub/OpcHub.db`, the historian's directory,
  `/var/lib/Jde-Cpp/OpcHub/hist/opc-gateway`, and the flows' traces, `/var/lib/Jde-Cpp/OpcHub/flows/opc-gateway`.
  Every machine's figures and history start again, and the flow's trace.
- It keeps the certificates, the settings and the logs. Each PLC is enrolled again by its next login, and the admin by
  the next sign-in: run `seed.sh grant <the Google address>` after it.
- The order is the install's: the 443 site out, the units stopped, the three removed, the hub and the PLCs started, the
  seed whole, and the 443 site back last.
- Where the 443 site was on, a reset that fails part-way leaves `/var/lib/Jde-Cpp/OpcHub/reset-fronted`, so the run
  that finishes it puts the site back.
- Without `--yes` it says what it would remove, and removes nothing.

## The smoke

```bash
sudo /opt/jde-cpp/demo/smoke.sh --hub http://127.0.0.1:1967     # on the box, after every deploy
./smoke.sh                                                       # from anywhere else:  the public name
./smoke.sh --quick                                               # the watch's:  seconds
```

Each check is a line, `ok` or `FAILED`, and the exit is 0 when none failed. It needs `curl`, `python3`,
`python3-websockets` and `python3-protobuf`, and `smoke.py` and `proto/` beside it: copy the three out of the tarball's
`opt/jde-cpp/demo` to run it elsewhere.

- **The front.** The certificate, port 80's redirect, the page with its three headers, and `config.json`: the page's
  own port, no sign-in, Access and Applications closed, and `home` the plant's floor under a gateway the hub has.
- **The charts.** The site answers Highcharts' `highstock.js`, below. `--quick` does not ask for it.
- **A visitor.** A call with no session is given the guest's. The guest reads the ten connections, the five PLCs',
  the four tools' and the flow server's, each with whether it is up and with no sessions or clients, and the plant.
  It is refused users, sessions, logs, a connection's last error and its client of one, the processes' details and
  every write tried.
- **The plant.** Each line's figures by shift, each machine's engine live and its count's history, and the floor
  offering the guest no Edit.
- **The floor**, in `--quick` too. The guest reads the plant's floor and its shapes by the columns the page asks. One the
  database lacks, after an upgrade that did not add it, fails here: the hub starts without it, and the page a visit lands
  on does not.
- **The tools.** Each tool's group holding a result, a tightening id, and the guest's `EnableTool` refused by the
  tool's own server, `BadUserAccessDenied`: a command takes Execute on an enforced group's row, and the seed
  enforces none, so nobody on the box sends one.
- **The flow.** The guest reading the flow, deployed and enabled, and its graph; its group holding a mean torque of
  tool 1's; and the guest's inject refused. The inject names a node that is no inject node, so one let through
  answers 400 and sends nothing.
- **The socket**, `smoke.py`: what the floor page does. A guest's socket on `/opc` takes its session and subscribes
  each machine, each line and the site, eight subscriptions on the seeded plant.
    - A machine's state is read from its ack. Unknown fails: no engine runs it.
    - A machine that runs in planned time and has not counted for 30 s and three of its cycles fails. Its PLC, or the
      collector's session on it, is down: until the collector is back the machine reads as it last was.
    - The Filler, which counts every second, is given 11 s to push its figures. In a stop or a break it is not
      waited on.
- **The owner**, with `--hub`: the hub answering the page with no `config.json`, `users` read, the ten connections
  Connected, and the floor offering Edit.
- **The assistant**, where `config.json` names it: its status, which costs nothing, on. In `--quick` too, so the watch
  sees an assistant that turned itself off. `--chat` asks it a question, which costs a few cents
  ([The assistant](#the-assistant)).
- `--quick` is the certificate, the page, `config.json` answering as JSON, the assistant's status, the floor and the
  socket alone.
- `--url <site>` checks another site than `https://demo.opcuahub.com`, as the watch's `DEMO_URL` does.
- `--resolve <address>` dials the name at an address, before the DNS records exist. `--insecure` takes any
  certificate, and says the certificate was not checked.

The floor itself is checked in a browser: `https://demo.opcuahub.com` lands on the floor, every machine outlined and
its figures moving, and the browser's console shows no error.

## The charts

```bash
sudo /opt/jde-cpp/demo/highcharts.sh         # once the licence is held
/opt/jde-cpp/demo/highcharts.sh --check      # there, missing, or another release's
```

The OEE pages' charts and the History tab's trend draw with Highcharts Stock, an add-on. Its licence is a commercial
one, so neither the package nor the tarball carries it, and the site's owner holds the licence a public site needs.

- `highcharts.sh` fetches the `highcharts` npm package at the version this release's site is written against, checks
  it against that version's integrity, and lays its `esm` folder, the minified modules alone, at
  `/opt/jde-cpp/web/addons/highcharts/esm`. A page loaded after it draws its charts.
- Without the add-on each of those pages says the chart is not installed and shows its tables, the browser's console
  shows a 404 for it, and the smoke fails on it.
- `--from <highcharts-<version>.tgz>` takes a tarball already on the box, checked the same way.
- A package upgrade leaves the folder. `install-demo.sh` ends by saying whether the add-on is there and of this
  release's version: run `highcharts.sh` again where it is another's.
- `highcharts.sh --remove` takes it out.

## Operating

| what | where |
|---|---|
| the site's `config.json` | `/etc/jde-cpp/demo/config.json`: the port, the banner, `login` false, `home`, the page a visit lands on, `closed`, the sections the public page does not offer, Access and Applications, and `chat`, the assistant's path, which the release's file does not name ([The assistant](#the-assistant)). An edit shows at the next page load |
| the nginx sites | `/etc/jde-cpp/demo/nginx-demo-80.conf` and `nginx-demo.conf`, linked from `/etc/nginx/sites-enabled`, and the assistant's location, `nginx-demo-chat.conf`, which `nginx-demo.conf` includes. After an edit: `sudo nginx -t && sudo systemctl reload nginx` |
| the assistant | `/etc/jde-cpp/demo/chat.json`, its key `chat.key` beside it, the unit `jde-demo-chat`, its ledger and transcripts under `/var/lib/jde-demo-chat`, the transcripts' clean `/etc/tmpfiles.d/jde-demo-chat.conf` ([The assistant](#the-assistant)) |
| a PLC's figures | `/etc/jde-cpp/apps/OpcServer/emulator/config/demo/plc<N>.jsonnet`, then `sudo systemctl restart jde-plc@<N>` |
| the hub's config | `/etc/jde-cpp/apps/OpcHub/config/Opc.Hub.Demo.jsonnet` and `args/demo/args.libsonnet`, run by the drop-in `/etc/systemd/system/jde-opchub.service.d/demo.conf` |
| the logs | `journalctl -u jde-opchub`, Warning and above; every level in `/var/lib/Jde-Cpp/OpcHub/Opc.Hub.log` and on the Logs page. `journalctl -u 'jde-plc@*'`. `/var/log/nginx`, kept 14 days by the nginx package's `/etc/logrotate.d/nginx` |
| the history's retention | `retention` of `gateway.hist` in `Opc.Hub.Demo.jsonnet`, ninety days: the hub removes the history's days older than that, a minute after its start and at each midnight UTC. Its line is in `Opc.Hub.log` and on the Logs page |
| the data | `/var/lib/Jde-Cpp`: `OpcHub/OpcHub.db` the database, `OpcHub/hist/opc-gateway/` the machines' history, a directory a day, `OpcHub/flows/opc-gateway/` the flows' traces, a directory a flow, `PlcEmulator.plc<N>/` and `PlcEmulator.plc<N>.opc/` each PLC's certificates, `DemoSeed/` the seed's |
| the plant | `/opt/jde-cpp/demo/seed.py`'s tables, `floor.json` and `flow.json`. `sudo /opt/jde-cpp/demo/seed.sh plant` makes what is missing |
| the certificate | certbot's timer renews it over port 80, and `/etc/letsencrypt/renewal-hooks/deploy/jde-demo` reloads nginx. `sudo certbot renew --dry-run` checks it |

- **Enforced resources.** A resource is enforced while its row is live, and unenforced means every right for every
  caller, the guest included. Run `sudo /opt/jde-cpp/demo/seed.sh access` after anything that adds a resource.
- **A PLC out of `demo-plc`.** Each PLC looks a session's certificate up as its own hub user, a read of `users`. Out
  of the role it refuses the hub's collector, `BadIdentityTokenInvalid` on its connection, and its machine's history
  stops. `seed.sh access` puts it back, and the collector returns within two minutes.
- **Retention.** The hub removes a day's history once it is ninety days old: every group's files of that day, and
  a month or a year that empties. The OEE rows are the database's, and kept.
    - The figure is `retention` of `gateway.hist` in `Opc.Hub.Demo.jsonnet`: whole years, months, weeks and days, as
      `P90D` or `P6M`, two days or more. One that doesn't read stops the hub at its start, with an error in the
      journal, as any `hist` key does. After an edit, restart the hub.
    - Ninety days is every group's. The ten write some 13 MB a day, so some 1.2 GB. No group has a figure of its
      own, and `zip` beside `retention` is off: at that size the demo needs neither
      ([#727](https://github.com/Jde-cpp/opc-hub/issues/727)).
    - It runs a minute after the hub's start and at each midnight of the gateway's `hist.timeZone`, UTC unless the
      hub's config sets one.
    - A sweep that removes a day writes a line at Information, in `Opc.Hub.log` and on the Logs page: the days it
      removed and their bytes. One that removes none writes nothing.
    - A clock that is ahead removes nothing: while the newest day before today's is itself older than ninety days,
      the hub says so at Warning and waits for the next midnight.
- **The flow's trace** has its own figures. The gateway trims it, at its start and at each day's roll, midnight in
  `hist.timeZone`: the seven days before today's, and 1 GiB over every flow, oldest first. The demo's flow writes some
  82 MB a day, every hop of every message, so some 0.66 GB over the eight day files kept.
    - The two figures are `retention` and `maxSize` of `gateway.flows` in `Opc.Hub.Demo.jsonnet`. A size is bytes, or a
      whole number of `KiB`, `MiB` or `GiB` with no space, as `1GiB`. A figure that doesn't read keeps the block's
      default, 30 days or 10 GiB, with a Warning in the journal. After an edit, restart the hub: the roll runs at its
      start.
    - A roll that removes a day writes a line at Information, in `Opc.Hub.log` and on the Logs page: the days it removed
      and the bytes that stay. One that removes none writes nothing.
    - A replay's trace is written into the days it replays. A run over days older than the seven loses its trace at the
      next roll, a midnight or a start, and stays listed on the flow's pages with none.
- **The log's archive**, the Logs page's, under `/var/lib/Jde-Cpp/OpcHub/opc-hub`, a directory a day, keeps a
  year of days, the default of `retention` under `logging.proto`, and past a month only a day's Information and above and
  its exceptions' Debug, the default of `trim` beside it. The demo's overlay sets neither.
  `Opc.Hub.log` rolls at a start and at 10 MB, and keeps three.
    - A day is some 0.24 MB before the opening, so a year is some 90 MB. Visitors will add to it.
    - A sweep that trims writes a line at Information, in `Opc.Hub.log` and on the Logs page: the days, the entries and
      the bytes it removed.
- **nginx's access log** holds each visitor's address. The nginx package's logrotate file keeps it daily for 14 days:
  `install-demo.sh` checks that file and `logrotate.timer`, and replaces neither.
- **The hub's files.** The drop-in gives the hub 65,536 open files. A visitor is two sockets, and one on a PLC's node
  browser a session to the PLC besides.
- **A PLC's sessions.** A PLC takes 200 sessions, the collector's among them, and a visitor's ends two minutes after
  its last use. Past that a visitor on its node browser is refused, `BadTooManySessions`, and the collector keeps
  its own.
- **A tool's sessions.** A tool's nodes are served by the hub itself, a server per connection on loopback 4870 and
  the row's id, which takes open62541's own 100 sessions: no setting raises it. Past that a visitor on a tool's node
  browser is refused the same way, and the collector keeps its own.
- **A tool after its PLC's restart.** The station is PLC 1 to 4's process, so a restart of `jde-plc@<N>` starts its
  tightening ids again at 1. The hub's driver writes the new run by its time and counts one in the connection's
  `_Op.LostResults`.
- **The policy.** `nginx-demo.conf` sends it as `Content-Security-Policy`, enforced. The comment above that line says
  how to have its reports and block nothing.
    - One thing it refuses is known, and the pages work without it: `long`'s WebAssembly, on every page, with no line
      in the console.
- **Back to the package's hub:** `sudo systemctl revert jde-opchub && sudo systemctl restart jde-opchub`, and
  `sudo systemctl disable --now jde-plc@{1,2,3,4,5} jde-demo-chat`. Remove the two links
  under `/etc/nginx/sites-enabled` first: the package's unit listens on every interface.

## The assistant

The demo's chat assistant, [`chat/spec.md`](../../../../docs/chat/spec.md), built in
[`chat/plan.md`](../../../../docs/chat/plan.md). A visitor asks about the product and the plant in a panel of the page,
and a service on the box answers on the Claude API, on the owner's credits.

- **The service**, `jde-demo-chat`: `/opt/jde-cpp/demo/chat/chat.py` in an environment of its own beside it, `venv/`,
  as the user `jde-chat`, in nginx's group. It listens on `/run/jde-demo-chat/chat.sock`, which nginx alone opens, and
  reads the plant from the hub on loopback as a guest.
- **nginx** sends `/chat/` there through `/etc/jde-cpp/demo/nginx-demo-chat.conf`, which the 443 site includes: six
  messages a minute an address past a burst of two, and a message of 8 KB at most.
- **The key** is `/etc/jde-cpp/demo/chat.key`, root's alone, which systemd hands the unit as a credential. Where it is,
  `install-demo.sh` lays the service and starts it. Where it is not, it takes the service off.
- **The page** offers the assistant once `config.json` names it, the owner's step and the last.

### The Console

The owner's, once, in the Anthropic Console (`chat/plan.md` *Phase 0*, 0.1):

- the workspace `demo-chat`, with a spend limit of $100 a month and an email alert at $50;
- the service account `demo-chat-box`, a member of `demo-chat`;
- the credits' auto-reload off, so the balance is the last ceiling.

### On

1. **The key.** In the Console, make a key for `demo-chat-box` in `demo-chat`, and paste it straight into the file on
   the box, never into a chat, an issue, a commit or another file:

   ```bash
   sudo install -d /etc/jde-cpp/demo
   sudo sh -c 'umask 077 && cat > /etc/jde-cpp/demo/chat.key'     # paste the key, Enter, then Ctrl-D
   ```

2. **The install.** `sudo apt install python3-venv`, then `sudo ./install-demo.sh` from this release's tarball, as an
   upgrade. Before it changes anything it checks that the key is a file of root's with no access for anyone else.
   Then it makes the user and the environment, from PyPI, `requirements.txt`'s packages by their hashes and binary ones
   alone, lays `chat.json` and the location, and starts the unit.
3. **The checks**, on the box, before the page offers it:

   ```bash
   sudo /opt/jde-cpp/demo/smoke.sh --resolve 127.0.0.1 --chat
   /opt/jde-cpp/demo/smoke.py chat --resolve 127.0.0.1 --question 'How is OEE calculated?'
   ```

    - The first is the whole smoke and one question, "Which machines are running?": its events in order, an answer
      naming a machine of the plant, and the ledger's totals before and after it, which must have moved. In the
      plant's half-hour break the answer may name none: ask again after it.
    - The second is a question the model answers from the help, with no tool, which must arrive a piece at a time:
      nginx holding it back is what it checks. An answer after a tool's read comes whole from the API.
    - Each question costs a few cents.
4. **On the page.** Add `"chat": "/chat"` to `/etc/jde-cpp/demo/config.json`. The Assistant button is on the navbar at
   the next page load. Walk it as a guest with the browser's console open: a suggestion answered, a question about a
   machine, New conversation, and no `[Report Only]` line.

### Off

Three ways, from the mildest:

- **`config.json`**: take `chat` out. The button is gone at the next page load, and the service runs on, unasked.
- **The unit**: `sudo systemctl stop jde-demo-chat`. An open panel says the assistant is off. A boot or the next install
  starts it again, so `sudo systemctl disable --now jde-demo-chat` keeps it off until the next install.
- **The key**: revoke it in the Console. The next question is refused, an Error in the journal, and the service is
  off until it restarts.

To take the assistant off the box: take `chat` out of `config.json`, `sudo rm /etc/jde-cpp/demo/chat.key`, and run
`install-demo.sh` again. The unit is stopped and disabled and the location removed, an edited one too.

### The spend

```bash
sudo /opt/jde-cpp/demo/chat/venv/bin/python /opt/jde-cpp/demo/chat/chat.py --spend --settings /etc/jde-cpp/demo/chat.json --state /var/lib/jde-demo-chat
```

- It prints the UTC day's and month's totals against the limits, $10 and $100. At either the assistant is off,
  `budget`, until the next UTC day or month.
- The totals are the service's ledger, `/var/lib/jde-demo-chat/ledger.json`, priced by `chat.json`'s table. The bill is
  the Console's cost page for `demo-chat`. Each month, read the two side by side.
    - A model with no row in the table, a fallback's, is priced at the dearest row and logged as a Warning.
    - The workspace's limit is the ledger's own month, so either can stop the assistant first. Anthropic's turns it off,
      `budget`, until the next UTC month.
    - A ledger that cannot be read counts as spent: the assistant is off until the file is removed or the month turns.
- `journalctl -u jde-demo-chat` has a line for each turn, with its model, calls, tokens, cost and how it ended, and one
  for each message refused before its turn, `refused before a turn:  rate`, by the kinds of
  [What a visitor reads](#what-a-visitor-reads). Neither has an address.

### The transcripts

- `/var/lib/jde-demo-chat/transcripts/<day>.jsonl`, root's to read: each turn's question, answer, the tools it read,
  its cost and how it ended, with no address. What visitors ask is the best account the demo gives of what the product
  fails to explain.
- A day's file goes 12 days after its last line, by `/etc/tmpfiles.d/jde-demo-chat.conf` and the system's daily clean,
  `systemd-tmpfiles-clean.timer`, whether the service runs or not, so no line is kept past the notice's 14 days. The
  service's own sweep, at `chat.json`'s `transcriptDays`, takes them sooner only where that is below 12. To keep them
  longer, change both, and the notice.

### The model and the prices

- `/etc/jde-cpp/demo/chat.json` holds the model and its effort, the notice, the suggestions, the limits and the prices,
  a row per model in dollars per million tokens. After an edit: `sudo systemctl restart jde-demo-chat`, which forgets
  every conversation.
- A price Anthropic changed is changed in its row the same day, else the ledger drifts from the bill.
- Another model is chosen by a run of the eval first (`chat/plan.md` *Phase 3*).
- An upgrade keeps an edited `chat.json` and lays the release's beside it as `chat.json.new`.

### What a visitor reads

The panel has a sentence for each kind of error.

| kind | when |
|---|---|
| `busy` | four answers being written at once, a message in a conversation whose last answer is still being written, an address's being written reaching three with those refused that day, or the API overloaded or rate-limited |
| `rate` | from one address, a seventh message in a minute, nginx's 429, a 21st in a UTC day, or any after three answers the API refused that day, the service's |
| `length` | a message over 300 characters, or a body over 8 KB, nginx's 413 |
| `turns` | a conversation at its 20 messages or 100,000 tokens, or one the API refused; New conversation is the way on |
| `budget` | the ledger's day or month spent, or a spend limit at Anthropic |
| `refused` | the model declined, its fallback too |
| `off` | the unit stopped, nginx's 502; the key or the account refused, until a restart; or three failed turns in a row, for ten minutes |
| `failed` | anything else, or 120 s passing |

### A visitor who breaks Anthropic's usage policy

Anthropic holds the account to answer for what visitors send through its key, and can warn, throttle, suspend or end its
access. Its warnings count across the whole API account.

- The API's own classifiers refuse such a request, `refused`. An address whose answers were refused three times in a
  UTC day is refused the rest of it, `rate`, and the journal has a Warning, with no address: `addressRefusalsPerDay` in
  `chat.json`. An answer the fallback gave after the model declined is not counted. Each of an address's answers being
  written counts toward the three until it ends, as it may be refused too, a message past that being `busy`, so no
  address passes them.
- Each call carries `metadata.user_id`, a hash of the conversation's id, so Anthropic can tell one conversation's
  requests from the rest. It names no visitor.
- On a warning from Anthropic, read the days' transcripts for what was asked, and take the assistant off, [Off](#off),
  until it is understood.

### Privacy

What a visitor types into the assistant is sent from the box to Anthropic, to answer it. By Anthropic's terms, read
2026-12-05, it deletes an API request's inputs and outputs within 30 days, or keeps them up to 2 years where its
systems flag one under the usage policy, and does not train its models on them. The notice above the panel says so:
`chat.json`'s `notice`, checked against the terms when they change. The page still loads nothing from a third party,
and a visitor who never opens the panel sends nothing.

## Watching

Two checks from outside the box.

- **A hosted monitor**, the owner's account with any provider. It fetches `https://demo.opcuahub.com/` every five
  minutes and expects a 200, and it reads the certificate's expiry, alerting two weeks ahead: certbot renews at 30
  days left, so less than that is a renewal that failed.
- **The Demo Watch workflow**, [`demo-watch.yml`](../../../../.github/workflows/demo-watch.yml), for the socket, daily
  at 13:00 UTC. On a GitHub-hosted runner it takes `smoke.sh`, `smoke.py` and `proto/` from the latest release's demo
  tarball and runs `smoke.sh --quick` against the public name.
    - It runs while the repository variable `DEMO_WATCH` is `on`: Settings, Secrets and variables, Actions,
      Variables. Set it once the box runs a release that carries the tarball. Clear it while the box is down on
      purpose.
    - `DEMO_URL`, where set, is the site in place of `https://demo.opcuahub.com`.
    - A failed run is mailed by GitHub to whoever last changed the workflow's schedule, under their notification
      settings: Notifications, Actions, failed workflows.
    - GitHub's schedule runs late under load, and stops after 60 days with no commit to the repository.

On the box, `journalctl -u jde-opchub --since yesterday` is what went wrong, the hub writing Warning and above there.
A start writes some sixty lines there: the security policies the hub's certificate cannot carry, the PLC certificates
that name no address, and each PLC refusing the collector until its own login is back.

## The soak

A week on the box before the name is published, the 443 port held to the admin's addresses. The charts' add-on is
laid first, so the week's policy reports are the site's as it will open.

- **Twice a day**, from outside the box: `./smoke.sh`.
- **Daily**, on the box: the hub's and the PLCs' journals since the day before, and the retention's line on the
  Logs page.
- **The figures.** Each machine is to read an OEE between about 60 and 85 percent over a shift, and the two lines
  apart. Read them on the OEE dashboard by shift, as the owner through the tunnel.
    - A machine's figures are its overlay's, `plc<N>.jsonnet`: `stops`, each a mean gap with its shortest and
      longest, or a time of day with its length; `slow`, a time of day, a length and a factor on the cycle; `reject`.
      A stop under two minutes is a small stop, a performance loss. A longer one is an availability loss.
    - After an edit: `sudo systemctl restart jde-plc@<N>`. The minutes after a restart read a performance over
      100 percent, the gap's counts landing when the collector is back, so judge a change by the next whole shift.
    - A figure that settles goes into the repository's overlay and the spec's table, so the next release ships it.
- **Visitors on a PLC's node browser**, on the box:

  ```bash
  /opt/jde-cpp/demo/smoke.py guests 150                         # 150 visitors on the Filler's PLC, held a minute
  /opt/jde-cpp/demo/smoke.py guests 300 --connection labeler    # past a PLC's 200 sessions
  ```

  Each is a guest's session at an address of its own, a socket and a subscription to the machine's five variables,
  straight at the hub: nginx would hold one address to 20 sockets. It says how many were taken and what refused the
  rest.
    - Watch the collector meanwhile, as the owner: the Connections tab, or
      `serverConnections{ slug connectionStatus{ name error } }`. The machine's count keeps arriving every second.
    - 150 are all taken. Of 300, 199 are, and the rest are refused `BadTooManySessions`.
- **The policy.** It is enforced, so a violation is blocked, and is a line in the browser's console. As a guest, with
  the console open, walk the floor, a machine's panel and its links, the OEE dashboard, a line's and a machine's OEE
  pages, a node's History tab, the flow's tabs, a tool's group, the assistant, and the help.
    - One refusal is a visitor's own and not the policy's: a group's page is refused the gateway's endpoint, one 403
      in the console. The Connections list shows its Sessions and Clients columns blank.

## The opening

In this order, once the soak's week is clean.

1. **No advisory open.** Every security advisory filed since the release's pre-auth review is closed or published:
   the repository's Security tab, Advisories, shows no draft and no triage.
2. **The charts.** The licence a public site needs is held, and `highcharts.sh --check` says the add-on is on the
   site at this release's version.
3. **`home`.** `/etc/jde-cpp/demo/config.json` names it, the plant's floor, as the release's file does. An edited file
   on the box takes it from `config.json.new`. The smoke checks it.
4. **The policy enforced.** The release's [`nginx-demo.conf`](../linux/nginx-demo.conf) enforces it, and the upgrade
   lays that file. `curl -sI https://demo.opcuahub.com/` shows `content-security-policy`, with no `-report-only`. Walk
   the soak's pages again as a guest: none is broken, and the console has no refusal of the policy's.
    - Where the box's `nginx-demo.conf` was edited, the upgrade keeps it and lays the release's beside it as `.new`.
      Take the policy's line from it by hand, then `sudo nginx -t && sudo systemctl reload nginx`.
    - The admin's page through the tunnel comes straight from the hub and never meets the policy.
5. **The smoke**, from outside the box, green.
6. **The watch on:** the hosted monitor made, and `DEMO_WATCH` set to `on`.
7. **The firewall** opens 443 to everyone, and the name is published.