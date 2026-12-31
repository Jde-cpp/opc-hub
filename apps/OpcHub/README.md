# Jde.Opc.Hub

The AppServer and the OpcGateway in one process.

`Jde.App.ServerLib` and `Jde.Opc.GatewayLib` link into one exe, and `src/hubStartup.cpp` composes the two startups.

The gateway's app client is answered in-process (`src/HubAppClient.h`).  A split gateway logs in over loopback and a
websocket instead.

The standalone `Jde.App.Server` and `Jde.Opc.Gateway` still build, for split deployments of N gateways per AppServer.

| | value |
|---|---|
| exe / lib / tests | `Jde.Opc.Hub` / `Jde.Opc.HubLib` / `Jde.Opc.Hub.Tests` |
| `Process::AppName()` (service name, `connections{programName}`) | `Jde.OpcHub` |
| `Process::ProductName()` (`$(ProgramData)/Jde-Cpp/<product>`: certs, issued OPC certs, app data) | `OpcHub` |
| settings / log | `config/Opc.Hub.jsonnet` / `Opc.Hub.log` (derived by `Settings::FileStem()`) |
| port | 1967 (`/http`), shared by both roles |

The one port serves:

- `/` - the REST routes of both roles, and the AppServer's app-protocol socket.
- `/opc` - the gateway's OPC socket.
- `/graphql` - one endpoint over access, app and gateway.

Beside it, the gateway role serves its own OPC UA endpoint, `opc.tcp://<host>:4841` (`Opc.Gateway.jsonnet`
`gateway.server`, [`docs/servers/spec.md`](../../docs/servers/spec.md)).  A SCADA or a UA client browses what the hub
collects, with the hub's sessions behind it.

The endpoint presents the hub's own certificate.  It trusts the client certificates under
`<ProgramData>/Jde-Cpp/OpcHub/ssl/servers/clients`.  It writes a certificate it refuses to `ssl/servers/rejected`, for
you to move over.

The endpoint's user-name logins are `gateway.server.users`, in plain text at rest, as the collector's
`gateway.hist.credentials` are.  Put a secret through the `$(ENV)` expansion the key passcodes use
(`"$(OPERATOR_PASSWORD)"`), set in the service's environment.

## Run

Stop any split AppServer first.  Both listen on 1967.

Run the hub in the foreground from `<buildDir>/runtime`.  Export the two roots the args expand first; only ctest sets
them.

```bash
export REPO_SOURCE_DIR=$JDE_DIR REPO_BUILD_DIR=$(dirname <buildDir>)
../apps/OpcHub/exe/Jde.Opc.Hub -c -tests -settings=$JDE_DIR/apps/OpcHub/config/Opc.Hub.jsonnet -include=args/mysql
```

For sqlite, use `-include=args/sqlite -arg path=<file>`.

From a second shell, check both apps' routes on the one port:

```bash
curl -s localhost:1967/opcGateways
curl -s localhost:1967/ErrorCodes?scs=2150891520 && curl -s localhost:1967/GoogleAuthClientId
```

For the OPC path, also start the OpcServer with `apps/OpcServer/config/Opc.Server.Hub.jsonnet`.  It anchors the hub's
cert for its login.

## Config

`config/Opc.Hub.jsonnet` imports both production configs and picks every top-level key explicitly (jsonnet `+`
replaces whole sub-objects).  `config/args/<dialect>/args.libsonnet` mounts `access` + `app` + `gateway` in one
catalog with the split apps' table prefixes, so the hub runs against the data a split AppServer + gateway created.
The hub has no meta or sql of its own.  Its mounts point at `libs/access/config`, `apps/AppServer/config` and
`apps/OpcGateway/config`.

