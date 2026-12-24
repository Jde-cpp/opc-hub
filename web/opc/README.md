# OPC Hub site

The Angular front end of OPC Hub.

This directory holds:

- `control` - the `jde-opc` Angular library: gateways, OPC servers, nodes, history, OEE and flows.
- `site` - the application that hosts the four libraries.
- `opc-web.code-workspace` - a VS Code workspace on `my-workspace`, with a Chrome debug launch for `ng serve`.
- `scripts` - the build helpers:
  - `setup.sh` - creates and builds `my-workspace`.
  - `jde-opc.sh` - installs the library's npm packages at pinned versions and adds Blockly's media to `angular.json`.
  - `jde-opc-proto.sh` - generates the protos listed in `opc.protos`.
  - `env.sh` - shared paths for the other scripts.

  `create-workspace.sh` runs `jde-opc.sh` and `jde-opc-proto.sh` inside the workspace on every `setup.sh` run, so you do
  not run them yourself.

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