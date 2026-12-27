# Navigation

The bar across the top of every page carries:

- the home link
- the favorites
- the search box
- the account, theme, favorite (star), assistant, help and breadcrumb buttons

A site may also have a rail down the left edge of every page, with an icon for each section of the site but help, which is the bar's help button.

## The rail

Where the site has a rail, each icon opens its section, from any page. The section you are in is filled.

A section's name is under its icon. A phone shows the icons alone; hold one for its name.

Favorites the bar has no room for sit under the sections. See [Favorites](#favorites).

## Search

Type into the search box, or press `/` to jump to it. In a text field the key types a `/` as usual.

Matches drop down as you type. `Enter` opens the highlighted one, or the first match when nothing is highlighted.

The search covers the site's pages and the records the site knows about. A prefix narrows it to one kind of record:

| Prefix | Finds |
|---|---|
| `user:` | users |
| `role:` | roles |
| `group:` | groups |
| `resource:` | resources |
| `node:` | nodes on gateway connections |

Nodes on a gateway connection appear once that connection has been browsed in this session.

On a connection's own pages, only that connection is searched.

A node id typed there opens the page that shows the node, such as `ns=2;i=1001`, or `ns=2;s=Tank1` with the identifier's own case.

An object opens its own page. A variable or method opens the page of the object it sits on.

Typed on any other page, a node id shows a notice to open a connection first.

## Favorites

The buttons at the left of the bar are favorites.

New profiles start with one per top-level section but help, which is the help button. Beside a rail they start with none, since the sections are in the rail.

The star button at the right of the bar adds the current page. It is gold when the page is already a favorite.

A page the bar or the rail already opens has no star: the home page behind the site's name, and beside a rail each section's page.

Name the favorite as you like. A folder name is optional; a folder shows as a drop-down.

On a page that is already a favorite, the same dialog renames or removes it.

When you are signed in, favorites are saved with your profile, so they follow you between browsers. Changes made while signed out are not kept.

Beside a rail, a favorite the bar has no room for moves to the rail, under the sections. The last favorite moves first, and comes back when the window widens.

In the rail a favorite shows its page's icon, or a star. A folder shows a folder icon and opens its list.

A phone's bar holds no favorites. Beside a rail every one is in it, and without one the search box still reaches every page.

## Breadcrumbs

The chevron button at the right of the bar shows or hides the breadcrumb trail beneath it. Each crumb links back up the path. The setting is remembered in this browser.

## Themes

The paint-bucket button picks one of the site's color themes. The choice is remembered in this browser.

## Signing in and out

The account button at the right of the bar shows who is signed in.

Signed out, it opens the [login page](/login). A site that offers no sign-in shows no account button.

On a site with a guest user, a visitor who has not signed in shows as *Guest*, and sees what that user's roles read. The sign-in button stays beside it, unless the site offers no sign-in.

Signed in, clicking it signs you out at once and returns you to the login page.

## Assistant

Where the site offers an assistant, the assistant button at the right of the bar opens its panel at the right edge of the page.

Press the button again, or the panel's Close or `Escape`, to close it.

## Help

The `?` button opens the help topic for the page you are on. A page with no topic of its own opens this one.

Inside the help section, it opens the [help index](/help).