Certs:  `Process::ProductName()` (on Windows the `.rc`'s `JdeProductName`) puts the hub's tree under
`$(ProgramData)/Jde-Cpp/OpcHub`.

The OpcServer and the PLC emulator anchor the split AppServer's cert for their login TLS.  Against a hub each needs its
overlay, whose `caFile` is the hub's `OpcHub.pem`:

- `apps/OpcServer/config/Opc.Server.Hub.jsonnet`;
- `apps/OpcServer/emulator/config/Opc.PlcEmulator.Hub.jsonnet`.

The OpcServer's args already trust `certsDir("OpcHub")` for the gateway role's OPC client certs.

The installed args (`config/args/install`, and the OpcServer's) trust only what the installer ships:

- the hub trusts the OpcServer's dir;
- the OpcServer trusts the hub's.

To run the emulator or a split gateway against an installed product, add its dir to that args file (see the
comment there) and restart the service.  A listed dir that is never created logs a warning.

`access.guest`, off by default, names a user by slug.  A session nobody signed in to acts as that user, with its roles'
rights.  It is a public site's visitor ([`docs/demo/spec.md`](../../docs/demo/spec.md) *Guests*).

The hub resolves it at start and follows the user as it is created, restored, deleted or purged.  A slug naming no live
user is a start-up warning, and sessions stay anonymous until one appears.

`http.trustedProxies`, empty by default, lists the addresses of the fronts before the listener.  An nginx on the same
machine is `127.0.0.1`.

A request or a socket from a listed front is its caller's:  the last address of its `X-Forwarded-For` that is not a
listed front too.  So a session is tied to the visitor's address, and the sessions pages show it.  A peer not listed is
the caller itself, whatever the header says.

List addresses only, no names or ranges.  A listed address is believed, so list a front that appends the address it
accepted, as nginx's `$proxy_add_x_forwarded_for` does.

A value that is not a list is a start-up warning.  So, once, is a front on the same machine forwarding while none is
listed.  An overlay over the hidden key shows it only with `:::`.

The site reads an optional `config.json` beside its `index.html` before it starts
([`docs/demo/spec.md`](../../docs/demo/spec.md) *The public origin*):

- `applicationServer.port`, null for a hub reached on the page's own port, behind a front;
- `home`, a route the empty path goes to in place of the cards;
- `banner`, a line above every page;
- `login`, false for a site with no sign-in;
- `closed`, the sections the site does not offer, by their path, `[ "access", "apps" ]`:  neither a tile, a navbar
  entry nor a search result, and the url is Page not found.  A page under one at a path of its own stays, a gateway's
  under `apps`;
- `chat`, the path of a chat service on the page's own origin, `/chat`, which puts the Assistant button in the navbar
  ([`docs/chat/spec.md`](../../docs/chat/spec.md)).  Nothing in an install answers at one:  the service is the demo's.

No install ships one, and without it the site is as built.  [`setup/linux/nginx-demo.conf`](setup/linux/nginx-demo.conf)
is the demo's front, which serves one, and [`setup/demo/README.md`](setup/demo/README.md) the demo box's runbook.

## Tests

`Jde.Opc.Hub.Tests` (`tests/`) embeds the hub and an OpcServer on ports nothing else binds, so it runs beside a live
hub:

- the hub: http 1973, its OPC UA endpoint on opc.tcp 4976, and its flow server on opc.tcp 4977 (`FlowServerTests`);
- the OpcServer: http 1975, and opc.tcp 4975;
- a driver row's server: opc.tcp 5170 plus the row's id, against a test Open Protocol controller on 4745
  (`DriverTests`).

Run it with `ctest --timeout 300 -R Jde.Opc.Hub.Tests`.

`CalendarClientTests` covers the gateway role's cache of the shift calendars, filled and kept current in-process
([spec](../../docs/calendar/spec.md) *The client*).

[`apps/OpcGateway/soak/soak.sh`](../OpcGateway/soak/soak.sh) `--hub` soaks the hub.  `Jde.Opc.Hub` takes the AppServer's
and the gateway's place, on the soak's `config/Opc.Hub.Soak.jsonnet`.  The OpcServer, the client and the emulator take
their `*.Soak.Hub.jsonnet` overlays.

## Frontend

The endpoint is unchanged (`applicationServer` 1967).

The SPA discovers the gateway role through `/opcGateways`, on the same host and port.

It opens its OPC websocket on `/opc` (`Gateway.socketPath` in
[`gateway-service.ts`](../../web/opc/control/src/lib/services/gateway-service.ts)).  A standalone gateway ignores the
path, so one build serves both deployments.

The hub's one `connections{}` row (`Jde.OpcHub`) routes to the gateway page
([`app-resolver.ts`](../../web/framework/control/src/lib/services/resolvers/app-resolver.ts)).

## Install

The installers ship the hub, the OpcServer and the Web UI.

The hub serves the Web UI itself, so a browser needs nothing but the hub's port.

What each installer lays down, the service command lines and what an uninstall leaves behind are in:

- [`setup/README.md`](setup/README.md) - Windows.  An NSIS installer, `OpcHubSetup-<version>.exe`, built by
  `setup/build-setup.ps1`.
- [`setup/linux/README.md`](setup/linux/README.md) - the `.deb` and the per-user tarball.

The settings they ship:

- `config/args/install` - sqlite.  `args/install-sqlServer` and `args/install-mysql` are the by-hand SQL Server and
  MySQL variants.
- `config/args/install-user` - the Windows current-user install and the Linux tarball:  `args/install` with a loopback
  listen address.
- `apps/OpcServer/config/Opc.Server.Install.jsonnet`.

### Windows

1) Run `OpcHubSetup-<version>.exe`.  It is signed ([`CODE_SIGNING.md`](../../CODE_SIGNING.md)).  While its certificate is new,
   SmartScreen may still stop it on *Windows protected your PC*:  click **More info**, then **Run anyway**.
   - Install mode: **All users** registers the selected products as Windows services.  It needs administrator rights and
     installs the VC++ v14 x64 runtime when missing.
   - **Current user** installs under `%LOCALAPPDATA%\Programs` and runs the products from Start Menu shortcuts.  It
     needs no administrator rights.  When the runtime is missing it offers to install it, which asks for an
     administrator once.
   - Components:
     - the OPC Hub (`Jde.OpcHub`), required.  It is the AppServer and the OpcGateway in one process.
     - the OPC UA Server (`Jde.OpcServer`), optional.  It seeds the Web UI's login provider and the hub's default
       connection.
     - the Web UI.
     - Start at logon, current-user installs only, off by default.  It starts the selected products when you log on.
   - The finish page's "Start now" box starts the products; later, `net start Jde.OpcHub` / `net start Jde.OpcServer`,
     or the Start Menu shortcuts (a console window each).  The database is sqlite, one file per product under
     `C:\ProgramData\Jde-Cpp\<Product>`, created on the first start - no SQL Server, no setup script.
2) Browse to http://localhost:1967/ (the finish page's link).  From another machine, browse to `http://<hub>:1967/`;
   the page calls the hub by the name it was browsed by.
   - The all-users installer allows inbound TCP 1967 and 4841 (the hub's OPC UA endpoint) through Windows Firewall,
     and 4840 with the OPC UA Server.
   - A current-user install cannot open a port.  It listens on loopback only (no firewall prompt), so the products
     answer that machine alone.
   - For another machine, install for all users.  Or set `listenAddress: null` in both products' `args/install-user`
     (the hub's and the OpcServer's) and have an administrator open TCP 1967 and 4841 (and 4840 for the OPC UA Server).

   `https://<hub>:1967/` works too:  the hub answers TLS on the same port, and a page browsed that way calls it over
   https and wss.  Its certificate is self-signed for `localhost`, the machine's name and `127.0.0.1` (or your own
   pair - [`setup/README.md`](setup/README.md) "Notes"), so another machine's browser has to trust it first.
