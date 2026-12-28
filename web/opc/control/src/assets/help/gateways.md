# Gateways

A **gateway** is a running OPC gateway service. It holds **OPC UA server** connections.  Each connection exposes that server's address space as a tree of **nodes**.

## Browsing

The [Gateways](/gateways) page lists the gateways. From there:

- a gateway lists its connections
- a connection opens the root of its address space:
    - **Objects**, the server's own nodes
    - **Types**, the type trees
    - **Views**


A node page has these tabs:

- **Children**
- **Attributes**
- **References**
- **History**, when the server keeps the history of any of its children that you may read, or a group of the gateway's historian holds one
- **Events** and **Alarms**, on an object or view that raises events
- **Permissions**, for the bundled OPC server

Every kind of node has a page - an object, a variable, a type, a view - but a method, which is a **Call** on its object's row.

**Children** lists what hangs under the node, of every kind, with the current values of the variables. Click a name to descend; the breadcrumb trail leads back up.

The box at the start of a variable's row subscribes to it, and its value then updates live.

The **System nodes** switch shows the nodes of the OPC UA standard's own namespace, hidden by default: the **Server** object with its hundreds of diagnostics and capabilities, and the nodes of the type trees under **Types**. Objects, Types and Views themselves always show. Everything inside Types is the standard's, so with the switch off its page says the system nodes are hidden and offers to show them. A server's own types sit under the standard's base types there.

A variable of a structure type shows its value as a small table of its members by name. A member that is itself a structure is a table inside it. One whose type the server gives no definition for says it is undecoded, with the type in its tooltip, and cannot be written. The History tab, the Attributes tab's Value row and the watch list show a structure the same way.

An enumeration shows the name of its value, here, in the history table and on the watch list.

A variable's page lists the variable itself first, with its value, status and subscribe box. Then come its properties, such as the EURange, EngineeringUnits or EnumStrings a server declares, and on a structured variable its member variables, each with a page of its own. A variable the server keeps history for may list its **HA Configuration** too.

A method row has a **Call** button. Its dialog takes a value per input argument, named and described as the server declares them; an enumeration of the server's own is a choice of its values. It shows the call's status, each argument's where the server refused one, and the outputs.

The server decides who may call a method. The bundled OPC server asks for Execute on the object, and a node-access grant on the method itself counts too: a grant there lets you call that method alone, and a deny there refuses it whatever the object allows. The bundled OPC server's pumps demo has one to try: **pumpManual**'s **toHertz** turns a speed in rpm into Hz.

**Status** is the quality the server gives a value: **Good**, **Uncertain** or **Bad**, as OPC UA defines them. It shows by name, such as `Good`, `UncertainSensorNotAccurate` or `BadSensorFailure`. A variable whose value is a StatusCode shows that value by name the same way, and its Write takes it as hex.

A suffix adds what the server says about the reading itself:

- `+Low`, `+High` or `+Constant` when it is pinned at a limit
- `+Overflow` when readings were lost
- `+StructureChanged` or `+SemanticsChanged` when the node's definition has moved under it

Hover over the status for its numeric code.

A status that is not plain Good shows as an icon beside the value. The icon is an error mark for Bad, a warning for Uncertain, and an *i* for a Good that carries a note. Its tooltip gives the status.

The **Status** column is hidden in the default view. Tick it under **Fields** in the view's menu to read, sort or filter on it. The icon then moves into that column.

Hidden the same way: **Source Time** and **Server Time**, the timestamps the server sent with a subscribed node's last value, blank until one arrives; **Reference Type**, the reference the parent holds the node by; and **Type Definition**, the node's type. The last two show as node ids.

The **Write** button beside a value, and **Write…** on the row menu, open a dialog that takes a value of the variable's type:

- a Boolean: a toggle
- a numeric type: a number box. A 64-bit integer takes any value of its type, past what a double holds exactly.
- a DateTime: a date and time to the millisecond, in the browser's local time
- a String: text
- a Guid: `8-4-4-4-12` hex digits
- a ByteString: hex
- a NodeId: `ns=2;i=5`
- an ExpandedNodeId: `svr=1;nsu=urn:x;i=5`
- a StatusCode: hex with `0x`, or decimal
- a QualifiedName: its namespace index and name
- a LocalizedText: its text and, where one is wanted, its locale. A blank locale keeps the one the value had.
- an enumeration: a choice of its values

