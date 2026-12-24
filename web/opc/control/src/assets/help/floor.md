# Floor map

A line's floor is a live drawing of the hall its machines stand in.

Each machine is an outline coloured by its state. Inside it are its OEE, availability, performance, quality and state. Each line is a dashed outline with its figures and how many of its machines are running.

The page is `lines/<line>/floor` under the gateway's page. For a line that has a floor, **Floor** opens it from:

- the line's [OEE page](/help/gateways/oee#the-line-s-oee-page)
- the line's dashboard tile

A line with no floor offers **New floor** on its OEE page, to a user who may make one. It makes a hall 40 by 20 metres and opens it in the [editor](#editing).

The header's **OEE** opens the line's OEE page, **Dashboard** the gateway's dashboard, and **Line** the line's properties and members.

A floor and its shapes are rows of the gateway's `oeeFloors` and `oeeFloorShapes` tables, in metres from the floor's top-left.

A machine's shape is drawn while the floor's line reaches the machine and it stands. A deleted machine's, or one the line no longer holds, is left out until it is restored or held again.

A line the floor's line reaches that has no shape of its own is drawn as the box around its machines' shapes, half a grid out.

## The map

Drag to pan, and wheel or pinch to zoom. The **+** and **-** buttons zoom in and out, and **Fit** shows the whole floor again. The outline of a shape keeps its width at any zoom; a shape too small on the screen to hold its figures and its state keeps its name and its OEE.

Hovering, focusing or tapping a shape fills the side panel beside the map. A machine's panel shows:

- the shift's figures, with the loss split
- the stop in progress, with its reason and start
- the time of the last count
- links to the machine's OEE page, its group's page and its PLC's node in the browser, whose **History** tab draws the group's trend

A line's panel shows its figures and links to its OEE page.

Shapes take focus in drawing order. Each is named by its machine, its state and its OEE.

A tap, a click, Enter or Space pins the shape: the panel keeps it until it is pinned again, another is pinned, Escape is pressed or the panel's close button is pressed.

When the page's content is less than 600 pixels wide, the map gives way to a list: the dashboard's tiles for the same machines and lines, in the floor's order.

## The colours and the dashes

The outline is the state, in the colours the OEE charts use, so the floor and the Gantt chart agree. The state is also in the text and the dash, never in the colour alone.

| Outline | State |
| --- | --- |
| Green, solid | Running, and since when |
| Red, blue or violet, solid | Stopped, in the reason's category:  Unplanned, Planned or Excluded, and since when |
| Amber, solid | Stopped and uncoded, since when |
| Pink, solid | A short stop, under the machine's small-stop threshold.  It turns to the reason's colour once the stop passes it |
| Grey, dashed | No data:  the feed is down, or no engine runs the machine |
| Neutral, solid | Not planned:  outside the machine's shifts, or in a break |
| Neutral, solid | Connecting, or Disconnected where the socket dropped first:  no status has come yet |
| Neutral, dotted | No access:  the gateway refused the subscription, as it does where Read on the machine's group is withheld |
| Neutral, dotted | Ended:  the gateway ended the subscription for another reason, given in the panel |

A line's outline is always dashed. It is green when every machine it reaches is running, red when every one is stopped, and amber for any other mix. It is neutral outside planned time, and grey when no machine's state is known. Its text, drawn over its machines, says how many are running.

The header's legend shows each of these outlines but Connecting and Ended, and a line's green, amber and red.

## The figures

The figures are the shift's so far, by the machine's calendar, or the UTC day's for a machine with none.

**OEE** is availability times performance times quality. The panel's loss split says where the planned time went.

The header carries:

- the floor's line's shift and the time left in it
- the plant's clock in the line's calendar's zone, so a visitor elsewhere reads the shift right, or UTC for a line with no calendar
- the line's own state and figures

Everything is pushed over the gateway's socket as it changes; the "since" times tick in the browser. Nothing is read on a timer. Should the socket drop, the map says so and shows the last the gateway said until each machine's next status.

## Editing

**Edit** puts the editor in the map's place, for a user with Update on the floor's shapes. Everything is in metres and lands on the grid, the editor's snap; nothing is written until **Save**, and **Cancel** drops the lot.

- **The floor:** its width, its height and its grid. It shrinks no further than its shapes: move them in first.
- **Not placed** lists the machines and lines the floor's line reaches that have no shape yet, and **Fixtures** the zone, the wall, the aisle and the label. Drag one onto the floor, or press it to stand it at the middle of the view: a rectangle, a run or a point of a default size.
- **A shape** is selected by a press and moved by a drag. The handles of its box resize it, the side opposite the handle staying where it is; the toolbar turns it a quarter, deletes it and takes its text, a fixture's own or the name that overrides a machine's or a line's on the map.
- **Its points:** a shape that is no rectangle, a wall or an aisle shows its points in place of its box, and the toolbar's switch shows them for a rectangle too. Drag a point to move it, drag a side's hollow middle to add one there, and press Delete on a point to take it out.
- **From the keyboard** a shape that has the focus is selected by Enter or Space and let go by Escape. It moves a grid at a time by the arrows and takes its right and bottom sides with Shift, turns by R and is deleted by Delete. A handle moves by the arrows, and Enter or Space on a side's hollow middle adds a point there. A shape just placed has the focus.

A shape drawn dotted names a machine or a line the floor's line no longer reaches: the map leaves it out, and it can still be moved and deleted.

**Save** writes what changed, and only that, as one request. Where another user saved the floor meanwhile, the gateway refuses yours and the editor reads the floor again. **Save** then writes what is left, and a row the other user changed is overwritten only where you changed it too.

Save is greyed, with the reason beside it, while the gateway would refuse the floor:

- a width, height or grid not above zero
- a point outside the floor
- a shape with no area, or a wall or an aisle with no length
- a text over 256 characters
- a machine or a line placed twice

It is greyed too while the change needs a right your roles lack. Placing a shape needs Create on the shapes, deleting one Purge, and the floor's size or grid Update on the floors.

Nothing can be changed while a save is on its way.

A save is written whole or not at all. Should the gateway refuse it, the editor says what it said, and nothing of the save is written. It reads the floor again and keeps what another user changed of what you left alone.

Should a save get no answer, the editor reads the floor again to see whether it landed. Where it did, the editor closes as saved; where it did not, Save writes it again. Should the floor not read, Save waits for **Read again**.

**Export** saves the floor as a json file, machines and lines by their slugs, and **Import** reads such a file onto an empty floor:

```json
{ "width": 40, "height": 20, "grid": 0.5, "shapes": [
	{ "kind": "Machine", "machine": "filler", "points": [[3,3],[9,3],[9,7],[3,7]] },
	{ "kind": "Zone", "label": "Conveyor", "points": [[9,4.5],[13,4.5],[13,5.5],[9,5.5]] },
	{ "kind": "Label", "label": "Dock", "points": [[38,15]] }
]}
```

## Access

Editing needs the rights [above](#editing).

A visitor sees what its role reads. The page needs Read on the gateway's lines, machines and floors (`oeeLines`, `oeeMachines` and `oeeFloors`). A machine's figures need Read on its historian group, and a line's on every group it reaches.

A machine the role may not read is drawn **No access**. A line it may not read is too, and its machines the role may read keep their figures.