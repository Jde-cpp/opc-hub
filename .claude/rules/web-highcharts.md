---
paths:
  - "**/*highcharts*"
  - "web/**/*chart*"
  - "web/**/*trend*"
  - "**/scripts/setup.sh"
  - "**/scripts/jde-framework.sh"
  - "**/build-deb.sh"
  - "**/*.nsi"
---

# Add-ons load by URL

Highcharts Stock (the History trend and the OEE charts) is an add-on the install never carries (#302): its licence is a
commercial one. `highcharts` is a `devDependency` of jde-framework for the typings and the specs alone (`jde-framework.sh`
installs it `--save-dev` at the exact version the demo's `highcharts.sh` lays); the runtime is imported by URL,
`addons/highcharts/esm/{highstock,modules/accessibility}.js` under the site's base href, and `modules/xrange.js` beside them for
the OEE Gantt chart, by jde-framework's `HighchartsLoader` (`services/highcharts-loader.ts`, exported, so jde-opc's charts and a
site built outside this repo load the one add-on), which resolves `undefined` when the folder is absent - the trend then
shows a notice and the tab works from the table - and rejects, uncached, when it is there and failed to load. A fetch of
`highstock.js` after the failed import tells the two apart: a 404 or a page in its place is absent.

Every site's `setup.sh` runs `web/framework/scripts/highcharts-addon.sh` on either side of its `ng build`, one outside this repo
too, since jde-framework puts the package in its workspace. `lay` fills the workspace's `public/addons/highcharts/esm/` from
node_modules, which `ng serve` and `ng build` serve at the root. It skips this when `$CI` is set, since a release workflow run by
hand builds without `--release` and uploads the dist as a public artifact, and under `--release`. `check` fails the build if
anything under `browser/` but `addons/` contains `Highsoft` (every Highcharts file header carries it, so never write that word in
a source), so a pull request's CI run catches Highcharts bundled by mistake. `build-deb.sh` and the NSIS script exclude `addons/`
besides.

Each chart, or the page it is on, calls `load()`, the Gantt chart `xrange()`, and how the load settled is the loader's `state`
signal, which the History toolbar and the OEE pages' notices read too. Specs subclass `HighchartsLoader` and override `importFile`, its
URL import: with literal `import('highcharts/esm/…')` specifiers, which esbuild bundles into the test only (`BundledHighcharts`
of `jde-framework/testing`), or with a rejection and `fetch` stubbed (`stubFetch` and `fetchAnswer`, beside it) for the absent
and failed cases. A component that only reads the state gets `{state: signal(…)}`.