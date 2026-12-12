---
name: cpp-tests
description: How to run the Jde C++ GoogleTest suites — the required -settings and -tests/-ctest flags, the settings CLI flag table, which suites are sqlite-backed under ctest, the differing working directories for ctest vs direct runs, and how to filter down to a single test. Use when running, debugging, or configuring C++ tests in this repo.
---

# Running Tests (C++)

Tests use **GoogleTest**. Each test binary requires a `-settings=` argument pointing at a Jsonnet config. Per-library configs live at `libs/<lib>/tests/config/<Lib>.Tests.jsonnet` (and `apps/<app>/tests/config/<App>.Tests.jsonnet`).

A **test-mode flag is required** — `-tests` for direct runs, `-ctest` for ctest. They are equivalent except that `-ctest` also selects a compact console log pattern (`log/SpdLog.cpp`). One of them binds the `buildTarget`/`cwd`/`logsDir`/`windows` ext vars the configs read. Neither selects an import dir: a db-backed suite's config imports `args.libsonnet`, which only `-include=args/<dialect>` reaches. Without a test flag, jsonnet evaluation fails and the binary starts with an `{"error":…}` settings object. Test output is cwd-relative: logs go to `<cwd>/logs` and file-backed sqlite dbs to `<cwd>/sqlite-tests.db`.

Settings-related CLI flags (`libs/fwk/src/settings.cpp`):

| flag | effect |
|------|--------|
| `-settings=<file>` | the Jsonnet config to load |
| `-tests` / `-ctest` | test mode, as above; `addJdeTest` passes `-ctest` |
| `-include=<dir>[;<dir>…]` | replaces the import dirs, each relative to the settings file's directory. **The only way a config reaches its `args/` dir** — there is no default — but it does not bind the ext vars, so pair it with a test flag |
| `-arg <k>=<v>` | binds jsonnet ext var `k`; split on the *first* `=`, so values may contain more |
| `-sync` | sets the `sync` top-level argument to `true`, enabling startup DDL schema-sync (off by default — see the `function( sync=false )` heading in the app configs) |

The five db-backed ctest suites — `libs/ql/tests` (its own `qlTests` schema, `config/qlTests-meta.jsonnet`, with the `Jde.DB.Sqlite.QLTests` insert-twin module; sqlite is its only `args/` dialect), `libs/access/tests`, `apps/OpcGateway/tests`, `apps/OpcServer/tests`, and `apps/OpcHub/tests` (the hub: AppServer + gateway + an OpcServer in one process, on 1973-1975/4975 so it runs beside a live hub) — are wired to sqlite on **every** platform: their `addJdeTest` call adds `-include=args/sqlite -arg path=:memory:`, so ctest needs no db server and writes no db file. (`-include` is only on the ctest registration, so a direct `-tests` run of any of them must pass it too — `-include=args/sqlite -arg path=:memory:`, or `-include=args/mysql`/`args/sqlServer` against a server. Without it the run fails at startup on `couldn't open import "args.libsonnet"`.) The `libs/fwk`, `libs/web`, `libs/opc/openProtocol/tests` (`Jde.Opc.OpenProtocol.Tests` — the Open Protocol codec over byte buffers, the fuzz target's corpus under its `corpus/` replayed, and the session against the library's test controller, in-process on loopback ports the system picks, so it runs beside anything; after a case's frame changes, `--gtest_also_run_disabled_tests --gtest_filter=CorpusTests.DISABLED_WritesSeeds` on a direct run rewrites the corpus's seed files), `libs/flows/tests` (`Jde.Opc.Flow.Tests` — graphs run on the flow engine over the suite's own sources and sinks and a manual clock, in-process) and `apps/OpcServer/emulator/tests` (`Jde.Opc.PlcEmulator.Tests` — the PLC emulator's generators, device parsing, its own UA server on loopback 4851 and its tightening station under an Open Protocol session on a loopback port the system picks, compiled from the emulator's sources) suites use no database, and `libs/db/drivers/sqlite/tests` is inherently sqlite. The `libs/db/tests` and `libs/db/drivers/mysql/tests` suites open no data source at all — they assert on generators, `Value`, and the `Syntax` dialects (the base `Syntax` is SQL Server's, so `libs/db/tests` pins it on every platform), so they need no server. The WIN32-only `libs/db/drivers/odbc/tests` loads the odbc driver against a DSN that does not exist, so it needs none either. On Linux, `libs/db/drivers/odbc/tests/fake` (`Jde.DB.Odbc.Fake.Tests`) compiles the driver's own sources over an ODBC API it scripts as SQL Server's driver answers, so it needs no server, no settings and no `-include`: it is registered with a plain `add_test` and runs bare, from any directory. It is built only where unixODBC's headers are (`unixodbc-dev`). Its `NoThreadFailsTheStatement` skips as root, since `RLIMIT_NPROC` doesn't bind uid 0, and `ShutdownJoinsAStatementInFlight` stops the executor, so it stays the last case.

`apps/OpcGateway/tests` has four cases no runner runs, `DriverSimulatorTests`: the Open Protocol driver against Jarrekstar's simulator, a hand check, each skipped unless `/testing/openProtocolSimulator` names the simulator's ports. The run-services skill's *Open Protocol simulator* has the simulator's build and the run line.

It has four more, `DriverControllerTests`: the driver against the bench controller, a PF6000 with two virtual stations, each skipped unless `/testing/openProtocolController` names the controller, a case asking on the console for the hand at it, or says `standIn: true`, the library's stand-in for one, which is the cases' own check. `libs/opc/openProtocol/tests` has `StandInTests` for that stand-in, whose `DISABLED_Serves` serves it on two ports for the bench client, and `FixtureTests`, which reads every frame under `fixtures/`, none until one is captured from the controller. The run-services skill's *Open Protocol bench controller* has the run lines.

The two workflows use **different working directories**, so they keep separate logs/db files:

- **ctest**: `addJdeTest()` (`build/functions.cmake`) registers each suite with `WORKING_DIRECTORY $buildDir/Testing` (ctest creates it) and sets the `REPO_SOURCE_DIR`/`REPO_BUILD_DIR` env vars the configs expand via `$(…)` — output lands in `$buildDir/Testing/{logs,sqlite-tests.db}`. `REPO_SOURCE_DIR` is this checkout wherever the configure starts; `APP_SOURCE_DIR` is the folder it starts in, the same one here and its own for a repo that builds on this one. Such a repo sets `jdeTestInclude`, a list of folders, before the call, and they replace `args/sqlite`.
- **direct/debugger runs**: run from `runtime/` (created by `reconfig`; the VS Code launch configs use it too) with `REPO_SOURCE_DIR`/`REPO_BUILD_DIR` exported in the shell — output lands in `$buildDir/runtime/{logs,sqlite-tests.db}`.

```bash
# Run a test binary directly
cd $buildDir/runtime
$buildDir/libs/fwk/tests/Jde.Fwk.Tests -tests -settings=$JDE_DIR/libs/fwk/tests/config/Framework.Tests.jsonnet

# Or every suite via ctest (addJdeTest passes -ctest and the env); --preset is broken, see reviews/todo.md §3
cd $buildDir && ctest
```

**Running a single test:** the `testing.tests` field in the Jsonnet config is the GoogleTest filter. Set it to e.g. `"FileTests.WriteRead"` (or a pattern like `"FileTests.*"`) to restrict the run. Some test binaries look for their config in `~/.Jde-Cpp/Tests.<Lib>/<Lib>.Tests.jsonnet` — symlink the repo config there if missing.