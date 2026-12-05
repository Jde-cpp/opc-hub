# OPC Hub site

The Angular front end of OPC Hub.

This directory holds:

- `control` - the `jde-opc` Angular library: gateways, OPC servers, nodes, history, OEE and flows.
- `site` - the application that hosts the four libraries.
- `scripts` - the build helpers:
  - `setup.sh` - creates and builds `my-workspace`.
  - `jde-opc.sh` - installs the library's npm packages at pinned versions.
  - `jde-opc-proto.sh` - generates the protos listed in `opc.protos`.
  - `env.sh` - shared paths for the other scripts.

## Building

Run [`scripts/setup.sh`](scripts/setup.sh), from any folder. It builds the checkout it is in, whatever `JDE_BASH` is set
to.

It calls [`create-workspace.sh`](../framework/scripts/create-workspace.sh), which runs `ng new` only when `my-workspace`
is absent. Delete `my-workspace` to start clean.

Each run re-links the libraries and `site` into the workspace and runs `ng build`. Add `--release` to hash the output
file names.

`my-workspace` is generated and untracked. Edit the sources under `site` and `web/<lib>/control`, not the workspace
copy.

To serve and test, see [The site](../../README.md#the-site) in the root README.