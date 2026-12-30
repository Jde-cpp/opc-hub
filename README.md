# opc-hub

[![Linux](https://github.com/Jde-cpp/opc-hub/actions/workflows/linux-ci.yml/badge.svg?branch=main)](https://github.com/Jde-cpp/opc-hub/actions/workflows/linux-ci.yml?query=branch%3Amain)
[![Win11](https://img.shields.io/github/check-runs/Jde-cpp/opc-hub/main?nameFilter=Win11&label=Win11)](https://github.com/Jde-cpp/opc-hub/actions/workflows/win11-ci.yml?query=branch%3Amain)
[![Win2025 Deps](https://github.com/Jde-cpp/opc-hub/actions/workflows/win2025-deps.yml/badge.svg?branch=main)](https://github.com/Jde-cpp/opc-hub/actions/workflows/win2025-deps.yml?query=branch%3Amain)
[![Win2025](https://img.shields.io/github/check-runs/Jde-cpp/opc-hub/main?nameFilter=Win2025&label=Win2025)](https://github.com/Jde-cpp/opc-hub/actions/workflows/win2025-build.yml?query=branch%3Amain)
[![Linux Release](https://github.com/Jde-cpp/opc-hub/actions/workflows/linux-release.yml/badge.svg)](https://github.com/Jde-cpp/opc-hub/actions/workflows/linux-release.yml)

OPC Hub is an Angular web front end over OPC UA servers, with a C++ back end.

**Live demo: [demo.opcuahub.com](https://demo.opcuahub.com/)** - an emulated bottling plant, read-only, no login needed.

- [The plant's map](https://demo.opcuahub.com/apps/gateways/OpcHub/lines/plant/floor) - its five machines, each outlined
  by its state and showing its OEE, live.
- [Historian values](https://demo.opcuahub.com/gateways/OpcHub/tool1/Objects/2~Result/2~Torque) - a tightening
  tool's recorded torques, as a trend and a table.  Open the page's **History** tab.
- [A flow](https://demo.opcuahub.com/apps/gateways/OpcHub/flows/tool-quality) - the results of four tools turned into a
  reject rate and a mean torque for each.
- [Open Protocol node values](https://demo.opcuahub.com/gateways/OpcHub/tool1/Objects/2~Result) - a tightening
  controller's last result, read over Open Protocol and browsed as OPC UA nodes: torque, angle, limits and VIN.

OPC Hub browses a server's address space and reads, writes and subscribes to its nodes.

It also records node values over time, and shows that history as a table and, with the Highcharts add-on, a trend.

It works out each machine's OEE from those records and a shift calendar, and maps a plant's floor with each machine
outlined by its state.

Its flows run on the gateway: nodes wired on a canvas, from a source such as a node's data change, through filters and
JavaScript, to a sink such as a derived variable.

Users, groups, roles and resources say who may reach what.

The site talks to the back end over GraphQL and a protobuf websocket.

The database is SQLite by default.  MySQL and SQL Server are also supported.

An OPC UA server of our own, `Jde.Opc.Server` on [open62541](https://www.open62541.org/), ships beside it as a first
connection.

![The plant's floor, each machine outlined by its state, the Capper's figures in the panel](docs/images/plant.png)

<table>
<tr>
<td width="33%"><a href="docs/images/node-view.png"><img src="docs/images/node-view.png"
  alt="A machine's node page: its five variables, subscribed and live"></a></td>
<td width="33%"><a href="docs/images/historian.png"><img src="docs/images/historian.png"
  alt="The History tab: the Filler's speed over two hours, each drop a stop"></a></td>
<td width="33%"><a href="docs/images/flow.png"><img src="docs/images/flow.png"
  alt="A flow in the editor: Pump 1's rpm, filtered, turned into Hz and written to a derived variable"></a></td>
</tr>
<tr>
<td>A machine's variables, subscribed and live</td>
<td>A machine's speed over two hours, each drop a stop</td>
<td>A flow: an rpm, filtered, in Hz, to a derived variable</td>
</tr>
</table>

The plant, the node and the history are of five PLC emulators
([`apps/OpcServer/emulator`](apps/OpcServer/emulator/README.md)), which are built from the repo; the installers do not
ship them.  The flow reads the bundled server's Pump 1.

## Install

Each [release](https://github.com/Jde-cpp/opc-hub/releases) carries four assets:

- `OpcHubSetup-<version>.exe` - Windows.  Services for all users, or a per-user install without administrator rights.
- `jde-opchub_<version>_amd64.deb` - Ubuntu 24.04 or later, with systemd units.
- `jde-opchub-<version>-linux-amd64.tar.gz` - Linux without root, with `systemctl --user` units.
- `jde-opc-demo-<version>.tar.gz` - what the public demo's server adds to the `.deb`, not an install
  ([`apps/OpcHub/setup/demo/README.md`](apps/OpcHub/setup/demo/README.md)).

The installers use SQLite, created on the first start.  There is no database server to set up.

1. Install it: run `OpcHubSetup-<version>.exe`, or `sudo apt install ./jde-opchub_<version>_amd64.deb`.
2. Browse to http://localhost:1967/ (from another machine, `http://<hub>:1967/`, for an all-users or root install).
3. Log in.  With the **OPC UA Server** component the login is Google, and the bundled server is already a connection.
   Without it, add your own server under Applications > OpcHub > Connections while still signed out, have the two sides
   trust each other's certificates, then sign in as `<slug>\<user>` with that user's password on the server.  The site's
   *Overview* help walks it as *First steps*.

The full walk is [`apps/OpcHub/README.md`](apps/OpcHub/README.md) (Install).  It covers the install modes, the firewall
and ports, IIS or nginx in front, what each installer lays down and what an uninstall leaves behind.

Then read [`apps/OpcHub/setup/README.md`](apps/OpcHub/setup/README.md) for Windows and
[`apps/OpcHub/setup/linux/README.md`](apps/OpcHub/setup/linux/README.md) for the `.deb` and the tarball.

The [Code signing policy](CODE_SIGNING.md) says which Windows files are signed, who signs them, and what the
software sends over the network.

## What is here

| | |
|---|---|
| [`apps/OpcHub`](apps/OpcHub) | the product: the AppServer and the OpcGateway linked into one exe, its installers under `setup/` |
| [`apps/OpcGateway`](apps/OpcGateway) | the gateway role: OPC UA client sessions, browse/read/write/subscribe, the server connections and the OPC login |
| [`apps/AppServer`](apps/AppServer) | the application server: sessions, the app registry, log collection |
| [`apps/OpcServer`](apps/OpcServer) | our OPC UA server: the DI/IA nodesets plus a pumps demo address space; under `emulator/`, a PLC stand-in that feeds it moving values |
| [`libs`](libs) | `fwk` (coroutines, io, settings, logging, crypto), `db` (schema and query layer; sqlite, mysql and odbc drivers), `ql` (GraphQL over `db`), `access` (users, groups, roles, resources), `web` (HTTP and websocket client and server), `app` (the app protocol between services), `calendar` (the shift calendar), `opc` (the open62541 client wrappers under `shared/`, the UA server core under `server/`, the Open Protocol codec and session under `openProtocol/`), `historian` (node history), `oee` (OEE over the historian's records and the calendar), `flows` (the flow engine the gateway runs) |
| [`include/jde`](include/jde) | the libraries' public headers |
| [`web`](web) | the Angular site: four libraries, `spa` → `framework` → `access` → `opc`, the generated `proto` package, and the application under `web/opc/site` |
| [`build`](build) | the third-party superbuild (`build/CMakeLists.txt`), the cmake helpers and the shell build functions |
| [`extensions/jde`](extensions/jde) | a VS Code extension with the build-directory commands the workspaces use |
| [`.github`](.github) | the workflows and the self-hosted Linux runner's image |

The gateway and the AppServer still build standalone, for split deployments of N gateways per AppServer.

## Building

The build is C++26 and CMake 4.2.3 or later.  On Linux (Ubuntu 24.04 or later) the compiler is clang 23 with libc++.
On Windows it is LLVM's clang with the VS 2026 toolset's runtime, and openssl and sqlite3 come from vcpkg
([`vcpkg.json`](vcpkg.json)).

Every configure is a preset in [`CMakePresets.json`](CMakePresets.json), OS-split into `CMakePresets.Linux.json` and
`CMakePresets.Windows.json`.  The `-repos` presets build the third-party tree and the `-jde` presets build this repo.
Both compile with `-march=x86-64-v3 -mpclmul -maes` (`cpuFlags` in `CMakePresets.common.json`).

The `-repos` and `-jde` presets read `REPO_DIR`, the dependency root and **not** this checkout.  They set `CXX` to
`clang++` themselves.  The deps install under `$REPO_DIR/install/clang++/<Debug|RelWithDebInfo|Release>`.

The Linux presets set no build directory, so `-B` picks it.  By convention it is
`$JDE_BUILD_DIR/$JDE_COMPILER/<checkout>/<debug|release>`.

The Windows presets set it themselves under `$JDE_BUILD_DIR`, and also read `VCPKG_ROOT`.

```bash
# the third-party tree, once - fmt, spdlog, gtest, absl, protobuf, jsonnet, ryml, open62541 + its nodeset loader,
# quickjs-ng; the build dir is your choice, the install lands under $REPO_DIR/install
cmake -B $REPO_DIR/build/debug -S . --preset linux-clang-debug-repos && cmake --build $REPO_DIR/build/debug -j 8
# Boost and the sqlite amalgamation are built by build/boost-sqlite.sh

# the repo - `-B` is required: the Linux presets set no binaryDir
B=$JDE_BUILD_DIR/$JDE_COMPILER/opc-hub/debug
cmake -B $B -S . --preset linux-clang-debug-jde
cmake --build $B -j 8
# every suite at once, on in-memory sqlite, no db server; -DJDE_TEST_TIMEOUT=<s> sets the per-suite limit
cd $B && ctest -j --output-on-failure
```

The release build is `linux-clang-relWithDebInfo-jde` (`win-clang-release-jde` on Windows), which is what the installers
pack.  `build/buildFunctions.sh` wraps the same commands as `reconfig`, `build` and `compile` for the VS Code tasks.

To run the hub from the build tree, export the two variables the sqlite args expand.  ctest sets them itself.

`$JDE_DIR` is this checkout and `$B` is the build dir from above.  The `mkdir` covers a raw configure, which does not
make `runtime` the way `reconfig` does.

```bash
export REPO_SOURCE_DIR=$JDE_DIR REPO_BUILD_DIR=$(dirname $B)
mkdir -p $B/runtime/logs && cd $B/runtime
$B/apps/OpcHub/exe/Jde.Opc.Hub -c -tests -settings=$JDE_DIR/apps/OpcHub/config/Opc.Hub.jsonnet \
  -include=args/sqlite -arg path=<file>
```

### The site

`web/opc/my-workspace` is generated, not tracked: [`web/opc/scripts/setup.sh`](web/opc/scripts/setup.sh) scaffolds it
with `ng new`, links the four libraries and the site in, and runs `ng build`.  Then, from the workspace, `ng serve`
(http://localhost:4200, against a hub on 1967) and `ng test` (Vitest).

## CI and releases

| workflow | when | what |
|---|---|---|
| Linux | every push to `main`, or by hand on any branch | the self-hosted containerised runner ([`.github/docker`](.github/docker)): a Debug build and ctest |
| Win11 | by hand | the self-hosted Windows workstation: a Debug build and ctest |
| MySQL | by hand | the Linux runner: a Debug build, then the db-backed suites against the host's MySQL |
| SQL Server | by hand | the Windows workstation: a Debug build, then the db-backed suites against its SQL Server through ODBC |
| Win2025 Deps | by hand on `main`, before the first Win2025 run and after any dependency or preset bump | the hosted windows-2025 image: builds the third-party tree and caches it |
| Win2025 | a `20*` tag push, or by hand | the site, then the release build against the cached deps and the installer; fails if the cache is missing |
| Linux Release | a `20*` tag push, or by hand | the site on a hosted runner, then the release build, the `.deb` and the two tarballs on the self-hosted one |
| Web Tests | a pull request or a push to `main` that touches `web/`, a `.proto`, `apps/OpcGateway/src/types/ServerCnnctn.cpp`, `CMakePresets.common.json`, `build/common.sh`, `build/common-error.sh` or the workflow and its `build-web` action, or by hand | a hosted runner: the site's build, then `ng test` over every project |
| Chat Tests | a pull request or a push to `main` that touches the demo's chat service, a help page, a `*help-topics.ts`, `web/opc/site/app/app.config.ts`, `CMakePresets.common.json` or the workflow, or by hand | a hosted runner: the chat service's Python unit tests, from its hashed pins |
| Linked Issue | every pull request | fails one that closes no issue and is not `Part of #N` one, unless it carries the `no-issue` label |
| Runner Version Check | Mondays 13:00 UTC, or by hand | a hosted runner: fails when the runner version pinned in [`.github/docker`](.github/docker) is stale |
| Demo Watch | daily at 13:00 UTC while the `DEMO_WATCH` repository variable is `on`, or by hand | a hosted runner: `smoke.sh --quick` from the latest release's demo tarball, against the public demo |

A push of a `yyyy.MM.dd` tag runs Win2025 and Linux Release, which put all four assets on that tag's GitHub release.
It is a draft until it is published by hand ([Signing](apps/OpcHub/setup/README.md#signing)).

The version is `JDE_VERSION` in [`CMakePresets.common.json`](CMakePresets.common.json).

## License

Apache-2.0 - [`LICENSE`](LICENSE).  The notices of the third-party code inside the shipped binaries are in
[`THIRD-PARTY-NOTICES.txt`](THIRD-PARTY-NOTICES.txt), generated by `build/third-party-notices.sh`; the installers and
the site's About page carry it.