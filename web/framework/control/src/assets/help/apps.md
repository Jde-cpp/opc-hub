# Applications

The [Applications](/apps) page shows every service that is registered with the application server.

Each card shows:

- the program
- the instance name
- how long it has been up
- its memory
- the host it runs on

Open a card for the instance's own page.

Which services are registered is known to every user.

A service's uptime, memory and host take **Read** on the `app/instances` resource once it is enforced. Without it the page is refused. See [Access](/help/access#what-the-hub-gates-and-what-it-does-not).

Which cards there are depends on how the services are laid out.

## Stand-alone

The installer's layout: the application server and the gateway run as one process, the hub, which registers once.

### OpcHub

The **OpcHub** card comes first. It is the process this site is served by.

Its page has thirteen tabs:

- **Connections**, the OPC UA servers the hub talks to, described under [Gateways](/help/gateways)
- **Templates** and **Groups**, its historian's, described under [Historian groups and templates](/help/gateways/groups)
- **Flows**, the flows it runs, described under [Flows](/help/gateways/flows)
- **Machines**, **Lines** and **Reasons**, its OEE's, described under [OEE](/help/gateways/oee)
- **Endpoint**, its own OPC UA endpoint and the sessions on it, described under [Gateways](/help/gateways)
- **Watch**, which opens the watch list, described under [Watching](/help/gateways#watching)
- [Logs](#logs)
- [Log Settings](#log-settings)
- [Web Sessions](#web-sessions)
- [Calendars](#calendars)

There is no application server card beside it. The hub's calendars, log and log levels are the application server's as well.

## Distributed

The application server and the gateways run apart, and each registers on its own.

### Application server

An application server instance's page has four tabs:

- [Logs](#logs)
- [Log Settings](#log-settings)
- [Web Sessions](#web-sessions)
- [Calendars](#calendars)

### Gateways

A gateway instance's page has the [hub's tabs](#opchub) but Calendars, which are on its application server's page.

### OPC servers

An OPC server instance's page has three tabs:

- [Logs](#logs)
- [Log Settings](#log-settings)
- [Web Sessions](#web-sessions)

The installer can add an OPC server of its own:

- On Windows it is the optional **OPC UA Server** component, off by default.
- On Linux the `.deb` ships it but leaves it stopped until `sudo systemctl enable --now jde-opcserver`.
- The tarball's `install.sh` starts it only with `--opcserver`.

Once it runs, its card shows beside the hub's.

A **PLC Emulator** card shows the same uptime, memory and host as the others. It is marked *No details page*, because there is no page to open.

## Logs

The entries this instance has logged, newest first, a page at a time. There is no narrowing by application, date or text.

The hub's log also holds the lines each connected application sends it.

A day's entries are kept for a year.

After a month a day keeps only the entries at Information or above, and an exception's at Debug or above.

The `retention` and the `trim` under `logging.proto` in the instance's settings file change these.

You see only the lines of applications whose log you may read, once that application's `logs` resource is enforced. For the hub it is `app/logs` on the Resources page.

The tabs above the toolbar switch between saved views. The toolbar holds:

- the *Level* filter, which hides everything below the level picked
- the refresh button, which reloads from the top
- on the right, three buttons:
  - the hide button hides every entry with the selected entry's message
  - the next button goes to the next entry with that message, reading on through the log for one
  - the show button brings back every message you hid

Select a row by clicking it, or with Enter. Hide and next act on that row. Show needs no row.

The messages you hide stay hidden the next time you open a log, until you show them again.

The view's menu and the column headers choose the columns shown and their sort. See [Views](/help/lists#views) for more on views.

In the table, the *Time*, *Level*, *Message*, *File* and *Function* headers sort as well. *Line*, *Tags* and *User* do not.

The *Time* column shows the time of day. Hover it for the full date, which matters once paging reaches an earlier day's entries.

The pager under the table turns the pages. **Page size** in the view's menu sets how many entries each page holds, 21 unless the view says otherwise.

## Log Settings

The log levels the instance is running with, by tag.

Rows marked *Configured* come from the instance's own configuration. Rows marked *Override* were saved for this instance from this page. An override replaces the configured level until it is removed.

Each log the instance writes has its own tab:

- **Binary**
- **Remote**, the log sent to the application server
- **Text**

A tab for a log the instance does not run says so. Its rows are saved but apply to nothing.

Changing a configured row's level makes it an override, and the undo button reverts it. The *Default* row's undo button removes a saved default override too: the row reads *Removed on save*, and after the save it shows the level the configuration gives.

To set a level for a tag that is not listed, pick the tag in the blank last row, then its level. The delete button on such a row removes the override, and the tag falls back to its configured level or the default.

To silence a tag, set its level to *None*.

Changes wait until you press **Save**; **Cancel** drops them and reloads what is saved. A saved change is pushed to the running service at once and kept, so the service applies it again at every start.

An instance that is not connected cannot report what it runs with, so only its saved overrides are listed.

A change made then is picked up when the service next starts.

## Web Sessions

The web sessions the instance holds: one for each signed-in browser or service, and one for each address that has called it without signing in.

A row shows:

- the user, *anonymous* for a session that never signed in, or *unknown user* when the signed-in user cannot be named
- the address the session came from
- when it last made a request
- when it expires if it makes no more

The refresh button reloads the list.

Every instance's Web Sessions tab asks the application server. It answers for its own instance. For a stand-alone gateway or an OPC server it asks over the socket that instance registered on.

An instance that is not connected cannot be listed.

Once the `app/sessions` resource is enforced, listing needs **Read** on it. It is not the gateway's `gateway/sessions`, which gates the gateway's OPC sessions.

A session cannot be ended from this page. The id that ends one is the session's own credential, which the page never shows.

## Calendars

The shift calendars: when a plant is planned to run. They belong to the application server and are shared with every gateway, so the tab is on the application server's page, and on a hub's.

The list shows each calendar's time zone and the start of its production day. Press **Add** for a new one, or open a row for its shifts and holidays. See [Shift calendars](/help/calendars).