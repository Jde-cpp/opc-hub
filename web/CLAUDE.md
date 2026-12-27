# CLAUDE.md — `web/`

Guidance for the Angular side of the repo:  its style (Angular style, Conventions) and what is specific to its layout.  Put
durable frontend guidance here - this file is tracked, and the workspace has no CLAUDE.md of its own.

A section of one line names the `.claude/rules/web-*.md` file that holds it.  The file loads by itself when you Read or Edit a
file it names;  read it first if you work on that feature any other way.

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

`.claude/rules/web-help.md`, loaded with a help file (`assets/help/*.md`, a `help-topics.ts`, the help page and services,
`app.config.ts`):  where the markdown lives and is served, `HELP_TOPICS`, `helpTopicRoute`, and `marked`, imported dynamically alone.

## Add-ons load by URL

`.claude/rules/web-highcharts.md`, loaded with a chart, a trend, `highcharts-loader.ts`, `highcharts-addon.sh` or a `setup.sh`:
Highcharts Stock is never bundled, `HighchartsLoader` imports it by URL, and the build fails on a bundled copy.

## The fonts

The site serves its own fonts and asks Google Fonts for nothing, since a plant's network may not reach it:  without the icon font every
icon is its name in letters.  `jde-spa.sh` installs `@fontsource/roboto` and `material-icons` at exact versions, and jde-spa's
`styles/_fonts.scss`, which `_general.scss` uses, takes from them the weights 400 and 500 and the `material-icons` class.  The build
lays the files in `media/`.  A site's `index.html` has no font `<link>`, and one that comes back is a silent fetch at every visit.
An icon is one of Material Icons, by `mat-icon`, never Material Symbols, which has names the font lacks (`monitoring`).

## The flow editor's canvas

`.claude/rules/web-flows.md`, loaded with a file under `gateway-detail/flows/` or `model/flow-nodes.ts`:  `@foblex/flow` is imported
only under `flows/canvas/`, dynamically, and the node catalog mirrors `libs/flows`.

## The block editor

`.claude/rules/web-flows.md` too:  Blockly is imported only under `flows/blocks/`, and reached through `FlowBlocksLoader`.

## The floor's editor

`.claude/rules/web-oee-floor.md`, loaded with an `oee-floor*` file:  the editor and its model load when Edit is pressed, never
statically.

## The assistant's panel

`.claude/rules/web-chat.md`, loaded with a file under `shared/chat/`:  the button is all that loads with the site, and an answer is
rendered through `chatMarkdown`, never as trusted HTML.

## The rail

`.claude/rules/web-nav-rail.md`, loaded with a file under `shared/nav-rail/` or `shared/navbar/`:  the sections down the left edge,
drawn from Material's tokens, and the navbar's overflow into it.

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