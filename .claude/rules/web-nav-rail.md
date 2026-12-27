---
paths:
  - "**/shared/nav-rail/**"
  - "**/shared/navbar/**"
---

# The rail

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