# Jde OpcHub - Windows installer

The Linux package - a `.deb` with systemd units, and a per-user tarball - is [`linux/`](linux/README.md) beside this.

`OpcHubSetup.nsi` builds `OpcHubSetup-<version>.exe` with NSIS 3.11, Modern UI 2 and `MultiUser.nsh`.

It installs the hub, and optionally the OPC UA server and the Web UI files. The database is sqlite.

It installs them as Windows services, or as a per-user install without administrator rights.

The `reviews/…` files cited below are the project's review notes, kept outside this repo.

## Building the installer

Prerequisites on the build machine:

| what | where |
|---|---|
| NSIS 3.x | `C:\Program Files (x86)\NSIS` (`-MakeNsis` otherwise) |
| the release build tree | `$env:JDE_RBUILD_DIR\clang++\<repo dir>\release` (`-BuildDir`): `bin\Jde.Opc.Hub\`, `bin\Jde.Opc.Server\` and, in `bin\`, `Jde.DB.Sqlite.dll`, `sqlite3.dll`, `Jde.DB.Sqlite.AppServer.dll`, `Jde.DB.Sqlite.OpcGateway.dll`, `Jde.DB.Odbc.dll`, `Jde.DB.MySql.dll`, and `Jde.CheckCpu.exe`, the CPU check Setup runs before it installs anything |
| the Angular site | `web\opc\my-workspace\dist\my-workspace\browser` - [`setup.sh`](../../../web/opc/scripts/setup.sh) runs `ng build` (`-WebDist`, or `-SkipWeb`); its `*.map` files are not packed.  `setup.sh --release` (the workflows' tag runs) hashes the output names, which the hub then serves as immutable; a plain [`setup.sh`](../../../web/opc/scripts/setup.sh) keeps `main.js` |
| [OPCFoundation/UA-Nodeset](https://github.com/OPCFoundation/UA-Nodeset) | `$env:UA_NODE_SETS` (`-UaNodeSets`) - DI/IA nodesets for the OpcServer |
| `vc_redist.x64.exe` | the VS 2026 install's `VC\Redist\MSVC\v145\` (`-VcRedist`), or https://aka.ms/vs/18/release/vc_redist.x64.exe - 14.50 or later, the installer's gate: the exes are built with the 14.51 toolset and Microsoft's rule is a redistributable at least as new as the toolset (the VS 2022 line's 14.44 happens to export every symbol they import, checked 09-12, but only by luck); bundled for both modes (all users installs it, current user offers it), skipped with a warning if missing |

```powershell
.\build-setup.ps1                              # -> <BuildDir>\setup\OpcHubSetup-<version>.exe
.\build-setup.ps1 -Version 2026.09.08 -SkipWeb
.\build-setup.ps1 -Sign -PfxPath <cert.pfx>    # signed with a .pfx; -Sign alone uses Azure Artifact Signing - see Signing
```

Without `-Version`, the version is `git describe --tags --match '20*'`: the tag on a tag, `<tag>-N-g<sha>` past one.
`JDE_VERSION` in [`CMakePresets.common.json`](../../../CMakePresets.common.json) is the fallback when no tag is reachable. A version that does not carry
`JDE_VERSION` gets a warning, not a refusal.

Every input is a `/D` define of the script, so `makensis /DBUILD_DIR=… OpcHubSetup.nsi` works without the wrapper.

Most of what the components install is `files.txt`, beside the script: a line per file, the list [`build-deb.sh`](../../../apps/OpcHub/setup/linux/build-deb.sh)
reads too. The nsi runs `files.ps1` over it as it compiles, and `build-setup.ps1` checks and, with `-Sign`, signs what
its `build:` lines name. A file added there reaches both installers.

Each installer keeps its own packaging files out of the list. On Windows those are the Web UI, `web.config`, the
Visual C++ runtime, `Jde.CheckCpu.exe` and the licence files.

CI: the Win2025 workflow ([`win2025-build.yml`](../../../.github/workflows/win2025-build.yml)) runs `build-setup.ps1` after its release build.

- The nodesets and `vc_redist.x64.exe` are downloaded.
- The Web UI comes from the workflow's `web` job, an `ubuntu-latest` run of [`setup.sh`](../../../web/opc/scripts/setup.sh).
- An install smoke test then installs it silently, checks the services and the Web UI, and uninstalls it.

A dispatched run uploads `OpcHubSetup-<version>.exe` as an artifact. A push of a release tag (`20*`) puts it on
that tag's draft GitHub release instead, and only when the smoke test passed. The installer is unsigned (Signing, below).

## Signing

**Releases through 2026.11.00 are unsigned** - [#230](https://github.com/Jde-cpp/opc-hub/issues/230) tracks signing.
The plan from the next release on is to sign the installer by hand with a Certum
[Open Source Code Signing](https://shop.certum.eu/open-source-code-signing-on-simplysign.html) certificate issued to the
maintainer as an individual, so UAC would name the publisher *Open Source Developer* followed by the maintainer's name.
Its key stays in Certum's cloud (SimplySign), and each session is unlocked with a code from the SimplySign phone app, so
no CI run can sign with it.

Once, when the certificate is issued:

1. Certum sends two emails, a link for recovering access to SimplySign and the secret code it asks for.  Enter the code
   on the link's page, and scan the QR code it shows with the SimplySign phone app.
2. Install [SimplySign Desktop](https://support.certum.eu/en/cert-offer-software-and-libraries/) on the Windows box that
   signs.  Connect it with the SimplySign account's email and the code on the phone.
3. Read the certificate's thumbprint, for `signtool` below:

   ```powershell
   Get-ChildItem Cert:\CurrentUser\My -CodeSigningCert | Format-List Subject, Thumbprint, NotAfter
   ```

   If it isn't listed, open it from *Manage certificates > Certificate list* in SimplySign Desktop's tray menu, and
   install it for the current user.

For a tag:

1. The Win2025 run builds and smoke-tests the installer and puts it, unsigned, on the tag's draft release, beside Linux
   Release's files. Only an account that can write to the repository sees a draft.
2. On a Windows box with SimplySign Desktop connected, which puts the certificate in the user's certificate store:

   ```powershell
   gh release download <tag> --repo Jde-cpp/opc-hub --pattern 'OpcHubSetup-*.exe'
   signtool sign /sha1 <thumbprint> /fd SHA256 /tr http://time.certum.pl /td SHA256 /d "OPC Hub" OpcHubSetup-<tag>.exe
   signtool verify /pa /all /tw OpcHubSetup-<tag>.exe
   gh release upload <tag> OpcHubSetup-<tag>.exe --repo Jde-cpp/opc-hub --clobber
   ```

   Upload it only if `verify` succeeds with no warning:  `/tw` warns when the timestamp is missing, and without one the
   signature ends with the certificate.

   A Win2025 run repeated on the tag puts an unsigned installer back, so sign again after it.
3. Replace the generated notes with the release's own, then publish it:

   ```powershell
   gh release edit <tag> --repo Jde-cpp/opc-hub --draft=false
   ```

   From then on a repeated Win2025 run fails at its Release step and leaves the signed installer alone.

A release that ships unsigned skips step 2.

Only the installer is signed:  SmartScreen and UAC look at the file that was downloaded and run, and the exes, dlls and
uninstaller inside it carry no signature.  A site whose AppLocker or WDAC rules allow software by publisher would need
those signed too:  `build-setup.ps1 -Sign` below, run on CI's build tree, with `sign.ps1` taught to sign from the
certificate store.

### The local pipeline

`build-setup.ps1 -Sign` Authenticode-signs the exes and dlls before makensis packs them, the uninstaller from inside
makensis, and the installer after. The data-root probe Setup runs, `data-dir-probe.ps1`, ships unsigned.

The uninstaller is generated at install time from a stub built in makensis, so within one makensis run
`!uninstfinalize` in the `.nsi` is the only place a local signer can reach it.

All of it goes through [`sign.ps1`](sign.ps1), which takes its certificate from the environment. The hook's child
process gets nothing else.

| certificate | settings | notes |
|---|---|---|
| Azure Artifact Signing | `JDE_SIGN_ENDPOINT` (the account's region, e.g. `https://eus.codesigning.azure.net`), `JDE_SIGN_ACCOUNT`, `JDE_SIGN_PROFILE` | public trust, the key in Microsoft's HSM; `Invoke-ArtifactSigning` (`Install-Module ArtifactSigning`, for the PowerShell that runs `build-setup.ps1`) with whatever Azure credential the process has - `az login` on a dev box, an azure/login OIDC session on a runner; timestamped by Microsoft |
| a `.pfx` | `JDE_SIGN_PFX` (`-PfxPath`), `JDE_SIGN_PFX_PASSWORD` | signtool from the Windows SDK (`JDE_SIGN_TOOL` overrides the path); a self-signed certificate (`New-SelfSignedCertificate -Type CodeSigningCert`) proves the pipeline end to end and earns no trust anywhere |

