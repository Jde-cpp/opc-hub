# Shift calendars

A plant does not run around the clock. A **calendar** says when it is planned to run. It holds:

- a time zone
- the start of its production day
- its shifts
- the holidays and extra days laid over them

Calendars belong to the application server and are shared. Every gateway that connects to it plans by the same ones.

They are edited under [Applications](/apps), on the **Calendars** tab of the application server's page. On a hub that is the hub's own page.

## Properties

Press **Add** on the Calendars tab, name the calendar, and set:

- **Time zone** - the plant's wall clock. A new calendar starts on the server's own zone.
- **Day start** - when the production day begins.

Saving a new calendar makes its first pattern, ready for its shifts.

Shift times are wall-clock times in the zone, so a shift that starts at 06:00 starts at 06:00 on both sides of a clock change. The shift that spans the change is an hour short or long, as the crew's night was.

### The production day

With a day start of 06:00, Monday's production day runs from 06:00 Monday to 06:00 Tuesday.

A shift belongs to the day it starts on. A night shift that starts at 22:00 Monday is Monday's, though most of it falls on Tuesday.

Every date on these pages is a production day, and so is a day in a report.

Changing the zone or the day start keeps each pattern's date and each exception at the local time it was entered as. Shifts are held from the day's start, so moving the day start moves every shift with it.

## Pattern

A **pattern** is the calendar's shifts from a date. It is in effect from that date until the next pattern's. The first pattern has no date: it is in effect from the beginning.

The **Pattern** tab lists the patterns and shows one of them on the grid.

Each row gives the pattern's first day, its cycle and its status:

- **In effect** - the pattern that applies now.
- **Upcoming** - from a date still to come.
- **Replaced** - a later pattern has taken over.
- **Deleted** - shown with **Show deleted** on.

**Pattern on** picks it by date: the pattern in effect on that production day. It starts on today. **Today** goes back to it.

Picking a pattern from the list shows that one instead, until another date is picked.

### The grid

The grid has a column for each day of the pattern's cycle and the hours down the side, from the day start.

A shift is a bar on each day it runs. Its breaks show as hatched bands across the bar.

A shift that runs past the end of the production day continues at the top of the next day's column.

To add a shift, drag down an empty part of a day. The form opens on the hours dragged, to the quarter hour, on that day. **Add shift** opens the same form without a drag, and is the way in from a keyboard or a touch screen.

To change a shift, pick one of its bars.

A shift saved with no day, through the server's API rather than its form, has no bar. It is listed under the grid and opens from there. The form saves only once a day is picked.

### Shifts

The shift's form:

- **Name** - *Day*, *Night*. A name is used once in a pattern.
- **Days** - the days of the cycle the shift runs.
- **Start** and **End** - on the calendar's wall clock. An end at or before the start is the next day's, so the same time twice is 24 hours.
- **Breaks** - each a start and a length in minutes, inside the shift.

A pattern's shifts may not overlap, since the shift at any instant must have one answer. That includes a shift that runs past the day's end into the next day's first shift. The server refuses an overlap and the form says which two shifts meet.

Each save is applied at once, on every gateway.

**Remove**, on the form of an existing shift, takes the shift out for good after a confirmation. A shift has no restore.

### The cycle

A pattern's shifts repeat over its **cycle**.

The default cycle is the week, Monday to Sunday. The grid's columns are the seven weekdays.

A rotation is a cycle of another length, from 1 to 31 days, anchored on a date that was its first day. A 2-2-3 pattern is 14 days and four-on-four-off is 8.

A rotation's columns are **Day 1** to **Day n**. Under each is the weekday and date it falls on, in the cycle that holds the date picked in **Pattern on**.

A rotation counts in dates, not in hours, so a clock change does not shift it.

**Cycle…** sets the selected pattern's cycle: weekly, or a rotation with its length and the date of its day 1.

A shift keeps its days by number. Turning a week into a rotation whose day 1 is a Monday leaves each shift on the days it was on.