3) Log in.  Which login you have depends on step 1's components - [`setup/README.md`](setup/README.md) "First login":
   - **With the OPC UA Server component**, it is **Google**, seeded ready to use along with the bundled server as the
     default connection.  The site's origin must be registered under the OAuth client id the hub serves, which the
     project's default covers for `http://localhost:1967` only - any other host needs its own client id.
   - **Without it**, the login is **an OPC server's own**.  Adding the connection is what creates it:
     1. On [Applications](http://localhost:1967/apps) > the OpcHub card > *Connections* > *Add*, save the connection
        while still signed out.
     2. Have the two sides trust each other's certificates.
     3. Sign in as **`<slug>\<user>`**, for example `plant1\operator1`, with that user's password on the server.

     The Web UI's *Overview* help walks it as *First steps*.

4) Uninstall: Settings > Apps (a current-user install also has an Uninstall shortcut in its Start Menu folder).  The
   database, certificates and logs under `C:\ProgramData\Jde-Cpp` are left in place.

IIS is optional.  It serves the site instead of, or beside, the hub's own url.

- Windows features: Internet Information Services > World Wide Web Services > Common HTTP Features > *Static Content*
  and *Default Document*, nothing else.
- IIS Manager > Add Website: site name `OpcHub`, physical path `C:\Program Files\Jde-Cpp\Web` (the current-user
  install's `Web` dir), binding http, port 8071.

Reloading or bookmarking a route (`/login`, `/gateways`) is a 404 there until:

- the [URL Rewrite module](https://www.iis.net/downloads/microsoft/url-rewrite) is installed, and
- the `<rewrite>` rule in `Web\web.config` is uncommented.  It sends every path that is not a file to `index.html`.

The page then calls the hub's 1967 by the host it was browsed from.

### Linux

1) `sudo apt install ./jde-opchub_<version>_amd64.deb` (Ubuntu 24.04 or later).
   - The hub runs as the `jde-opchub` systemd service, on port 1967, under a `jde-cpp` account.
   - The OPC UA server is installed but not enabled:  `sudo systemctl enable --now jde-opcserver`.
   - The database is sqlite under `/var/lib/Jde-Cpp/<Product>`, created on the first start.
   - Without root, the tarball's `install.sh` installs under your account.  It runs the products as `systemctl --user`
     units (`--opcserver` for the server).  Like the Windows current-user mode, it listens on `127.0.0.1` only.
   - For another machine, use the `.deb`.  Or set `listenAddress: null` in both products' `args/install-user` (the hub's
     and the OpcServer's) and open TCP 1967 and 4841 (and 4840 for the server).
2) Browse to http://localhost:1967/ - the hub serves the site; the packaged nginx site on 8071 is optional
   (`sudo ln -s /etc/jde-cpp/nginx-opchub.conf /etc/nginx/sites-enabled/jde-opchub && sudo systemctl reload nginx`).