`build-setup.ps1 -UninstallerOnly` and `-Uninstaller <the signed Uninstall.exe>` are for a signer that can't sit in the
`!uninstfinalize` hook, such as a remote service that approves each request:  the first writes `<OutDir>\Uninstall.exe`
and no installer, and the second packs the signed copy in place of the one its makensis run generated.  Both runs take
the same inputs and version.  Certum signs on the spot, so the current route doesn't need them.

Until the certificate arrives, `-Sign -PfxPath` with a self-signed certificate (`New-SelfSignedCertificate -Type
CodeSigningCert`, then `Export-PfxCertificate`) exercises the whole pipeline on your own machines.

### Routes that closed

- [SignPath Foundation](https://signpath.org), which signs open-source projects for free under its own certificate,
  declined the project's application on 2026-10-23.
- Azure Artifact Signing:  its individual identity validation runs through AU10TIX's Verified ID, which would not verify
  on 2026-09-12 and refused outright on 2026-10-22 with the billing details corrected, and the organization route sends
  its representative through the same step.

SmartScreen: a public-trust certificate takes "Unknown publisher" off the UAC prompt at once; the "Windows protected
your PC" interstitial fades as the certificate accrues download reputation, which a new one starts without.

## Install modes

| | All users | Current user |
|---|---|---|
| rights | administrator (UAC prompt) | none - a standard user never sees a prompt, nor the mode page: Setup picks this mode for them and says so at the top of *Choose Components* (for services, run Setup as administrator - right-click); an administrator sees the mode page and may still pick this mode |
| program dir | `C:\Program Files\Jde-Cpp` | `%LOCALAPPDATA%\Programs\Jde-Cpp` |
| how the products run | Windows services `Jde.OpcHub`, `Jde.OpcServer` (auto start; `net start`/`net stop`), both running as **Local Service** - an unprivileged account, as the `.deb`'s `jde-cpp` is, not LocalSystem - the finish page's "Start now" box starts them at once, and its link is the Web UI's url | Start Menu folder `Jde-Cpp`: a shortcut per product, each a console window (`-c`) - the finish page's "Start now" box opens them at once, and its link is the Web UI's url; optional "Start at logon" component (HKCU Run).  An administrator's Setup runs elevated in this mode too, so its "Start now" opens the two shortcuts through Explorer, and the products run with your normal rights, as they do from the Start Menu; it also gives your account Modify on `OpcHub\` and `OpcServer\` under the data root, so what an elevated run of a product wrote (Run as administrator, or an earlier release's "Start now") stays writable to the next normal start (`reviews/install-issues.md` #44) |
| firewall | inbound TCP 1967 and 4841 (the hub's OPC UA endpoint) allowed, and 4840 with the OPC UA Server component, on every profile (`netsh advfirewall`, rules named `Jde OpcHub (TCP 1967)` / `Jde OpcHub (TCP 4841)` / `Jde OpcServer (TCP 4840)`; removed on uninstall) - a browser or an OPC client on another machine reaches the products.  Every profile because a new network lands in Public unless someone says otherwise, and 1967 is plain http with a login on it, by ruling | none needed: this mode's `-include=args/install-user` binds the listeners to loopback (`listenAddress: "127.0.0.1"`), so Windows raises no firewall prompt (one a standard user could only answer with an administrator's credentials) and the products answer this machine only.  For another machine: install for all users, or `listenAddress: null` there and an administrator's inbound rule |
| VC++ v14 x64 runtime, 14.50 or later | installed, or upgraded when older; when its installer wants a restart (its files were in use) the finish page says so and offers it - the services start with Windows after it, and "Start now" is not offered | when missing or older, Setup offers to run the bundled redistributable - it is machine-wide, so Windows asks for an administrator - and installs the products either way; while the runtime is still old, the finish page says they may fail to start and where the redistributable is.  (They ran on 14.40 through a whole walk; the gate is Microsoft's rule, not a measured floor.) |
| Add/Remove Programs | HKLM | HKCU (`Jde OpcHub (current user)`) |
| data | `C:\ProgramData\Jde-Cpp\<Product>` - see [Data root](#data-root), below | the same tree - see [Data root](#data-root), below |

Silent: `OpcHubSetup-<v>.exe /S /AllUsers` or `/CurrentUser`, `/Start` to start the products at the end (the finish
page's box, which `/S` never shows), `/OpcServer` to add the OPC UA Server component (there is no components page to
pick it on), `/D=<dir>` for the program dir.  Exit code 3010 (msiexec's) means the runtime's installer needs a restart:
the products were not started and the services come up with Windows after it; nothing restarts the machine by itself.

### Data root

Both modes keep their data under `C:\ProgramData\Jde-Cpp`, the data root: each product's in a folder of its own,
`OpcHub\` and `OpcServer\`, and the settings in `config\`. The apps hardcode it (`Process::ProgramDataFolder()`,
[`paths-common.libsonnet`](../../../libs/db/config/paths-common.libsonnet)).

The two modes do not share a data root. Each install leaves a mark at its top, not in a product's folder:

- `C:\ProgramData\Jde-Cpp\.all-users`: an all-users install. Setup refuses the current-user mode on it, whoever runs
  Setup, an administrator included.
- `C:\ProgramData\Jde-Cpp\.current-user`: a current-user install, holding the installing account's SID. Setup refuses
  another account's current-user install on it, an administrator's included, whose elevated Setup would pass the write
  test below.

A current-user install refuses a tree with no mark, from an earlier release, when anything in it is owned by another
account, SYSTEM or Local Service.

In all users mode Setup makes the tree SYSTEM's, the Administrators' and the services' alone. The owner is
Administrators, nothing is inherited from `%ProgramData%`, and Users have no entry. Local Service reads the tree and
may change `OpcHub\` and `OpcServer\` (the `.db`, `ssl\`, the logs).

The services' settings, keys and databases are no other account's to read or change. Read the logs or edit the
settings from an elevated editor.

When another account already has files there, such as a current-user install of theirs found by an owner or by its
`.current-user` mark, an all-users Setup names the first one and asks before taking them over. A silent install stops
instead. Setup refuses a link another account made.

In current user mode the tree must be this install's to write. Setup opens the file it is about to overwrite (the
hub's config, else its `.db`) for writing, and refuses the mode when it cannot, since the tree then belongs to another
account's install.

The uninstaller keeps the mark while the `.db`, `ssl\` and logs stay (`reviews/install-issues.md` #43). Delete
`C:\ProgramData\Jde-Cpp`, as an administrator, before a current-user install follows an all-users one, or before
another account's current-user install follows yours. Deleting `OpcHub\` alone leaves the mark.

## Components

| component | section | ships |
|---|---|---|
| OPC Hub (`Jde.OpcHub`) | required | `Jde.Opc.Hub.exe` - the AppServer and the OpcGateway in one process, port 1967, and the gateway's own OPC UA endpoint, opc.tcp 4841 ([`Opc.Gateway.jsonnet`](../../../apps/OpcGateway/config/Opc.Gateway.jsonnet) `gateway.server`; [`servers/spec.md`](../../../docs/servers/spec.md)) |
| OPC UA Server (`Jde.OpcServer`) | optional, off | `Jde.Opc.Server.exe` - opc.tcp 4840, http 1970, DI/IA nodesets + the pumps demo address space; logs in to the hub with its certificate.  With it, the hub's seeds for it - the server as the default connection, its provider row, the Web UI's Google provider (First login, below) |
| Web UI | optional, on | the Angular site under `<program dir>\Web`, served by the hub itself at `http://<host>:1967/` ([`Opc.Hub.jsonnet`](../../../apps/OpcHub/config/Opc.Hub.jsonnet) `http.site`, `$(ExeDir)/../web` from the install args - the page and its api on one origin, no IIS). `web.config` is included for anyone who prefers the site behind IIS ([`OpcHub/README.md`](../../../apps/OpcHub/README.md), its IIS paragraph - deep links there need the URL Rewrite module). The page reaches the hub by the host it was browsed from |
| Start at logon | current-user only | HKCU Run entries for the selected products |

## Installed layout

Most files the components install are lines of `files.txt`. This is the tree the installer makes, with what the
services create:

```
<program dir>                                            C:\Program Files\Jde-Cpp  |  %LOCALAPPDATA%\Programs\Jde-Cpp
  OpcHub\     Jde.Opc.Hub.exe Jde.dll Jde.DB.dll fmt.dll z.dll abseil_dll.dll libcrypto-3-x64.dll libssl-3-x64.dll
              Jde.DB.Sqlite.dll sqlite3.dll Jde.DB.Sqlite.AppServer.dll Jde.DB.Sqlite.OpcGateway.dll
              Jde.DB.Odbc.dll Jde.DB.MySql.dll
  OpcServer\  Jde.Opc.Server.exe + the same + libxml2.dll, Jde.DB.Sqlite.dll sqlite3.dll
  Web\        the Angular site, served by the hub at http://<host>:1967/ (+ this folder's web.config for IIS, optional);  Web\addons\ is a site's own - the History trend's Highcharts, never packed (the help's "Trend chart"), and kept by an upgrade:  a Yes to Setup's "Uninstall it first?" parks it as addons.kept beside Web\ until the Web UI component moves it back
  LICENSE.txt THIRD-PARTY-NOTICES.txt                     ours (Apache-2.0), and the notices of the third-party code inside the exes and dlls
  Uninstall.exe
C:\ProgramData\Jde-Cpp
  config\                                                settings mirror - repo layout, so the configs' relative imports keep working
    apps\OpcHub\config\Opc.Hub.jsonnet                   (imports ../../AppServer/config/App.Server.jsonnet, ../../OpcGateway/config/Opc.Gateway.jsonnet)
    apps\OpcHub\config\args\install\args.libsonnet       sqlite; the driver/proc modules by $(ExeDir), the data by $(ProgramData)
    apps\OpcHub\config\args\install-user\args.libsonnet  the current-user mode's: args/install plus listenAddress 127.0.0.1
    apps\AppServer\config\App.Server.jsonnet
    apps\OpcGateway\config\Opc.Gateway.jsonnet
    apps\OpcGateway\config\introspection\*.jsonnet + scalars.libsonnet
    apps\OpcServer\config\Opc.Server.jsonnet + Opc.Server.Install.jsonnet (the overlay the service loads)
    apps\OpcServer\config\args\install\args.libsonnet
    apps\OpcServer\config\args\install-user\args.libsonnet  as the hub's
    apps\OpcServer\config\pubsub\pumps.libsonnet
    libs\db\config\paths-common.libsonnet
  OpcHub\                                                the product dir (Process::ProductName): created here by the service -> OpcHub.db, ssl\, *.log
    access-meta.jsonnet access-ql.jsonnet app-meta.jsonnet opcGateway-meta.jsonnet common-meta.libsonnet
    sql\  access.mutation (libs/access/config/release.mutation) access.roles (libs/access/config/release.roles)
          app.mutation, the sqlite *.sql views, trigger and index
          with the OPC UA Server: access_google.mutation, access_opcServer.mutation, access_opcServer.roles
          (libs/access/config/release-google.mutation, release-opcServer.mutation, release-opcServer.roles),
          gateway_opcServer.mutation (apps/OpcGateway/config/release-opcServer.mutation)
  OpcServer\                                             OpcServer.db, ssl\, *.log
    access-meta.jsonnet access-ql.jsonnet common-meta.libsonnet opcServer-meta.jsonnet
    nodesets\ Opc.Ua.Di.NodeSet2.xml Opc.Ua.IA.NodeSet2.xml Opc.Ua.IA.NodeSet2.examples.xml pumps.NodeSet2.xml
```

The settings are edited in place under `config\`; the meta/sql files are what `args/install` points at.  The exe's
`-install` registers the service with these command lines (`Process::ServiceCommandLine` in
[`args.cpp`](../../../libs/fwk/src/process/args.cpp), `Process::Install` in [`WindowsApp.cpp`](../../../libs/fwk/src/process/os/windows/WindowsApp.cpp)), and
`sc qc Jde.OpcHub` shows them:

```
"C:\Program Files\Jde-Cpp\OpcHub\Jde.Opc.Hub.exe" -settings=C:\ProgramData\Jde-Cpp\config\apps\OpcHub\config\Opc.Hub.jsonnet -include=args/install -sync
"C:\Program Files\Jde-Cpp\OpcServer\Jde.Opc.Server.exe" -settings=C:\ProgramData\Jde-Cpp\config\apps\OpcServer\config\Opc.Server.Install.jsonnet -include=args/install -sync
```

The current-user shortcuts and Run entries are the same lines with `-c` in front and `-include=args/install-user` in
place of `-include=args/install`.

`-sync` creates the tables in the fresh `.db` on the first start and is idempotent afterwards (create-missing tables and
views, upsert the mutations); drop it later with `sc config Jde.OpcHub binPath= "…"` or by editing the shortcut.

## First login

There are two ways in, and which you get depends on the **OPC UA Server** component.

**With the component, the login is Google** and it needs nothing set up (`reviews/install-issues.md` #1 - by ruling no
username or password is seeded, and Google is seeded only with this component): the component seeds the Google provider
(`access_google.mutation`) and `Jde.OpcServer` as the hub's default server connection (`gateway_opcServer.mutation`:
slug `OpcServer`, `opc.tcp://127.0.0.1:4840`; `access_opcServer.mutation`: its provider row).  The button works only
from an origin registered under the OAuth client id the hub serves (`GET /GoogleAuthClientId`).  The default is the
project's own client id, so a browser on the hub machine at `http://localhost:1967` works once that origin is registered
on it; any other host needs its own (Google Cloud console > APIs & Services > Credentials > OAuth client ID, Web
application, authorized JavaScript origin `http://<host>:1967`), put in
`config\apps\OpcHub\config\args\install\args.libsonnet` (`googleAuthClientId`), then `Jde.OpcHub` restarted.  The first
grant is manual by ruling (the seeded roles); every resource ships unenforced, so the first user can make it.

**Without it, the login is a server connection's own, and adding the connection is what creates it.**  The page's
username/password form signs in against *an OPC server the hub connects to* - any of them, not the bundled one - so it
works on a hub that has no bundled server at all.  Add the connection first, signed out (every resource ships
unenforced, so an anonymous write is permitted by design), exchange certificates with that server, then sign in.  The
username is **`<connection slug>\<user on that server>`** - `plant1\operator1` - and **give the prefix**: the slug is
what selects the connection.
[`login-page.ts`](../../../web/framework/control/src/lib/pages/authorization/login-page/login-page.ts) splits the
username on the backslash, and [`gateway-service.ts`](../../../web/opc/control/src/lib/services/gateway-service.ts) puts
the slug in the login request's `opc` field.  Without one the hub tries its *default* connection - the bundled server,
when that component is installed - and otherwise refuses the sign-in with *"No default OPC server connection."*
([`ConnectAwait::ResolveDefault`](../../OpcGateway/src/async/ConnectAwait.cpp#L59)).  The connection's insert is the
whole mechanism - it creates an `OpcServer` provider row for the slug, and the first sign-in creates the user.  The Web
UI writes this up as *First steps* in its own [Overview help](../../../web/opc/site/assets/help/overview.md), which is
the copy an operator actually meets.

The **bundled** server is one such connection, and it offers the username token only when its settings list users
(`/opc/users: [{name, password}]` under `config\apps\OpcServer\config\` - an opt-in, nothing shipped sets it).  Its slug
is `OpcServer`, so its form login is `OpcServer\<name>` like any other; it is also the seeded default connection, so a
bare `<name>` reaches it too.

## Uninstall

Add/Remove Programs, or the Start Menu shortcut in a current-user install, runs the uninstaller. It:

- stops and deregisters the services and removes their firewall rules, or, in a current-user install, closes the
  console windows as a reinstall does and removes the shortcuts and Run entries;
- removes the program dir and the `config\` mirror.  That includes `Web\addons`, the site's own Highcharts:  copy it
  out first to keep it.  Only Setup's *"Uninstall it first?"* keeps it for you;
- removes the meta, sql and nodesets files the installer put in the product dirs.

A console window gets its stop event and is ended after ten seconds. If one will not go, the uninstaller stops and
names it.

Left in place, deliberately:

- `OpcHub.db` and `OpcServer.db`.
- `ssl\`, the certificates and keys the OPC servers trust.
- The logs.

Delete `C:\ProgramData\Jde-Cpp` by hand for a clean slate.

A database is its `.db` with any `.db-wal` and `.db-shm` beside it. A clean stop folds them back into the `.db` and
deletes them. After a crash or a forced end the latest rows are still in the `-wal`, so copy, move or delete the
three together.

## Notes

- Reinstalling over an existing install is fine: the services are deregistered and re-registered, the `.db` is kept, the
  installer-owned `sql\` and `nodesets\` are recreated (the settings under `config\` are overwritten - keep a copy of
  edits). There is no need to stop anything first.  In **all users** mode Setup stops and deregisters `Jde.OpcServer`
  and `Jde.OpcHub` - the server first, since it depends on the hub - and waits for their processes to go **before it
  copies a file**, because Windows will not replace a running image; if a service will not stop within twenty seconds
  Setup says so and ends, rather than lay new settings and seeds over an exe it could not replace
  (`reviews/m2-closing.md` #4).  A `Jde.OpcServer` an earlier install registered is stopped with the hub even when the
  *OPC UA Server* component is left unticked; it stays registered on its old files - `net start Jde.OpcServer`, or tick
  the component.  A reinstall into a different program folder (the directory page offers the previous one) deregisters
  the services through the previous folder's exes and registers the new ones - the old folder is left behind, delete it;
  a registration Setup cannot remove, or an `-install` that fails, stops Setup with the exe's exit code rather than
  carrying on over the old registration (`reviews/m4-closing.md` #7).
- **A reinstall - and adding a component to one - only takes effect once the products restart.**  The seeds a component
  brings (`<schema>*.mutation`, `*.roles`) are applied by a `-sync` start, so a hub that keeps running through the
  install shows none of them: no Google provider, no `OpcServer` connection, no *OPC Server Instance* role, and pages
  that look exactly as they did before (`reviews/install-issues.md` #37).  In **all users** mode Setup stops the
  services before it copies anything and re-registers them after, so the next start has them.  In **current user**
  mode there is no service to stop, so Setup closes a running `Jde.OpcHub` / `Jde.OpcServer` of yours first - it asks
  before it does, since these are console windows you opened (a silent install closes them without asking) - and the
  finish page's *Start now* box, or the Start Menu shortcut, brings the product back on the new files and the new seeds.
  Cancel the prompt to close them yourself and run Setup again.

  Setup goes on only once it has *seen* the copy gone. It signals the copy's own stop event, and the copy shuts down
  as it would on Ctrl+C, whether a console window or Windows Terminal hosts it (`reviews/install-issues.md` #42). A
  copy from an earlier release is asked to close its window instead. Setup ends the copy after ten seconds. If it is
  still there five seconds later (a copy you started elevated, say), Setup stops and names what to close, rather than
  lay new settings over files it could not replace.
- Roles are seeded by a second pass: `<schema>.roles` files under `dataPaths` are upserted after the access server is
  configured (`createRole`/`addRole` run through its mutations, which the `.mutation` pass runs too early for).
  `release.roles` ships these roles, and `addRole` names them by `slug`:
  - Viewer
  - System Administrator
  - Owner
  - Engineer
  - Operator
  - Maintenance Technician
  - Gateway Instance, a stand-alone gateway's own account, which the hub's built-in gateway does not need

  Each file is recorded (`access_seeds`, by content) once it applies, and a later `-sync` start skips it while it is
  unchanged, so an administrator's edits to a seeded role - a changed right, a deny, a removed permission or child
  role - survive restarts.  A release whose seed changed applies it again and adds only what a role is missing: it never
  rewrites an existing grant, but it does restore a permission or child role the administrator had removed.  Nor does it
  rewrite a seeded row's `create*` text - a role's name and description, the seeded connection's url: a changed seed
  reaches new rows only, so an install upgraded from 2026.09.02 keeps that release's Engineer, Operator and Maintenance
  Technician descriptions (edit them on Access > Roles; the current text is in `libs/access/config/release.roles`).
  `apps/OpcGateway/config/access-opcGateway.mutation` (the gateway's group/role) is still not seeded: its `createRole(
  permissionRights:[…] )` shape is not one the seed applies.
- A split `Jde.AppServer` + `Jde.OpcGateway` pair (`apps/AppServer`, `apps/OpcGateway` - not shipped by this installer)
  shares port 1967 with the hub; the installer stops them and says so.  Deregister them with each exe's `-uninstall`.
- Logs: `C:\ProgramData\Jde-Cpp\OpcHub\Opc.Hub.log` and `OpcServer\Opc.Server.log` are the text logs (a start rolls the
  previous run aside as `Opc.Hub.1.log` … `.3.log` rather than erasing it, and a file rolls at 10 MB - `logFile` in the
  args; the tags' levels and `flushOn` under each config's `logging.spd` - the shipped `flushOn: "Information"` writes
  a line at Information or above through at once, so lower it along with a tag raised to Debug or Trace), and
  `OpcHub\opc-hub\log.binpb` / `OpcServer\opc-server\log.binpb` the binary ones the Web UI's Logs page reads.  Each
  earlier day's entries move to `<yyyy>\<m>\<d>\archive.binpb` beside it, and a day goes once it is a year old,
  the hidden `retention:: "P1Y"` under `logging.proto`, in `Opc.Gateway.jsonnet` for the hub and `Opc.Server.jsonnet`
  for the OpcServer.  Un-hide it to change it, `retention: "P90D"`, `"P6M"` or `"P2Y"`, or `null` to keep every day, and
  restart the service.  Past a month a day keeps its Information and above, and its exceptions' Debug:  the hidden
  `trim` beside it, `trim: { P1M: { default: "Information", exception: "Debug" } }`.  It takes as many ages as
  wanted, each with the `tags` levels a day past it keeps, or `null` to keep every line.  `zip` beside them is off:
  `zip: "P7D"` gzips each day past a week to `archive.binpb.gz`, which the Logs page reads as it did.  A service has no
  console, so a failure before logging is up shows only in the Windows event log.  A running service's log lists as 0
  bytes in `dir` and Explorer until it is opened - read it, do not trust the listing.
- History: the hub's groups write a directory a day under `C:\ProgramData\Jde-Cpp\OpcHub\hist\opc-gateway`, and the
  OpcServer its own nodes' under `OpcServer\hist\opc-server`.  Every day is kept until it is removed:  the hidden
  `retention:: null` in each config's `hist` block.  Un-hide it with an age, `retention: "P90D"`, `"P6M"` or `"P2Y"`,
  and restart the service:  a day older than that then goes at each midnight UTC, the block's `timeZone`.  An age that
  doesn't read, or one under two days, stops the service at its start, as any `hist` key does.  `zip` beside it is off
  too:  `zip: "P30D"` gzips each day's file past thirty days to `<group>.binpb.gz` at the same midnight, which reads
  and takes edits as it did.
- The OpcServer waits for the hub: started before the hub listens, or before a first start of the hub has written the
  certificate it anchors, it logs a warning and retries every 5 seconds (`/server/reconnectWait`) until the hub answers.
- `JDE_PASSCODE` (the private keys' passphrase, `$(JDE_PASSCODE)` in the configs) is unset for a service under Local
  Service, so the keys are written in the clear - the documented behaviour of an empty passcode.  Set it as a system
  environment variable and restart the services.  A key already written in the clear is encrypted with it at that
  start.  It is the same key, so no certificate changes.  A key written under one passcode does not open under another.
- The hub's web certificate (`OpcHub.pem`, self-signed, issued on the first start) names `localhost`, this machine's
  name and `127.0.0.1`; `hostNames` in `config\apps\OpcHub\config\args\install\args.libsonnet` adds the others a browser
  or a split OpcServer reaches the hub by (a fully qualified name, an alias), and a change re-issues the certificate on
  the same key at the next start.  Trust is a separate matter: a self-signed certificate is untrusted until it is
  imported where it should be trusted (`certutil -addstore Root C:\ProgramData\Jde-Cpp\OpcHub\ssl\certs\OpcHub.pem`, as
  an administrator), or replaced by one a CA your browsers trust issued - `certificate:{ managed:false, path:… }` and
  `privateKey:{ path:…, passcode:… }` in the same args file use that pair as found and never issue or replace it (both
  files must exist; the public key file the hub's identity reads is derived from the private key).  The Web UI uses
  plain HTTP on 1967 by ruling and needs none of this.
- Connecting the hub to another OPC UA server: `/apps` > the OpcHub card > Connections > Add.
  - Set the connection's Certificate URI to that server's application URI, and the gateway opens a Sign & Encrypt
    session. It picks the strongest policy the server shares: `Aes256_Sha256_RsaPss`, `Aes128_Sha256_RsaOaep` or
    `Basic256Sha256`.
  - The gateway issues a certificate for the connection, `C:\ProgramData\Jde-Cpp\OpcHub\ssl\certs\OpcHub.<slug>.pem`.
    It carries the hub's own application URI, `urn:<machine>:Jde-Cpp:OpcHub`, which is how the hub introduces itself
    to every server. The Certificate URI is the server's and only selects its endpoints.
  - An empty Certificate URI opens an unsecured session, for a server that publishes an unsecured endpoint at that
    URL. The data crosses in the clear; the credential is still encrypted to the server's certificate.
  - Trust is two-way and manual. Copy the server's certificate into `C:\ProgramData\Jde-Cpp\OpcHub\ssl\servers`,
    created on the first start. That folder is in `gateway.trustedCertDirs` in
    `config\apps\OpcGateway\config\Opc.Gateway.jsonnet`, the servers the gateway talks to, a list apart from the
    certificates that may log in to the hub. Then trust the hub's certificate above in the server's own trust list.
  - The Web UI's Gateways help topic (`?`) has the details.
- `release.mutation` seeds the access schema without the Google provider rows `access.mutation` (the dev seed) carries;
  the OPC UA Server component adds them (`access_google.mutation` - First login, above).  The roles grant on
  `opc.install`, the schema the installed OpcServer registers its nodes under ([`Opc.Server.Install.jsonnet`](../../../apps/OpcServer/config/Opc.Server.Install.jsonnet)'s `resource:
  "install"`).
- SQL Server instead of sqlite, by hand: `apps/OpcHub/config/args/install-sqlServer/args.libsonnet` is the equivalent
  profile. Its driver, `Jde.DB.Odbc.dll`, is installed beside the exe. Setup installs only the driver, so take the
  profile and the scripts below from the repository at the installed version's tag (*Installed apps* shows the
  version). The profile imports `args/install` and replaces only the database, so the Web UI, its Google client id
  and the host names are that file's.
  1. Copy the profile to `config\apps\OpcHub\config\args\install-sqlServer\`.
  2. Create a 64-bit System DSN `jde` ("ODBC Driver 17 for SQL Server", `Trusted_Connection=Yes`) and a database
     `jde` in which `NT AUTHORITY\LOCAL SERVICE` is `db_owner`.
  3. A SQL Server on another machine sees Local Service as ANONYMOUS LOGON. Run the services there as a domain account
     or as `NT AUTHORITY\NetworkService`, both of them: the hub stops the OPC UA Server and each reads the other's
     certificates. Setup grants the data root to Local Service, not to this account, so grant it read on the root and
     Modify on the two product folders, from an elevated prompt:

     ~~~
     icacls "C:\ProgramData\Jde-Cpp" /grant *S-1-5-20:(OI)(CI)RX
     icacls "C:\ProgramData\Jde-Cpp\OpcHub" /grant *S-1-5-20:(OI)(CI)M
     icacls "C:\ProgramData\Jde-Cpp\OpcServer" /grant *S-1-5-20:(OI)(CI)M
     ~~~

     `*S-1-5-20` is NetworkService; a domain account goes by its name. Skip the last line when the OPC UA Server
     component is not installed. Step 5 sets the account.
  4. Copy the `config/sql/sqlServer/*.sql` scripts of `libs/access`, `apps/AppServer` and `apps/OpcGateway` into the
     product's `sql-sqlServer\`, the profile's `scriptPaths`. Not `sql\`: the installer recreates it with the sqlite
     scripts on every reinstall. The profile still reads the seeds there.
  5. Re-register the service with `-include=args/install-sqlServer`, from an elevated prompt:

     ~~~
     net stop Jde.OpcHub /y
     "C:\Program Files\Jde-Cpp\OpcHub\Jde.Opc.Hub.exe" -uninstall -settings=C:\ProgramData\Jde-Cpp\config\apps\OpcHub\config\Opc.Hub.jsonnet -include=args/install
     "C:\Program Files\Jde-Cpp\OpcHub\Jde.Opc.Hub.exe" -install -settings=C:\ProgramData\Jde-Cpp\config\apps\OpcHub\config\Opc.Hub.jsonnet -include=args/install-sqlServer -sync
     sc config Jde.OpcHub start= auto
     sc config Jde.OpcHub obj= "NT AUTHORITY\NetworkService"
     sc config Jde.OpcServer obj= "NT AUTHORITY\NetworkService"
     net start Jde.OpcHub
     net start Jde.OpcServer
     ~~~

     The exe's `-install` registers it to start on demand; Setup's own `sc config` is what makes it automatic.
     Neither starts it, and `net stop /y` also stopped `Jde.OpcServer`, which depends on the hub. The two `net start`
     lines bring both back; skip the second when the OPC UA Server component is not installed.

     `-install` also registers the hub as Local Service, so the `obj=` lines set step 3's account before either
     service starts. Skip both for a SQL Server on this machine, and the second when the OPC UA Server component is
     not installed. A domain account takes `obj= <domain>\<account> password= <password>`.
  6. For a SQL Server on this machine, `sc config Jde.OpcHub depend= MSSQL$SQLEXPRESS` starts the hub after it
     (`MSSQLSERVER` for a default instance). Express installs as *Automatic (Delayed Start)*, two minutes after the
     hub, and a delayed service that an automatic one depends on is started with it.
  7. For a SQL Server on another machine, whose network may not be up at boot either,
     `sc failure Jde.OpcHub reset= 86400 actions= restart/60000` and `sc failureflag Jde.OpcHub 1` restart the hub a
     minute after a start that could not connect. The flag counts an exit with an error, not only a crash.
  - A reinstall re-registers `Jde.OpcHub` with `-include=args/install`, sqlite again, so redo steps 5-7 after it.
    Step 3's grants stay. A domain account's files in the data root are another account's to Setup, which asks to
    take the root over: **Yes** resets every permission under it, so redo step 3 first; **No**, and a silent
    install, stop Setup. NetworkService's are the services', as Local Service's are.
  - The profile, the DSN and `sql-sqlServer\` survive when Setup's *"Uninstall it first?"* is answered **No**.
    **Yes** runs the uninstaller, which removes `config\` and the profile with it, so copy it again.
- MySQL instead of sqlite, by hand: `apps/OpcHub/config/args/install-mysql/args.libsonnet` is the profile, and its
  driver, `Jde.DB.MySql.dll`, is installed beside the exe.  Setup installs only the driver, so take the profile and the
  scripts below from the repository at the installed version's tag (*Installed apps* shows the version).  The profile
  imports `args/install` and replaces only the database, so the Web UI, its Google client id and the host names are that
  file's.
  1. Copy the profile to `config\apps\OpcHub\config\args\install-mysql\`.  Its `host` and `port` name the server,
     `localhost` and 3306 as shipped.  `ssl` is the transport: `enable` uses TLS when the server offers it and
     plaintext when it does not, `require` refuses a server without TLS, `disable` never negotiates it.  It ships
     hidden, `ssl:: "enable"`, the default.  Un-hide it to change it (`ssl: "require"`), since a hidden key is not read.
  2. Create a database `jde` on that server and a login with all privileges on it.  Set that login as the system
     environment variables `JDE_MYSQL_USER` and `JDE_MYSQL_PWD`, as for `JDE_PASSCODE` above.
  3. Let the login create the gateway's trigger.  MySQL 8 turns binary logging on, and with it on, creating a trigger
     needs `SET_ANY_DEFINER` (or SUPER); without it the hub's first start exits on error 1419.  As MySQL's root, either
     `GRANT SET_ANY_DEFINER ON *.* TO <login>` (MySQL 8.2 and later) or `SET PERSIST log_bin_trust_function_creators =
     ON` (every 8.x, but deprecated since 8.0.34 and it warns when set).
  4. Copy the `config/sql/mysql/*.sql` scripts of `libs/access`, `apps/AppServer` and `apps/OpcGateway` into the
     product's `sql-mysql\` - not `sql\`, for the reason above.
  5. Re-register the service with `-include=args/install-mysql`, make it automatic and start it again, as for SQL
     Server.
  6. For a MySQL on this machine, `sc config Jde.OpcHub depend= <MySQL's service>` starts the hub after it.  MySQL's
     installer names the service after the release series - `MySQL84` for 8.4 LTS, `MySQL80` for 8.0 - and
     `sc query state= all | findstr /i mysql` shows it.  `sc config` accepts a name that does not exist, and every start
     then fails with error 1075.  For a MySQL on another machine, the same `sc failure` lines.
  - For a MySQL on another machine, set `ssl: "require"` and the session is encrypted end to end.  Under `enable` a
    server without TLS still connects, and the user name, the SQL and the rows then cross the network in the clear
    (the hub warns once in its log); the password does not: MySQL's login sends it RSA-encrypted or scrambled.  No
    mode checks the server's certificate, so TLS hides the traffic from the network, not from an impostor on the port.
    `enable` and `disable` are for a trusted network only.
  - A reinstall and an uninstall treat it as they treat the SQL Server switch.