A cycle cannot be made shorter than a day some shift runs on.

### Pattern changes

A change of hours from a date is a **new pattern** from that date. Last month's figures are then still computed under last month's shifts.

A correction is an **edit** of the pattern in effect. It changes past reports as well, at their next read.

**Change from…** makes the new pattern. It asks for the day the change takes effect and copies the pattern showing, with its shifts, to a new pattern from that day.

The copy then shows on the grid for its shifts to be edited. The pattern it was copied from is not changed.

The server refuses a day that already has a pattern, and a copy whose first day would overlap a shift still running from the day before. Nothing is copied then, and the form says why.

### Deleting a pattern

The delete button deletes a pattern, and the pattern before it applies again from its date. A calendar's only pattern cannot be deleted.

**Show deleted** lists the deleted patterns too, each with **Restore** and **Purge**.

A deleted pattern keeps its date until it is purged. A new pattern on that date is refused until the old one is purged or restored.

## Exceptions

An **exception** is a dated range that changes planned time:

- **Closed** - a holiday or a shutdown. Nothing is planned in the range, and a shift it cuts into is shortened.
- **Open** - an extra day, an extra Saturday. The range is planned time with no shift, under the exception's name.

Where a closed and an open exception meet, closed wins.

The **Exceptions** tab lists them, with each one's **From**, **To** and **Planned time**, *Open* or *Closed*. Its times are on the calendar's wall clock.

**Add exception** and the edit button open its form. The **Whole days** box picks how the range is entered:

- Checked - a **First day** and a **Last day**. Each is a production day, from its day start to the next day's.
- Cleared - a **Start** and an **End** to the minute, for a half day.

Both are the calendar's wall clock, whatever zone your browser is in. The line under the fields shows the range as it will be saved.

The delete button deletes an exception. **Show deleted** lists the deleted ones, each with **Restore** and **Purge**.

## Preview

The **Preview** tab draws a week as the server resolves it: the pattern in effect on each day, with the exceptions applied.

**Week of** picks the week, Monday to Sunday, from any date in it. The arrows step a week at a time and **This week** comes back.

- A shift shows as a bar, as on the grid, shortened or split where a closed exception cuts into it.
- A closed exception's range is hatched, under its name.
- An open exception's time is a bar with a dashed outline, under the exception's name.

Use it to check a holiday week, or the week of a clock change, before a report depends on it.

Bars are placed by the wall clock. On the night the clocks change, a shift is as tall as on any other night, and the bar says how long it really ran: `7 h, clock change`.

The preview reads the week again each time the tab is opened. **Refresh** reads it again in place, with the exceptions.

## Deleting a calendar

**Delete** and **Purge** ask first, because calendars are shared. The application server cannot see which machines plan by a calendar.

A deleted calendar leaves every gateway. A machine on it is planned around the clock until it is pointed at another calendar.

A deleted calendar is restored from the Calendars tab's *Deleted* view. **Purge** removes it for good, with its patterns, shifts and exceptions.

## Access

The four tables are resources of the application server on the [Resources](/access/resources) page:

- `calendars`
- `calendarPatterns`
- `calendarShifts`
- `calendarExceptions`

Unenforced, anyone may read and edit them. Once one is enforced, reading it needs **Read** and editing it **Create**, **Update**, **Delete** or **Purge**.

Adding a calendar makes its first pattern, so it needs **Create** on `calendarPatterns` too. **Change from…** copies a pattern with its shifts, so it needs **Create** on `calendarPatterns` and `calendarShifts`.

Changing the day start rewrites the calendar's dated patterns, so it needs **Update** on `calendarPatterns` too. Changing the zone rewrites its exceptions as well, and needs **Update** on `calendarExceptions` besides.

Purging a calendar or a pattern purges its children, and needs **Purge** on their tables.

A stand-alone gateway reads the calendars as its own user. A site that enforces the tables grants that user **Read**, or the gateway holds no calendar. A hub needs no grant.