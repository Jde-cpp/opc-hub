# jde utils

A VS Code extension the workspaces use. It adds two build directory commands, a fixed C++ grammar and a C++
formatter.

## Build directory commands

- `jde.repoBuildDir` returns `$JDE_BUILD_DIR/$JDE_COMPILER/<repo>`, where `<repo>` is the checkout's directory name.
- `jde.repoBuildRelDir` returns the same path rooted at `$JDE_RBUILD_DIR` when it is set, otherwise at `$JDE_BUILD_DIR`.

Both commands return a path and change nothing. Workspace files use them as `${command:jde.repoBuildDir}`, e.g.
`"cmake.buildDirectory": "${command:jde.repoBuildDir}"` in [`ql.code-workspace`](../../libs/ql/ql.code-workspace).

A workspace can set a `buildDir` setting to override the root. Both commands read it, so debug and release land under
one root. For example, `repos.code-workspace` sets `"buildDir": "${env:JDE_DEPENDS_BUILD_DIR}"`.

The setting wins over the env vars. It is used verbatim: neither `$JDE_COMPILER` nor the repo name is appended. The
dependency tree is a flat `<root>/<debug|relWithDebInfo>` on Linux and `<root>/<debug|release>` on Windows.

`${env:VAR}` and `${workspaceFolder}` in the setting are expanded. VS Code expands them only in `tasks.json` and
`launch.json`, not in settings read through the API.

A relative value resolves against the checkout. An unset `${env:VAR}` is an error, not a silently truncated path.

## C++ grammar

The extension replaces VS Code's built-in `source.cpp` grammar with a copy that fixes lambda trailing return types.

The built-in matches the type as `\S+`, so a lambda's `)->UA_Duration{` swallows the `{`. Every line after is colored as
a type until a `{` preceded by whitespace.

`npm run grammar` writes the copy to `syntaxes/`. It runs `out/scripts/grammar.js`, so run `npm run compile` first.
`vscode:prepublish` runs both. The script reads the grammar of the VS Code whose `code` command is on `PATH`. To use
another, pass its path: `npm run grammar -- <path to cpp.tmLanguage.json>`.

Repackage after a VS Code update to pick up upstream changes.

`syntaxes/` is not tracked. Run `npm run compile` and `npm run grammar` once before **Launch Extension**. Its
pre-launch task only compiles, so without the second the extension points at a grammar file that is not there.

## Formatter

A C++ document formatter (**Format Document**). On each line it pads each top-level `(...)` or `{...}` pair with one
space inside each bracket, and removes the spaces just inside any nested pair: `f(g( x ))` becomes `f( g(x) )`.
Empty pairs, other spacing, `[]`, strings and comments are left alone.

It works one line at a time. Only the first line of a block comment or raw string that spans lines is skipped. The
lines after it are formatted as code.