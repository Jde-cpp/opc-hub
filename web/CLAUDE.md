# CLAUDE.md — `web/`

Guidance for the Angular side of the repo:  its style (Angular style, Conventions) and what is specific to its layout.  Put
durable frontend guidance here - this file is tracked, and the workspace has no CLAUDE.md of its own.

## `my-workspace` is generated output, not source

`web/opc/my-workspace/` is scaffolded by `web/framework/scripts/create-workspace.sh`
(`ng new … --ai-config=none`) and every file in it is untracked — `.gitignore` carries
`**/my-workspace*/**`. It is recreated from scratch, so nothing authored directly inside it
survives. The tracked sources are linked in:

| tracked source | appears in the workspace as | link |
|---|---|---|
| `web/<lib>/control/src/{lib,public-api.ts,styles,assets}` | `my-workspace/projects/jde-<lib>/src/…` | symlink |
| `web/opc/site` | `my-workspace/src` | symlink (`web/opc/scripts/setup.sh`) |
| `web/proto` | `my-workspace/proto`, mapped as the `jde-proto/*` tsconfig path | symlink |

Editing **through a symlink is fine** — the write lands in the tracked file, and `ng serve` picks it up without a restart.
Never hard-link a source in: an editor's save, a git switch and a pull each replace the file, which splits the link, and the
build then runs the old copy.  Link a folder, not a file, where the build copies what is in it: a file's symlink under `public/`
is copied to the dist as a symlink, so the site's icons come from `src` by an `assets` entry `setup.sh` writes.

`setup.sh`'s `ng build` keeps unhashed output names (`main.js`) unless run as `setup.sh --release`, which the workflows' tag
runs do; the installers never pack the `*.map` files.

`preserveSymlinks` is set in both `angular.json` and `tsconfig.json` and must stay — without it
tsc and esbuild resolve the library sources to their real paths outside the workspace, which
breaks compilation and the sass `node_modules` lookup.

A site built outside this repo makes its workspace with the same `create-workspace.sh`, its own library after this repo's.
It sets `JDE_PROTO_DIR` to its own `proto` folder, which the workspace then links in place of `web/proto` and which starts as
copies of that folder's `tsconfig.json` and `package.json`, and `JDE_VERSION_PRESETS` to the CMake presets file whose
`JDE_VERSION` its libraries carry.  The folders its proto list names are read from its own checkout (`generate-protos.sh`), and
no `.proto` in them has the name of one in this repo's lists.

## Help content

The `/help` section renders markdown at runtime. Each library keeps its own under `web/<lib>/control/src/assets/help/*.md`
and the site keeps `overview.md`/`about.md` under `web/opc/site/assets/help/`. `create-workspace.sh` adds one angular.json
`assets` entry per library that has an assets dir (`projects/jde-<lib>/src/assets` → `assets/jde-<lib>`) and `setup.sh` one
for the site (`src/assets` → `assets/site`), so a file is served at `assets/<jde-lib|site>/help/<file>.md`. Topics are
described by `HelpTopic` constants each library exports (`spaHelpTopics`, `frameworkHelpTopics`, …) and registered in
`app.config.ts` under the `HELP_TOPICS` multi token, in display order; a topic's `routes` patterns are what the navbar's `?`
button matches the current url against.  A page split out of another's has a two-segment id (`gateways/groups`, served at
`/help/gateways/groups` by the `:topic/:subtopic` route), so a link to a topic is `helpTopicRoute( topic )`, never
`['/help', topic.id]`, which would carry the `/` as `%2F`. `marked` renders the page and must only ever be imported dynamically
(`await import('marked')`): a static import in a file `main` reaches would put it in the initial bundle, and even in
`help-page.ts` it would join that page's chunk, which every tab preloads (`PreloadAllModules`) whether or not it opens help.
`{{version}}` in the markdown is the `JDE_VERSION` constant setup.sh passes through the builder's `define` option, read via
`IEnvironment.get('version')`.

## Add-ons load by URL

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

## The fonts

The site serves its own fonts and asks Google Fonts for nothing, since a plant's network may not reach it:  without the icon font every
icon is its name in letters.  `jde-spa.sh` installs `@fontsource/roboto` and `material-icons` at exact versions, and jde-spa's
`styles/_fonts.scss`, which `_general.scss` uses, takes from them the weights 400 and 500 and the `material-icons` class.  The build
lays the files in `media/`.  A site's `index.html` has no font `<link>`, and one that comes back is a silent fetch at every visit.
An icon is one of Material Icons, by `mat-icon`, never Material Symbols, which has names the font lacks (`monitoring`).