3) Log in, as above - Google with the OPC UA Server component, otherwise a connection's own `<slug>\<user>`.
4) Uninstall: `sudo apt remove jde-opchub` (`./install.sh --uninstall` for a per-user install); the data under
   `/var/lib/Jde-Cpp` (`~/.config/Jde-Cpp`) is left in place.  `apt purge` also removes the nginx site's link from
   step 2; after `apt remove`, `sudo rm /etc/nginx/sites-enabled/jde-opchub` if you made it.

### First run

With the OPC UA Server component, `Jde.OpcServer` is the hub's default connection.  Gateways in the Web UI lists it
under the hub's gateway.  Browse to a node to see its value:

- The Snapshot column shows its value.  The toolbar's Refresh button re-reads it.
- The checkbox beside it streams it.
- A value has a **Write** button beside it where the server reports the node writable for you.  It opens a dialog that
  writes the value.  A lock beside a cell says why it has no Write.

Every value in the shipped address space is static.  To see the stream, open the node in two browser windows, tick the
box in one and write a value in the other with its **Write** button.  The untouched window takes the new value through
the subscription.

`Jde.Opc.PlcEmulator` ([`apps/OpcServer/emulator/README.md`](../OpcServer/emulator/README.md)) moves values by
itself.  Neither installer packages it; build it from the repo and point it at the server.

Any other OPC UA server is a connection added under `/apps` > the OpcHub card > Connections > Add.  That server may
need to trust the hub's client certificate the first time.

Roles are seeded, but the first grant is manual.  Every resource ships unenforced, so the first user can make it.

## Not done here

- Source consolidation under this directory.