An array is a list of those, with elements added and removed. Its **Index range** writes a slice alone: `2` for one element, or `2:4` for a run. The slice's elements are shown for editing, and the rest are left as they are.

A structure is written member by member, each as its own value is.

The dialog sends the write and closes with the value the server reads back, which the row shows with its status. A refusal stays in the dialog for another go, whether the server refused or the gateway did, for a value that does not fit the type.

A **Bad** value is not a reading: the row keeps the last value it had, dimmed and with no Write, until the server sends one that is not Bad. An Uncertain value is a reading, and is shown and written as usual.

When the connection to the gateway is lost, a line above the table says so and the ticked rows are dimmed: their values are the last ones known. They come back by themselves once the gateway does.

A value cell also has no Write when the server reports the node read-only for the signed-in user - its access level carries no *CurrentWrite* right. A **lock** beside the cell says which it is, and its tooltip gives the reason and the rights the server did grant; switch on the **Access** column to see those rights for every row at once. Where the server reports no access level at all - some third-party servers do not - the Write stays and the server's own refusal, with its status code, is the answer.

A value cell reads *no read access* when the server will not let the signed-in user read the node. Its Status is blank. Its tooltip says to ask an administrator for a role that can read it.

A variable row's menu, the three dots at the end of the row, has **Watch**: it adds the node to the gateway's watch list, where any variable of any connection is watched live under the sampling it asks - see [Watching](#watching). The eye button beside the **System nodes** switch opens the list.

**Attributes** lists every attribute of the node's kind, as OPC UA defines them. First come the ones every node has: its id, class, browse name, display name, description and write masks. Then come its kind's:

- a variable's value, data type, value rank, access levels, sampling interval and historizing flag
- a method's executable flags
- a type's abstract flag
- a reference type's symmetry and inverse name

An attribute the server will not serve shows its status in place of a value. The **Value** row carries the reading's status and both of its timestamps, the source's and the server's, as a subscription does; the value itself is edited on the Children tab. Where the node's **UserWriteMask** has an attribute's bit - the server's word on what you may write - the attribute is an editor: type a value and leave the box, or tick the box, and it is written and read back; a display name or description keeps the language it had. Clearing a description removes it; a display name can't be cleared, and its box shows the name again. The bundled OPC server gives the bits for Update on the node, but those of the write masks, the access levels and the access restrictions only for Administer. The bundled OPC server's pumps demo has one to try: **pumpManual** takes a new display name and description, where the other pumps carry no write mask and the server refuses.

**References** lists every reference of the node in both directions: its direction, the reference type by name, the target node, the target's class and its type definition. A forward reference leads from the node - HasComponent to a child, HasTypeDefinition to its type; an inverse one leads to it - Organizes from the folder that holds it. Click a target to open its page; a target the gateway cannot place under the root says so.

**History** trends the node's historized children and lists their values. Where the server keeps its own history and the gateway keeps a group's too, a toggle picks the source, **Server** or the group by name, and the chips are the source's nodes. The chips pick the nodes, up to eight. The trend is stepped by default - a value holds until the next - or interpolated; drag to zoom, shift-drag to pan, and the strip under it scrolls. A `Bad` reading is a gap in its line, flagged `!` with its status; an `Uncertain` one keeps its value under a triangle. The trend needs an add-on the install does not include - see [Trend chart](#trend-chart); without it the tab is the table alone. Opening reads the latest values; **Load earlier** reads the page before them, as does panning to the left edge. **Live** appends values as the server publishes them; after a lost connection the tab reads what the server stored meanwhile. On a group it is the gateway's own stream: the tab opens on the last ten minutes the historian stored, from each node's value before them, and appends each record as it is stored, so the trend matches the archive; an edit's change is redrawn where it lands, and a connection lost is taken up again once the gateway is back, with the values stored meanwhile; an edit made meanwhile shows once the tab opens again. Turned off and on again, Live takes up from the values held, or opens on the last ten minutes again when none of them is that recent. A ring on a group's line marks a heartbeat, a stored repeat of the value before it, so a flat line reads as a feed that is up. The table lists every value loaded, newest first, with both timestamps and the status.

**Aggregate** reads one of the aggregates the server lists - `Average`, `Minimum`, `Count` and the rest of its `AggregateFunctions` folder - in place of the values, one per node for each interval of the length set beside it, in seconds, minutes, hours or days; a length typed is read on Enter, or once the field is left. The intervals sit on the clock, so a one-hour interval runs from the top of each hour, and each value is stamped at the start of its interval; the trend holds it across the interval when stepped. Opening reads the latest intervals up to now, and **Load earlier** the intervals before; past a range with no data at all, it goes on from the latest value before it, until the history begins, and no range starts before 1970. A `Partial` status marks an interval the history did not cover whole, an `Interpolated` one a value derived from the records around it rather than read; an interval with no record is `BadNoData`, a gap in the trend with no flag. Nothing is published live - an aggregate is computed by the server on each read - and no row offers a replace or a delete, since an aggregate is not a record; the **Edit** menu still is, and the tab reads the aggregates again after an edit.

The **Values** / **Modifications** toggle on the tab's bar picks what the table lists. **Modifications** lists the edits made to the history instead of the values: for an insert the value put in, for anything else the value it replaced or deleted, each with the kind of edit, when it was made and by whom. When the server lets you write a node's history, or the gateway grants Update or Delete on a group through an enforced resource, **Edit** offers **Insert a value** at a time that holds none, **Replace a value** at a time that holds one, **Update a value**, which does either, **Delete a range** and **Delete at times**; a value's row has a replace and a delete of its own. The server applies its own rules and answers each value: the bundled OPC server leaves a range's end out, deletes the one value when the start equals the end, and refuses a delete at a time.

**Thresholds**, on a group, lists the group's members with each threshold's effective value - the deviation band and its format, the least and most time between stored values, and whether a value holds until the next - and where each comes from: the member's own row, its template member, the group, or the default. Where the gateway lets you update the rows, the edit button on a member overrides a column, or clears an override so the member inherits again; the gateway applies the change to the running group at once, and the list reads again so a cell shows what it resolved. An enumeration stores every change whatever its row says, so its deviation cells say `n/a`. A deviation in percent of the InstrumentRange or the EURange needs that range from the server: a member whose node has no usable one stores every change too, so its deviation cells are greyed and a warning names the missing range; changing the format or the deviation puts it right. Until the server has described a member, its band waits, and the deviation cell says so.

**Events** shows on an object or view whose EventNotifier says it can be subscribed to - the **Server** object always, since a server emits every event from it, and any object the server marks, such as the bundled OPC server's **pumpManual**. The tab subscribes to the node's events and lists them newest first: the event type, its source node and name, its time and the time the server received it, its message and its severity, the fields every event has. **Fields** adds a column: type a field's name below the event type - `Rpm`, or `2:Rpm` with its namespace index, or a path such as `EnabledState/Id` - and press Enter; the gateway asks the server for it with the rest, and the choice is kept on this browser for the node. **Pause** holds what arrives until **Resume**, which adds it; **Clear** empties the table. **Load from** reads the server's own event history from the time given to now, where the server keeps one, each event once by its id; the bundled OPC server keeps none and says so. A server that refuses the subscription shows its status, and a connection lost to the gateway subscribes again once it is back. The bundled OPC server's pumps demo has an event to raise: **pumpManual**'s **raiseEvent** takes a message and a severity, and the event carries the pump's rpm as its `Rpm` field.

**Alarms** shows beside Events on the same nodes. It is the same stream of events kept by condition: one row per condition the server retains - an alarm that is active, or not yet acknowledged or confirmed - with its source, name, branch, severity, message, the Enabled, Active, Acked and Confirmed states, the last comment and the time of the last transition. A row is replaced by the condition's next event and goes once the server says it is retained no more. When the tab opens, and on **Refresh**, the server replays every retained condition to this connection, so what was already alarming shows at once; on the **Server** object the replay comes between the server's RefreshStart and RefreshEnd events, which also clear the rows the server did not replay. If the server discards events because too many arrive at once, the tab says the list may be incomplete until the next **Refresh**; a server that asks its clients to refresh gets one. **Acknowledge** asks for a comment and acknowledges the condition, **Confirm** confirms an acknowledged one, and **Comment** adds a comment alone; each goes to the server as a call on the condition, and one the server refuses - acknowledging twice, say - shows the refusal on the row until the condition's next event. The bundled OPC server's pumps demo has an alarm: **pumpManual**'s **overspeed** goes active when the pump's `motorRpm` passes its `HighLimit`, or through its **Raise** method, which holds until the rpm next crosses the limit.

**Permissions** shows who may read and write the node. A grant here adds to what a user holds on the server's `nodeIds` table, and a deny here wins over it. It is offered for the bundled Jde OPC server only: that server enforces the hub's node rights itself, where a third-party server decides what its own users may do in its own configuration - see [What the hub gates](/help/access#what-the-hub-gates-and-what-it-does-not).

The address of a node is in the page's url, so a node page can be bookmarked or made a favorite.

The navbar search finds nodes by name in every connection this session has opened. The first search crawls a connection's tree once, to the depth and node limits under `gateway.search` in the gateway's settings. Later searches answer from memory. Inside a node tree only that connection is searched, and a node id - `ns=2;i=1001` - opens the node's own page, or for a method the page of the object it sits on. The gateway walks up from the node to the Root folder for the path, so a type or a view opens too. A node the connection does not have, or one the gateway cannot place, has no page, and the search says so.

### Trend chart

The trend draws with Highcharts Stock, which the install does not include: its licence is a commercial one. A site that holds one copies the `esm` folder of Highcharts Stock 13 - the one in the `highcharts` npm package - to `addons/highcharts/esm` under the Web UI's folder, `/opt/jde-cpp/web` for the package, `~/.local/share/jde-cpp/web` for the per-user install and `<program dir>\Web` on Windows, and reloads the page: the hub serves it from there, with no restart. Without it the History tab lists the values in the table alone and shows no line-shape toggle. If the folder is there and the trend says it could not load Highcharts Stock, reload the page; if it says so again, copy the whole `esm` folder again, since the trend needs every file it imports. An upgrade keeps the folder, on Windows whether or not Setup uninstalls the earlier version first. Uninstalling on Windows, or `install.sh --uninstall`, removes the folder with the site; the package leaves it.

## Watching

The **watch list** is a page under a gateway's instance page, `apps/gateways/<instance>/watch`: live values of variables from any of the gateway's connections, side by side, each under the sampling its row asks. The **Open the watch list** button on the instance page's **Watch** tab opens it, as does the eye button on any node page of the gateway. The list is yours: it is kept with your profile, so it is there on another browser, and it is not another user's. Until you sign in there is no list to keep: **Watch** is greyed out, and the rows you **Add** on the page last until you leave it.

A row is added two ways: **Watch** on a variable's row menu on a node page, or **Add** on the list. Add takes a connection and either a node id - `ns=2;i=1001` - or part of a name. A name searches that connection as the navbar search does and lists the hits; tick the variables among them. A node the connection does not have, or one that is no variable, keeps its row and says so in **Status**. **Remove** is the cross at the end of the row.

The columns:

- **Connection** and **Node**: the node by its display name, linked to its page where the gateway can place it, with its id as the tooltip
- **Value**: an enumeration of the server's own shows by the name of its value, and a StatusCode by its code's name
- **Status**: the reading's quality as the node pages show it, with the same icon beside the value where the column is hidden
- **Source Time** and **Server Time**: the reading's timestamps
- **Sampling** and **Queue**: what the row asks, with **Revised** beside each, what the server answered
- **Discard** and **Filter**

The view tabs, the view's menu and the column headers choose the columns, sort and filters, saved as the node tables' views are; see [Views](/help/lists#views). **Refresh** reads each node's description again. The values are the subscription's, and need no refresh.

The tune button on a row sets its **parameters**, what the row's item asks its server for:

- **sampling interval**, in milliseconds, 0 for the server's fastest
- **queue size**, how many samples the server queues between publishes
- **discard**, which sample a full queue drops
- **trigger**, the data-change filter's: whether the server reports a change of status alone, of status or value, or of those and the timestamp
- **deadband**, what a value change has to clear: absolute, in the value's units, or a percent of the node's EURange

Blank is the gateway's default: 500 ms, a queue of one, oldest discarded, and no filter, which is the server's own StatusValue trigger and no deadband. The server may revise the sampling and the queue to what it supports, and refuse a filter it cannot apply - a percent deadband on a node with no EURange, for one: the row's status says so, and the row stands as it was. A change takes effect as it is applied, and the saved list keeps it.

One item per node per session stands at the gateway, so two listeners of one node - two of your browser tabs, a node page's tick and the watch list - share it, and the rule is strictest wins: the item samples as fast as the fastest ask, queues as many as the largest, and reports on the most inclusive trigger with the smallest deadband; a listener with no filter asks the server's default, which includes every value change. A listener that asked for a deadband on a node another watches unfiltered gets the unfiltered stream, more than it asked and never less. The **Revised** columns show what the item runs at now: when another listener joins or leaves and the item is modified for it, every listener's row is told, and where the server refuses that change the values shown in red are what the item still runs at, with the refusal in their tooltip - as they are where your own edit of the parameters fails. A `/gateway/subscription` block in the gateway's settings sets the subscription every client shares - its publishing interval among others.

When the gateway goes away, the list says so, dims the values it last had and asks for its rows again, every few seconds until the gateway is back.

The **Trend** tab draws the rows ticked in the list's **Trend** column, up to eight, with the History tab's chart - the same lines, range buttons and strip, stepped or interpolated - over the values the page has received since it opened: each row's last **1 min**, **10 min** or **1 h**, behind its newest value, with the value before that window so a stepped line reaches its edge. The chart opens zoomed to the window and follows the newest value; its own buttons zoom to anything else it holds. Every row's values are kept, whether or not it is ticked, so a row ticked shows its window at once; a row removed takes them, and leaving the page drops them all, since there is nothing earlier to load. Where two ticked rows share a name, the legend spells each by its path, and adds the connection where those differ, as two connections may hold one node id. The window chosen is kept on this browser. The chart needs the add-on the install does not include - see [Trend chart](#trend-chart); without it the tab says so.

## Instances

Under [Applications](/apps), a gateway instance's page has the tabs [Applications help](/help/apps#opchub) lists. Its own nine:

- **Connections** lists its server connections. The **Status** column reads *Connected*, *Idle* or *Error*. Press **Add** to connect the gateway to another OPC server, or open a row to edit one.
    - Once an admin enforces the gateway's `sessions` resource, the **Sessions** and **Clients** columns need *Read* on it. Without it they are blank, and the list shows the rest, the status included.
- **Templates** and **Groups** are the gateway historian's: what it stores, and by what rules. See [Historian groups and templates](/help/gateways/groups).
- **Flows** are the flows the gateway runs: nodes wired on a canvas, from a source such as a data change to a sink such as a derived variable. See [Flows](/help/gateways/flows).
- **Machines**, **Lines** and **Reasons** are OEE's: the machines whose stops and figures the gateway works out from its groups, the lines that combine them, and the reasons a stop is coded with. See [OEE](/help/gateways/oee).
- **Endpoint** is the gateway's own OPC UA endpoint, where a SCADA or any UA client reads what the gateway collects. See [Endpoint](#endpoint).
- **Watch** leads to the gateway's watch list, the live values you chose to follow, through its **Open the watch list** button. See [Watching](#watching).

A connection's page holds its **URL**, **Certificate URI** and **Default Namespace** on the **Properties** tab, with the [connection settings](#connection-settings) under them, saved with **Save**. The Default Namespace is the namespace a bare name in a node page's url belongs to, beside the standard's own; a node of any other namespace is spelled `<ns>~<name>`. Empty or 0 is 1.

**Kind** says what the connection is. **OPC UA**, the default, is a server at the URL. **Open Protocol** is a tightening controller - an Atlas Copco Power Focus, or another vendor's controller that speaks Open Protocol - which the gateway reads through a driver of its own, and the form takes the controller's **Host** and **Port**, 4545 unless the controller's virtual station listens on a port of its own, its **Time Zone**, and under **Revision ceilings** the highest revision to ask of a MID, `0061:3`, for a controller that answers a revision it implements badly; empty asks the highest the driver speaks.

The driver serves the controller as an OPC UA server on the gateway's own machine, so the connection browses like any other:

- `Result`, a variable per field of the last tightening
- `Counters`
- `Selected`
- `Alarm`
- `Commands`, the methods
- `_Op`, the driver's diagnostics

Three things to settle before adding a Power Focus 6000 or PF8. The gateway's connection is one more client beside the line PLC's or an MES's, and a controller with one slot gives it up: give the gateway a **virtual station** of its own, whose port is the Port above. Set that station's **Disconnect action** to *None*: a station that locks the tool when its client disconnects stops the line whenever the gateway restarts, and the gateway never asks for the lock itself. And set the **Time Zone** to the zone the controller's clock keeps, not the server's: a result is stamped with the controller's own time read in that zone, and a connection left at the default on a server in UTC stamps every result hours off. Empty is the gateway's own zone, right where the two keep one clock.

A result is kept by a historian group as any variable is, with one rule: a member on `Result` records every result only when it has no **Min Time Interval**, which samples on every write; a member with one is sampled on a clock and keeps the last result of each interval. See [Historian groups and templates](/help/gateways/groups).

**Test Connection** has the gateway connect with the values on the form, saved or not, and the **Connection** tab shows the answer: the server's details, or *Not connected* and why - a wrong URL, a certificate the gateway does not trust, a server that does not trust the gateway's. On a saved connection it also retries one the page opened *Not connected*. The test saves nothing and opens no lasting session; a connection that passes still has to be saved. It does issue the certificate the gateway presents for the connection, if there is none yet - the one the saved connection then uses. On an Open Protocol connection the gateway speaks to the controller itself, and the tab shows the controller's identity: its name, system, software versions, serial number and station. A saved Open Protocol connection's **Connection** tab shows the driver's `_Op` instead of a server's details: whether the link is up and since when, the last error, the reconnects, the controller's identity, the revision settled per MID, link level, the controller's clock against the gateway's, and the results written and lost - a field that has no value yet says so.

**Discover** is a UA server's; an Open Protocol controller answers none. It asks the URL on the form what it offers, with no certificate and nothing saved: the servers found there - a Local Discovery Server at `opc.tcp://host:4840` lists the servers registered with it, and a server answers with itself - then the endpoints of the one picked, each with its policy, mode, the kinds of token it takes and the certificate the server presents on it. Choosing an endpoint fills the URL, the Certificate URI with the server's application URI, and the Security Mode and Security Policy, ready for **Test Connection** or **Save**. An endpoint whose policy the gateway does not carry is listed, but cannot be chosen. A server advertises the URLs it was configured with, which the gateway may not reach: where reading the endpoints at the advertised URL fails, the dialog offers the typed one in its place, and the URL an endpoint fills takes the host that answered. The gateway reads the endpoints over an unsecured channel, as every UA client does, so a server that offers only secured endpoints still lists them.

The **Server** tab reads the server's own diagnostics, as any OPC UA client's diagnostics view does: its *ServerStatus* - state, start time, build - the counts of its *ServerDiagnosticsSummary*, and the sessions and subscriptions it lists, this gateway's among them. A server may leave the two lists empty, and the tab says so. A session's id shows under its name where the two differ: it is how a subscription names its session. Under them, **Gateway client** is the gateway's own session with the server for your sign-in: when it first connected, how many breaks it came back from and when the last was, the age of the session now up, the items it monitors, and for the connection as a whole the items a lost session is holding for its reconnect, whether a reconnect is waiting to retry, and how many clients the gateway holds for it - one per credential. While a lost session waits to reconnect, the panel says *Reconnecting* and shows the lost session's figures, with no session age and the items it was monitoring counted as parked. *No session* means the gateway holds none for your sign-in; the tab's own server reads open one, so a **Refresh** that reaches the server shows it. **Test Connection** does not, since it opens no lasting session. The tab reads when it is shown and on **Refresh**; the server's reads need a session with it, and fail together where the connection does, while the gateway's own figures still show. Once an admin enforces it, the gateway's figures need *Read* on its `sessions` resource, as the Connections list's **Sessions** and **Clients** columns do.

An OPC server instance's page is under [Applications help](/help/apps#opc-servers).

### Calendars

A hub's page has a **Calendars** tab as well: the shift calendars, which are the application server's and shared with every gateway. A stand-alone gateway's are on its application server's page. See [Shift calendars](/help/calendars).

### Endpoint

The **Endpoint** tab shows the gateway's own OPC UA endpoint and the sessions it holds. A gateway whose settings have no `gateway/server` block serves none, and the tab says so.

- **URL** is what a UA client connects to. Under its Objects folder, a folder per connection holds the historian's groups' members, each at its path on the source, with the group's history.
- **Policies** are the security policies the endpoint offers, each with the modes it takes: *Sign*, *Sign & Encrypt*, or *no security* for policy None.
- **Trusted certificates** are where a client's certificate is trusted from. Trust is a file operation: copy the certificate into one of these directories. One presented as the user token must also be a hub user's key.
- **Rejected certificates** is where the endpoint writes a certificate it refused, named by its thumbprint, to move into a trusted directory. *Not kept* means the gateway writes none.
- **Sessions** are the ones it holds now, oldest first: each one's hub user, token type, channel and start. A channel is the session's policy and mode; hover it for the policy's full URI. A session whose token named no hub user says so, and an anonymous one says *anonymous*.

Once an admin enforces them, the tab needs *Read* on the gateway's `endpoint` resource, and listing the sessions *Read* on its `sessions` resource as well. Refused the sessions, the rest still shows.

## Historian groups and templates

The gateway keeps the history of the nodes in its groups, each a template applied to a root or a list of nodes of its own. They have a page of their own: [Historian groups and templates](/help/gateways/groups).

## Flows

A flow is a graph of nodes the gateway runs. A message from a source, such as a node's data change, passes through processing nodes to a sink, such as a derived variable, a log line or a write. Every message's path is recorded, and a flow can be replayed over the historian's records. They have a page of their own, with a sample to import: [Flows](/help/gateways/flows).

## OEE machines and reasons

A machine is a historian group whose members are given roles, which the gateway turns into stops and OEE figures. A line is a set of machines and of lines whose figures are combined. A reason is what a stop is coded with. They have a page of their own: [OEE](/help/gateways/oee).

## Security

A connection's **Certificate URI** decides how the gateway talks to the server.

Set it to the server's application URI and the gateway opens a **Sign & Encrypt** session under the strongest security policy the two share - Aes256_Sha256_RsaPss, Aes128_Sha256_RsaOaep or Basic256Sha256 - with a certificate it issues for that connection, and sends the user's credential encrypted.

Leave it empty and the gateway connects with **no security** (policy None). The data travels in the clear, and no certificate identifies the gateway to the server.

The user's credential is still encrypted. The gateway encrypts it to the server's certificate wherever the server asks for that, as the bundled OPC server and most others do. So a sign-in works on any server that publishes an unsecured endpoint at the connection's URL. Where it publishes none, the connection shows *Error* and says to set the URI.

The URI is the *Application URI* on the connection's **Connection** tab, or whatever the server's own configuration calls its URI. That tab shows the server's details, with the policy and mode the session negotiated, while the gateway holds a session with it or after a **Test Connection** that reached it; otherwise it says *Not connected* and why. So on a new connection:

1. Enter the slug and URL, leave the Certificate URI empty, and press **Test Connection** - or press **Discover** and choose an endpoint, which fills the URI and the mode and policy at once.
2. Read the *Application URI* on the **Connection** tab - or, from a server with no unsecured endpoint, in the error the tab shows, which names it.
3. Set the Certificate URI to it, test again, and save.

An Open Protocol connection has no Certificate URI, mode or policy of its own: its driver's server is the gateway's, on the gateway's own machine, and the gateway talks to it Sign & Encrypt under its own certificate. What it has instead is **Commands**: select a parameter set or a job, enable or disable the tool, download a VIN - methods under the connection's `Commands` node, called from the **Call** button on the method's row as any method is. A call needs *Execute* on an enforced historian group that holds a variable of the connection, one of its members; a connection no group holds, a group that is unenforced or grants no Execute, and a gateway with no historian refuse every command. The refusal is logged with the user, as every call is with its arguments and the controller's answer.

### Connection settings

The rest of the **Properties** tab pins what the Certificate URI leaves to the gateway. Each is empty by default, which means the gateway's own rule or setting, and **Test Connection** tries them as Save would save them.

- **Security Mode** pins the channel's mode: *None*, *Sign* or *Sign & Encrypt*. Empty is the rule above - Sign & Encrypt with a Certificate URI, None without. *Sign* authenticates the channel and leaves the traffic readable, for a protocol analyser on a network you trust. Sign and Sign & Encrypt need the Certificate URI, and Save refuses them without it. A password or sign-in token on a Sign channel still goes encrypted, to the server's certificate, or not at all: a server that would take it only in the clear is refused, as on an unsecured channel, unless `allowPlaintextPassword` permits it.
- **Security Policy** pins the channel's policy to one the gateway carries - *Basic256Sha256*, *Aes128_Sha256_RsaOaep*, *Aes256_Sha256_RsaPss*, or *None* for an unsecured channel. Empty takes the strongest the two sides share. A secured policy needs the Certificate URI too, and a policy of None contradicts a secured mode; Save says which.
- **Session Timeout** is how long the server keeps the session without a request, in milliseconds. Empty asks the client library's 20 minutes. A server may shorten what is asked.
- **Request Timeout** is how long a request may take before the gateway fails it, in milliseconds, and how long Test Connection waits. Empty is the gateway's `requestTimeout` setting.
- **Ping Interval** is the keep-alive's period, in milliseconds: the gateway reads the server's state this often so the session outlives an idle page. Empty is the gateway's `pingInterval` setting, or half the Session Timeout where that is set alone and shorter, so a session timeout set here cannot lapse by accident. 0 turns the keep-alive off.
- **Idle TTL** is how long the gateway keeps a session nobody has used, in milliseconds. Empty is the gateway's `ttl` setting.
- **Locales** is the session's preferred locales, a comma-separated list such as `en-US,de`: a server that holds names and descriptions in several languages answers in the first it has. Empty sends none.

The four durations take whole milliseconds, up to 2147483647, about 24 days. Only Ping Interval takes 0.

Saving a change to any of these reconnects the connection's open sessions on the new settings, as a change to the URL or the Certificate URI does - except Ping Interval and Idle TTL, which the open sessions take as they are, from their next ping and idle check. The **Connection** tab shows the policy and mode the session was opened with, which is where a pinned mode or policy shows up.

The credential is the user's: the session's sign-in token for the bundled OPC server, or the name and password entered for the connection. A password travels encrypted on a secured session, and on an unsecured one wherever the server's sign-in policy asks for encryption. A server that would take it only in the clear is refused, and the connection's *Error* says so; the gateway's `allowPlaintextPassword` setting permits it, for a server that can do no better on a network you trust.

The historian and the flows do not use your credential. They sign in with the gateway's own certificate, which on a hub is `ssl/certs/OpcHub.pem` under the gateway's data directory. It is not the connection's certificate that **Download PEM** gives, so a third-party server has to trust it too. For a server that takes no certificate sign-in, name a user and password for the connection's slug under `gateway.hist.credentials` in the gateway's settings.

Trust runs both ways, and each side keeps a directory of the certificates it trusts:

- **The gateway trusts the server.** Before a session opens, the gateway checks the server's certificate against its trusted-server directories (`gateway.trustedCertDirs` in its settings). They are the bundled OPC server's own, the PLC emulator's, and `ssl/servers` under the gateway's data directory for every other server. When the gateway rejects a server's certificate, the **Connection** tab shows it - subject, issuer, validity, application URI and thumbprint - with a **Trust This Server** button: an administrator presses it to copy the certificate into `ssl/servers` and reconnect, no file handling needed. (The file way still works: drop the certificate into `ssl/servers` and the next attempt picks it up. Any of `.pem`, `.crt`, `.der` or `.cer`; most servers write `.der`.) This list covers only the servers the gateway will talk to. The certificates that may sign in to the hub are a separate list. A connection in *Error* with "server certificate … rejected" names the server and the setting that lists the directories.
- **The server trusts the gateway.** The **Connection** tab shows the gateway's own certificate for the connection - its subject, application URI and validity - with a **Download PEM** button, so you hand it to a third-party server's trust list without hunting for the file. (It lives at `ssl/certs/<instance>.<connection slug>.pem` under the gateway's data directory: `C:\ProgramData\Jde-Cpp\OpcHub` on Windows, `/var/lib/Jde-Cpp/OpcHub` for the Linux package, or `~/.config/Jde-Cpp/OpcHub` for the per-user install. The bundled server's is `OpcHub.OpcServer.pem`, and that server trusts the directory as shipped.) A third-party server rejects a client it does not know and lists it for an operator to trust in its own configuration tool; until then the connection shows *Error*, saying the server refused the secure channel and naming the certificate file it has to trust.

The certificate names the gateway, not the server: its application URI is `urn:<machine>:Jde-Cpp:<product>` (`urn:PLANT-PC:Jde-Cpp:OpcHub`, say), which is how the gateway introduces itself to every server and how it reads in a server's trust list. The connection's Certificate URI is the *server's*, and only selects its endpoints. A renamed machine re-issues these certificates under the new name, as does the upgrade from a version that labelled them with the server's URI; a third-party server then has the new file to trust.

The repository ships a PLC emulator (`apps/OpcServer/emulator`) that feeds the OPC server with changing values, for trying the pages out without plant equipment. Run with its `Opc.PlcEmulator.Quality` configuration, it also cycles the pumps through an example of each kind of status.