## The flow editor's canvas

`@foblex/flow` (MIT, bundled; `jde-opc.sh` installs it at the exact version the editor is written against) is imported only
under `opc/control/src/lib/pages/gateway-detail/flows/canvas/`:  by `flow-canvas.ts`, which `flow-editor.ts` imports dynamically
once its tab is shown, as `marked` is by the help page, and the Activity and History tabs through `flow-view.ts` the same way,
read-only, and by `flow-node-view.ts`, which only the canvas imports.  Never import it
statically from a file a page's chunk reaches, where every tab would preload its 400 kB (`import type` is fine, and
`flow-canvas-state.ts` has no other). A spec that renders the canvas stubs
`ResizeObserver`, which jsdom lacks and every node makes. The node types, the fields of their `props` and the deploy's rules,
mirrored from `libs/flows` and `FlowNodes::Check`, are one catalog, `opc/control/src/lib/model/flow-nodes.ts`:  a type or a prop
added in C++ is added there, and `flow-nodes.spec.ts` holds the type list against the library's.

## The block editor

Blockly (Apache 2.0, bundled; `jde-opc.sh` installs it at the exact version the blocks, the toolbox and the sheet are written
against) is imported only under `opc/control/src/lib/pages/gateway-detail/flows/blocks/`:  by `flow-blocks.ts`, the flow's own
blocks, their generators and the toolbox, and through it by `flow-block-editor.ts`, the component.  Everything else reaches
them through `flow-blocks-loader.ts`'s `FlowBlocksLoader`, a service whose `load` is a dynamic import, once a Function node's
blocks are asked for - by the Editor tab's form or the History tab's lineage - so its 830 kB sit in a chunk of their own, in
neither `main` nor the page's.  The component opens three ways:  to edit, with Done and Cancel;  `readonly` with `lit`, the
History tab's, the blocks a message passed lit and the rest dimmed;  and `readonly` with no `lit`, the Editor tab's **View
blocks** for a caller without Update on the flow (#777), none lit or dimmed, which a typed body does not offer.
Never import either file statically from a file a page's chunk reaches (`import type` is fine).  Blockly's media, the cursors
and the sprites of its trash can and zoom controls, ship from the package as `assets/jde-opc/blockly/`, an `angular.json` entry
`jde-opc.sh` writes, since Blockly otherwise fetches them from a site of Google's;  its sounds are off.  The component's sheet is
not encapsulated, since the blocks are Blockly's own elements, so every rule in it sits under `flow-block-editor`.  A Function
body's code is the body of `async function( msg, node, __block )`:  the generator begins each statement with `__block( id )`,
and a block added to the toolbox needs a generator in `flow-blocks.ts`, which `flow-blocks.spec.ts` checks for every entry.
The blocks' own specs run Blockly for real under jsdom, which has no canvas and says so each time a text is measured, so
`flow-block-editor.spec.ts` stubs `HTMLCanvasElement.prototype.getContext`;  a page's spec provides `flowBlocksLoader()` of
`jde-opc/testing` for the loader, whose stub component stands in for the editor, and never loads Blockly.

## The floor's editor

`oee-floor-editor.ts` and its model, `opc/control/src/lib/model/oee-floor-edit.ts`, load when Edit is pressed on a line's floor
page, a dynamic import in `oee-floor-page.ts`, so a visitor's floor page never carries them.  Never import either statically from
a file the page's chunk or `main` reaches (`import type` is fine):  what the resolver, the service or another page needs by name -
the rights' type, a new floor's size - lives in `oee-floor-rows.ts`.  The map and the editor share the view, `FloorViewport`
(`oee-floor-viewport.ts`), and the fixtures' rules, `_oee-floor-draw.scss`.  jsdom lays nothing out, so a spec that drives the
editor's pointers gives the svg a `getBoundingClientRect` and sets `port.size`, and reads a client point in metres from them.

## The assistant's panel

The navbar's Assistant button, `spa/control/src/lib/shared/chat/chat-button.ts`, is there only where the environment has `chat`
(docs/chat/spec.md), which the opc site takes from `config.json`, and it is all of the assistant that loads with the site.  Its
first press imports `chat-panel.ts`, and with it `chat-session.ts`, `chat-client.ts`, `chat-events.ts` and `chat-markdown.ts`, a
chunk of their own, and creates the panel in a CDK overlay over the routed page.  Never import one of those five statically from a
file `main` reaches (`import type` is fine), and none is exported from the barrel.  `marked` is imported in `chat-markdown.ts`
alone, dynamically, as the help page imports it.  An answer is a model's text, not the site's own:  it goes through
`chatMarkdown`'s renderer, which drops raw HTML and images and keeps a link only to a route or to the environment's
`repository`, and is bound to `innerHTML` as a string, never through `bypassSecurityTrustHtml`.  The panel's sheet is not
encapsulated, since an answer's elements are marked's, so every rule in it sits under `chat-panel`.  Its box is a signal
form's field, emptied with the field's `reset( value )`:  a `set` on the model alone leaves the box as typed where nothing was
drawn since the last key.  A spec opens the panel through `ChatButton` over a stubbed `fetch`, after `await import(
'./chat-panel' )`, so the press waits a turn and not a read of the disk, stubs `requestAnimationFrame`, which paces a growing
answer, and runs `axe-core`, a devDependency `jde-spa.sh` installs, over the open panel with `color-contrast` off, jsdom laying
nothing out.

## The rail

`NavRail` (`spa/control/src/lib/shared/nav-rail/`, #331) is the sections down the left edge of every page:  `router.config`
through `isSection`, each drawn by its route's `data.icon`, but `help` (`isHelp`), which is the navbar's `?` button on every page and no default favorite either.  A site places it in its shell beside the routed pane (`app.html`'s
`.app-body`).  Angular Material has no rail, so it is drawn from Material's tokens:  80px, and 56px of icons alone below the
extra-small breakpoint.  A section is the rail's and never the navbar's too:  beside a rail a new profile starts with no
favorites, and a top-level favorite on a section's route, or on home, is not drawn, so that page has no star (`NavBar.starred`).

The navbar hands the rail the favorites its row has no room for, the last first, through `NavOverflow`.  `NavBar`'s `#fit` counts
what the row holds beside the brand, the icons and the search at `--jde-navbar-search-min`, after a render that could change the
answer and on a `ResizeObserver` of the row and the group on either side of the search.  A favorite the rail shows stays in the
bar's DOM, out of flow and `visibility: hidden` (`.pin.overflowed`), so it keeps a width to count:  no wider than the bar, and
clipped, since an unseen box still widens the page.  With no rail in the shell, or no `ResizeObserver`, every favorite stays in
the bar, which is every spec but the overflow's own:  that one stubs `ResizeObserver`, `clientWidth`, `getBoundingClientRect`
and `getComputedStyle`, jsdom laying nothing out.

## Libraries

Four libraries plus the `my-workspace` application. Dependencies run one way:

```
jde-spa  →  jde-framework  →  jde-access  →  jde-opc
```

with `jde-proto` (generated, `web/proto`) consumed by `jde-framework` and `jde-opc`.  What a library may import, its specs included,
is what its `control/package.json` declares, and nothing by a path that leaves its `control/src`.  The site's build and `ng test`
compile an import against the order, so `create-workspace.sh`, which every `setup.sh` runs, holds the libraries to it with
`web/framework/scripts/check-order.mjs`.
`jde-proto` is a plain package, not an Angular library — it has no `dist`, is imported by bare
specifier (`jde-proto/App.FromServer`) so ng-packagr externalizes it, and must never be copied
back inside a library.

## The session

`AuthStore` (jde-framework) owns who is signed in and their session, for every service of the page;  a service only carries the
credential.  A request waits for its `settled()`, which checks the stored session or opens one, and a refused one, a REST 401 or a
handshake's, goes to its `replace()`, which renews a Google user's and signs any other out:  one of each at a time for the whole
page, so no service keeps a queue, a renewal or a copy of the user of its own.  Both read the store again after each step, and what
another window or a sign-in stored meanwhile stands.  Sessions are opened, checked and ended at the application server alone
(`ISessionServer`, which `AppService` registers), since it refuses one that a stand-alone gateway or an OpcServer opens itself.  A
password goes to the gateway's `/login`, which answers with the application server's session, and a sign-out is `AppService.logout`
for every provider.  A sign-in is stored whole by `signIn`, never `append`ed over the last user.

What is kept for one user - a cache of rows' names, the profile's rows, the rights - is keyed by `AuthStore.identity`, undefined for
nobody and the guest, never by the session's id, which changes under the one user.  The browsed route names go as it changes.  A
mutation is sent only as whoever made it:  `postRaw` refuses it, a 401, once their session is found ended or another has signed in.

## The socket

`ProtoService` (jde-framework) binds its socket to the stored session and sends nothing on it before that:  a request waits in the
backlog until the server has taken the handshake.  A protocol's service handles no `ack` of its own.  `AuthStore.onChange` tells it of
every change of the stored user:  a session renewed is bound on the same socket, and another user, a sign-out included, takes a new
one.  A socket it can't bind is closed, never used unbound.

A page keeps no retry timer for a subscription.  `Gateway` holds what each owner asked for and asks again `histRetryDelay` after a
drop, until the gateway is back, and the stream stays open meanwhile:  a value's and an event's say `dropped` with the reason, the
historian's, OEE's and a flow's by an event of that kind.  The page marks what it shows stale and says why.  A stream ends only where
the gateway or the server refused it.

## The profile

`ProfileStore` (jde-spa) keeps a signed-in user's settings on the server, a row per key.  A page changes its row with
`update( key, default, change )` as the user makes the change, never on the way out:  `change` is given the value the server holds,
so a row the page could not read, or another tab has written since, is not lost.  `load` answers its default for a failed read.  So
`save`, which writes a row whole, refuses a key that was not read, and is for `ViewSet` alone:  a list's views are several rows, so it
reads them again before each change's writes and puts over them only what its own tab changed.  A key for something of a node is made with `nodePath` (`opc/control/src/lib/model/node-id.ts`), which names the gateway and the
connection:  a NodeId alone is another node's too, on the next connection.

## Routed pages are loaders, not barrel exports

`app.routes.ts` imports every library barrel statically (resolvers, services, table settings), so
`loadComponent: ()=>import('jde-opc').then( m=>m.Page )` splits nothing off: a dynamic import of a barrel needs its whole
namespace, and every page the barrel exports lands in the initial bundle (#351 - 1.99 MB against a 2 MB budget). Each library instead exports its routed
pages as loaders from one file, `lib/pages/<lib>-pages.ts` (`opc-pages.ts`, `access-pages.ts`, `framework-pages.ts`,
`spa-pages.ts`), and the barrel does not export the page class:

```ts
export const loadNodeDetail = ()=>import( './node-detail/node-detail' ).then( m=>m.NodeDetail );
```

The route then says `loadComponent: loadNodeDetail`. A page stays out of the initial bundle only while nothing in that bundle
imports the page's *file*, so:

- what the site or a resolver needs by name - a `tableSettings` constant, a route service, a list route - lives in a file of
  its own beside the page (`gateway-table-settings.ts`, `cards/home-route-service.ts`, `hist-admin/hist-admin-list-route.ts`),
  never in the page's;
- an unused component is not exported from the barrel - that alone kept `node-children.ts` in `main`;
- a component another library embeds by name (`QLList`, in jde-opc's gateway page) keeps its export, and still splits as long as
  every importer is itself lazy.

`setup.sh` holds the build to this with `web/framework/scripts/check-lazy.mjs`, so a pull request's CI run does too.  It reads the
metafile, `dist/my-workspace/browser-stats.json`, which `ng build my-workspace --stats-json` writes, and fails where the initial
bundle holds a component of a `lib/pages` folder or a file that is imported dynamically, or where a page's chunks hold what a page
loads on demand:  the flow editor's canvas, the block editor, the floor's editor, the assistant's panel and `marked`.  What comes
with each of those alone - its package, its model - is in the script's `onDemand` table, by library, and a file made, renamed or
moved behind one is named there.  By hand, from the workspace: `node ../../framework/scripts/check-lazy.mjs
dist/my-workspace/browser-stats.json`.  The budget is for what grows in the initial bundle:  1.31 MB, with a warning at 1.35 and an
error at 1.4.  A build that fails it writes no metafile - raise `maximumError` in the generated `angular.json` from a backup and
restore it afterwards.

## Resolvers

A resolver with no page to show leaves through a `ResolverExit` (jde-framework), taken as `resolve()` starts,
`inject( ResolverExits ).start( state.url )`:  its `failed`, `error`, `forget` and `to` hold the toast, the page dropped from Recently
visited and the redirect.  The router drops what a superseded resolver answers but not what it does, so the exit says nothing and
goes nowhere once its navigation is over;  a resolver that writes to a store the page shares asks `exit.current` first.  A row the url
names and no table has, `$new` where none can be added included, is a `SlugNotFoundError`.

A route whose resolver reads a parent's params is resolved again by the default policy or `paramsOrQueryParamsChange`, never a
`pathParams…` one, which compares the route's own segments alone.  The node page's route is jde-opc's `nodePageRoute`, which the
site takes whole.

## Route rights

`AuthGuard` (jde-access, #232) refuses a page whose table the visitor may not read, before its resolver runs. A route names what
it takes Read on in its own `data`:  `view: ['gateway/histGroups']`, every one of them, or `viewAny`, one of them, each
`schema/slug`, a `:param` in one filled from the url. Name the table the page is there to show, and whatever else its resolver
leaves the page without (`access/acl` for the access detail pages);  a page that gathers tables in tiles or tabs names none and
says each refusal in place. A new key joins the list in the site's `route-rights.spec.ts`, which holds every key against the
server's resources:  one no table has is open to the guard, silently.

Refused, a visitor who has not signed in goes to `/login?next=<url>`, and the login page goes on to `next`;  one who has, or a
site with `login` false, to `/no-access`, jde-spa's `NoAccess` page. `next` is read through `inAppUrl` (`route-utils.ts`) and
navigated as its tree, never as a string. A route that is a page and no place to list - `login`, the catch-all, `no-access` - is
`isUnlisted`, which the home's tiles and the rail (`isSection`), the navbar's default favorites and the search read.

The rights are `RightsStore`'s:  the `resources` list for what is enforced and `userRights` with no id for the caller's own,
joined by `canRead`, which answers false only where the server would refuse, and undefined - open - for what it can not know.
It reads when a guard asks, never from an effect on the user:  a password sign-in signs out and then posts, and a request
between the two opens a session for nobody. It asks `userRights` only of a session the server knows a user for (`AuthStore`'s
`isLoggedIn()`, or `isActive()` for the guest's):  an anonymous one's 401 has it replaced for nothing.  An anonymous session refused the `resources` list, the same 401, is not asked it again until No access' Try again.  A mutation
through any `AppService` reads the rights again, one `MutationCount` for them all, not `AccessService`'s alone.  A write that changes
no right and comes often, as the profile's do with each page visited, is sent by `postQL`, which counts nothing.

A page's actions ask the same store (#760):  `held( key, criteria? )` gives the table's rights, the row's (its own resource where
that is enforced, else the table's, as `Authorize` resolves it) and whether the caller administers the row;  `may` tests one right.
An action the caller lacks is greyed with `disabledInteractive` and a tooltip naming the right, its handler guarding too, and a
page's Access tab is shown only once the read says `administers` isn't false, or fails.  A detail page whose rows hide a tab
names its tabs (`DetailPage.tabs`), so the tab it was left on is kept by its label, never an index.  A row's resource comes from
`resources( schemaName, slug )`, which a caller who can't read the list (the demo's guest) is refused:  theirs is the row's own
where they hold a grant on it, else the table's.  A list's Add takes the same (#761), as QLList's `addRefusal`, which the page above
it reads, jde-framework being below jde-access, or a list of jde-framework's own reads through `ADD_REFUSAL`, which the site fills
with `RightsStore` (CalendarList, on the application server's page and a hub's);  `RightsStore.refusal` words it.  An instance page's tab whose list has a url of its
own that redirects to the page (a gateway's `flows`, where a flow's breadcrumb, Back and Cancel land) names it, `instanceTabPath`,
and InstanceTabs opens that tab when the router's last navigation lost the segment to the redirect.

## Shared styles

A component sheet cannot `@use` another library's partial, so a rule two libraries share is a global class in
`spa/control/src/styles/_general.scss` - `.jde-list-toolbar`, `mat-table.jde-dense`, `.jde-rights-grid`, `.jde-empty` - with
the explanation there once;  qualify it with the element (`mat-toolbar.`) where Material's own rule would win the cascade.
Within one library a partial does it (`opc/control/src/lib/pages/_status.scss`'s mixins), and a
sheet two components of a library share goes in both `styleUrls` (`hist-admin-shared.scss`).

The breakpoints are named in `spa/control/src/styles/_constants.scss` alone (720 extra-small, 959 small, 1024 medium), so a
rule that depends on the **viewport** lives in jde-spa, the one library whose sheets can `@use` it: in `_general.scss` for a
global class (the list toolbar's wrap), else in a jde-spa component sheet (the navbar, the rail, the sidenav). TypeScript reads a breakpoint
through the custom property `_general.scss` publishes (`--jde-breakpoint-small` and `-extra-small`, read by `ScreenSize.isSmall`
and `isExtraSmall`), never from a number of its own. A zone that takes a row of its own at a breakpoint moves there in the
template - an `ng-template` the `@if` on the signal places (the navbar's search, a list toolbar's view group) - never by CSS
`order`, which leaves the tab order behind it (WCAG 2.4.3). A rule that depends on the **room a component has** is a `@container` query in the component's own sheet -
`:host{ container-type: inline-size }` styling its descendants (`paginator.scss`, `hist-threshold-fields.ts`, the cards'
`_columns.scss` on the section around the grid) - or fluid math
(`min()`, `clamp()`) when it is the host itself that changes (`detail-actions.scss`). A `--jde-*` custom property carries a value
for other sheets to compute with (`--jde-form-max-width`), never a condition: a media or container query cannot read one.
`.main-content` is not made a container: inline-size containment brings layout containment, and #329 relies on a table wider
than the pane overflowing its host to scroll the pane sideways.

## Angular style

The Angular CLI's own `--ai-config` template is not generated:  it changed with each CLI and overruled the repo's rulings.  These
are the rules of it the repo holds, and where the repo differs.
- Standalone components, and none sets `standalone: true` or `changeDetection` - OnPush is the default.
- `input()`, `output()` and `model()` (for a two-way `[(x)]`), never the decorators;  signals for state, `computed()` for what
  derives from it, and `set`/`update`, never `mutate`.
- Native control flow (`@if`, `@for`, `@switch`);  `class` and `style` bindings, not `ngClass`/`ngStyle`;  a component imports
  the directives and pipes its template uses, never `CommonModule`.
- Host bindings and listeners go in the decorator's `host` object, not `@HostBinding`/`@HostListener`.
- `inject()`, never constructor injection;  a new root singleton is `@Service()`.
- Prefer Signal Forms (`@angular/forms/signals`) for a new form;  never template-driven.
- Where the repo differs from the CLI:  type strictness stays off, and a value a page must load before it renders starts as
  `null as any` (otherwise `unknown` over `any`).  Components keep their template and styles in files of their own
  (`templateUrl`, `styleUrl`) as a rule, inline only when small.

## Conventions

- Throw an `Error`, never a bare string - `throw new Error( … )`:  a string carries no stack, and the `instanceof Error` tests
  miss it.  `errorText` (`framework/control/src/lib/utils/errors.ts`) still reads a string, for what a library or the server
  hands back.
- A dependency is `#x = inject( T )`, with no type repeated - `inject` infers it from the class or the typed token.  One a
  template, a spec or another class reads is a plain field, `x = inject( T )`, and one a subclass reads is `protected`.
- Indent with tabs, in `.ts`, `.html` and `.scss` alike.
- A component that is not routed - a tab's content, a list inside a page - takes what it shows as an input, since the route outlives
  it.  One that has to read the route ends its subscription with `takeUntilDestroyed( this.#destroyRef )`.  What it awaits before it
  subscribes, saves or emits is checked after against a `Latest` ticket, which its `ngOnDestroy` moves on.
- A resolver is a class implementing `Resolve<T>`, provided on its route;  `helpTopicResolver` is the one `ResolveFn`.

## Commands

Run `ng` from `web/opc/my-workspace`.

- **`ng test` runs Vitest**, not Karma (`@angular/build:unit-test`). It runs every project; `ng test <lib>` runs one. Library
  specs live next to the code in `web/<lib>/control/src/…` and are picked up through the symlink — but only because each
  library's test target is given `buildTarget: my-workspace:build` (by `create-workspace.sh`), which is how the unit-test
  builder inherits `preserveSymlinks`. Without it esbuild realpaths every spec out of the workspace and the target silently
  runs nothing. A library with no spec files errors with "No tests found" and fails bare `ng test`, so keep at least one.
  The environment is jsdom (`ng new` adds it as a devDependency, and the builder picks it), so `window` and a working
  `localStorage` are globals - a spec needs no polyfill for either. It is jsdom 30 here, where `jde-opc.sh` holds it for
  Blockly, and `ng new`'s 31 in a site built without jde-opc, so a spec of the other three libraries has to pass under both:
  31 reads `style.outline = 'none'` back as `'medium'`, for one.
- **Spec helpers** live in each library's `control/src/testing/index.ts`, imported as `jde-spa/testing`, `jde-framework/testing`
  and `jde-opc/testing` - one tsconfig path, `jde-*/testing`, that `create-workspace.sh` writes beside `jde-proto/*` and links
  the folders for. They are never exported from a public-api, and the library builds exclude `src/testing/**`. A spec imports
  its own library's helpers and those below it:  the route, router, title, profile and `screenSize` stubs, `flush`/`stable`
  and `Blank` from jde-spa;  the detail-page harness, `openRoute`, `snackbarStub`, `dialogStub`, `qlAnswering`, the schema
  builders, `BundledHighcharts`, `SocketProtoService` (a ProtoService on sockets the test answers), `sessionServer` (an HttpClient before a server that holds
    sessions) and the `fetch` stubs from
  jde-framework;  `TestGateway`, `fakeGateway` and the node and historian fixtures from jde-opc.
- **A spec is written one way:**
  - `describe`, `it`, `expect` and `vi` are vitest globals, so nothing imports from `'vitest'`.  A mock's type is
    `ReturnType<typeof vi.fn>` or its helper's.
  - Arrows are `()=>{` and `x=>x.y`, with no spaces around `=>`.
  - TestBed is configured in a factory each `it` calls (`create`, `configure`, `open`), never in `beforeEach`, and the factory
    returns what the test reads:  the subject, its fixture and the stubs it asserts on.  Nothing is a `let` at module or
    `describe` level, or a `static` array or counter on a stub class;  a stub component is read off the fixture
    (`By.directive`).  A `beforeEach`/`afterEach` pair is for the environment alone:  console silencers, `vi.stubGlobal`,
    fake timers, `localStorage`.
  - TestBed resets itself between tests, so `TestBed.resetTestingModule()` is only where one `it` builds twice, saying so.
  - Waiting is `flush( turns )`, or `stable( fixture, passes )` for a page - not a `setTimeout` promise,
    `fixture.whenStable()`, `await Promise.resolve()` chains or `vi.waitFor`.  Fake timers are for code that sets a timer of
    its own, and `TestBed.tick()` runs effects where there is no fixture.
  - A collaborator a test asserts on is a `vi.fn()` or `vi.spyOn`, read through `.mock.calls` or `toHaveBeenCalled…`, not a
    hand-rolled `calls.push`/`++count`.  An output's or an observable's emissions may still be collected in an array.
- `ng build <lib>` works, but only in dependency order — a library whose dependencies are not yet
  in `dist/` fails with `Cannot find module 'jde-spa'`. Build `jde-spa` first, or just build the
  application (`ng build my-workspace`), which compiles every library from the symlinked sources.

## Verifying in the browser (claude-in-chrome)

The extension drives the user's own Chrome profile, which is signed into Google as the app's owner account. Nothing needs
configuring — no Claude Code permission rule, no extension site setting — but the sign-in only happens on `/login`, so
**navigate the tab to `http://localhost:4200/login` first** (backend up per the `run-services` skill — `driver.sh start
appserver gateway` or `hub` — and `ng serve` on 4200). Google Identity Services runs with `auto_select` and the saved
`googleLoginHint`, so the sign-in completes with no click in ~3–5 s. Confirm it, then go to the route under test:

```js
JSON.parse( localStorage.getItem('user') )?.email   // the owner's address when signed in (works on any route)
```

- After the sign-in the page may stay on `/login` (silent renewal) or land on `/` (credential path) — don't infer
  anything from that; check `localStorage.user` / `user()` and navigate explicitly to the route under test.
- The One Tap / FedCM prompt is browser UI and never appears in a CDP screenshot; read state through `javascript_tool`
  (dev mode exposes `ng.getComponent`), not screenshots. Screenshots inside a detail page's `mat-tab`s also time out
  with the page alive, and the first click after a navigation often only hovers — click again.
- Never type Google credentials. If `user()` is still `undefined` after ~10 s, stop and ask the user to sign into Google
  in that Chrome profile once by hand — Google blocks *interactive* sign-in under any DevTools-driven browser; only the
  already-signed-in silent path works.