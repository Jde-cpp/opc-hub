# The chat service's reads of the plant (docs/chat/spec.md *What it knows*, plan.md Phase 1, *The hub's client* and *The four
# reads*):  the hub's /graphql on loopback as a guest, and the four tools' answers made from it.  The service builds every
# query;  the model names a slug and a range, and each is checked here before it is used.  Nothing writes.
import datetime, http.client, json, threading, time, urllib.error, urllib.request, zoneinfo

UTC = datetime.timezone.utc
FIGURES = 'planned run unplanned plannedStop small excluded unknown good reject availability performance quality oee partial'
LIST = 'oeeMachines{ id slug name countUnit deleted } oeeLines{ id slug name calendarId deleted } oeeLineMembers{ oeeLineId oeeMachineId memberLineId sort } calendars{ id timeZone deleted }'
#a named range:  the hub's `by` whose bucket it is, and the days asked for to find that bucket
RANGES = { 'shift': ('shift', 1), 'today': ('day', 3), 'yesterday': ('day', 3), 'week': ('week', 8) }
BUCKETS, STOPS, KEPT, LISTED = 100, 50, 5, 60
REACH, SPAN = datetime.timedelta( days=90 ), datetime.timedelta( days=31 ) #the historian's days, and the most two instants are apart
IDLE = datetime.timedelta( hours=8 ) #how far back the states are read when no shift is running

#Why a read was not made, or what the hub said of it:  one sentence, which goes back to the model as the tool's error.
class Refused( Exception ): pass

def instant( text ): return datetime.datetime.fromisoformat( text ) #the hub's times are UTC, to the hundred nanoseconds or to the second
def iso( t ): return t.astimezone( UTC ).strftime( '%Y-%m-%dT%H:%M:%SZ' )
def minutes( ms ): return round( ms/60000, 1 )
def ratio( x ): return None if x is None else round( x, 3 )
def count( x ): #a count straddling a bucket's edge is shared out, so a fraction:  to a tenth, as the pages show it
	x = round( x, 1 ) if isinstance( x, float ) else x
	return int( x ) if isinstance( x, float ) and x.is_integer() else x
def compact( value ): return json.dumps( value, sort_keys=True, separators=(',', ':'), ensure_ascii=False )
#A bucket's figures as a visitor asks about them:  a factor that was not measured is null.  A line's counts are its machines'
#summed, each in units of its own, so a line has none here, as its page shows none.
def figures( b, counts=True ):
	y = { 'oee': ratio(b['oee']), 'availability': ratio(b['availability']), 'performance': ratio(b['performance']), 'quality': ratio(b['quality']),
		**({'good': count(b['good']), 'reject': count(b['reject'])} if counts else {}), 'plannedMinutes': minutes(b['planned']), 'runMinutes': minutes(b['run']),
		'unplannedStopMinutes': minutes(b['unplanned']), 'plannedStopMinutes': minutes(b['plannedStop']), 'smallStopMinutes': minutes(b['small']) }
	for key in ( 'excluded', 'unknown' ): #time taken out of the planned time, said where there is any
		if b.get( key ):
			y[key+'Minutes'] = minutes( b[key] )
	if b.get( 'partial' ):
		y['partial'] = True
	return y
def unit( row ): return { 'countUnit': row['countUnit'] } if row.get( 'countUnit' ) else {} #what a machine counts:  bottles, cases
def cause( reason ): return { 'reason': reason['name'], 'category': reason['category'] } if reason else {}

class Hub:
	#timeout: a query's, short against the answer's 120 s, which a `plant` read of several queries spends from
	def __init__( self, url, timeout=10 ):
		self.url, self.timeout = url.rstrip( '/' ), timeout
		self.session, self.lock = None, threading.Lock()
	#a session the hub mints for a call that names none:  the guest's
	def guest( self ):
		with urllib.request.urlopen( self.url+'/serverSettings', timeout=self.timeout ) as response:
			response.read()
			session = response.headers.get( 'Authorization' )
		if not session:
			raise Refused( 'The hub gave no session.' )
		return session
	#the answer's data, every query in it answered.  A session the hub has ended is asked for again, once.
	def ql( self, query ):
		for last in ( False, True ):
			session = None
			try:
				with self.lock:
					session = self.session = self.session or self.guest()
				request = urllib.request.Request( self.url+'/graphql', data=json.dumps({'query': query}).encode(), headers={'Content-Type': 'application/json', 'Authorization': session} )
				with urllib.request.urlopen( request, timeout=self.timeout ) as response:
					answer = json.loads( response.read() )
			except urllib.error.HTTPError as e:
				with e:
					said = e.read().decode( errors='replace' ).strip().splitlines()
				if e.code==401 and not last:
					with self.lock:
						if self.session==session:
							self.session = None
					continue
				raise Refused( f"The hub refused the read ({e.code}):  {said[0][:300] if said else e.reason}" )
			except (OSError, ValueError, http.client.HTTPException) as e: #not listening, a timeout, an answer cut short, or no json
				raise Refused( f'The hub could not be read:  {e}.' )
			data = answer.get( 'data' ) if isinstance( answer, dict ) else None
			if not isinstance( data, dict ) or answer.get( 'errors' ) or any( v is None for v in data.values() ):
				raise Refused( 'The hub answered the read with an error.' )
			return data

class Plant:
	#slug: the plant's own line.  pages: the route its gateway's pages are under, such as /apps/gateways/OpcHub.
	def __init__( self, hub, slug, pages, now=None, clock=time.monotonic ):
		self.hub, self.slug, self.pages = hub, slug, pages.rstrip( '/' )
		self.time = now or ( lambda: datetime.datetime.now(UTC) )
		self.clock = clock
		self.listing, self.listed, self.listLock = None, 0, threading.Lock()
		self.kept, self.keptLocks, self.keptLock = {}, {}, threading.Lock()

	#--- the plant's list ------------------------------------------------------------------------------------------------
	#The machines and the lines by slug, read again once a minute:  { plant, zone, targets, under, machines }.
	def list( self ):
		with self.listLock:
			if self.listing is None or self.clock()-self.listed>=LISTED:
				self.listing, self.listed = self.readList(), self.clock()
			return self.listing
	def readList( self ):
		data = self.hub.ql( LIST )
		lines = { l['id']: l for l in data['oeeLines'] if not l['deleted'] }
		machines = { m['id']: m for m in data['oeeMachines'] if not m['deleted'] }
		plant = next( (l for l in lines.values() if l['slug']==self.slug), None )
		if plant is None:
			raise Refused( f"The hub has no line '{self.slug}', which the service's settings name as the plant." )
		zone = UTC
		for calendar in data['calendars']:
			if calendar['id']==plant['calendarId'] and not calendar['deleted']:
				try: zone = zoneinfo.ZoneInfo( calendar['timeZone'] )
				except (zoneinfo.ZoneInfoNotFoundError, ValueError, TypeError): pass
		members = {}
		for member in sorted( data['oeeLineMembers'], key=lambda m: m['sort'] or 0 ):
			members.setdefault( member['oeeLineId'], [] ).append( member )
		#the lines under the plant's, and the plant's machines with the line each stands in, in member order
		under, placed, seen, walk = [], [], { plant['id'] }, [ plant ]
		while walk:
			line = walk.pop( 0 )
			for member in members.get( line['id'], [] ):
				if ( machine := machines.get(member['oeeMachineId']) ) and not any( machine is m for m, _ in placed ):
					placed.append( (machine, line) )
				elif ( inner := lines.get(member['memberLineId']) ) and inner['id'] not in seen:
					seen.add( inner['id'] )
					under.append( inner )
					walk.append( inner )
		#a machine and a line of one slug:  the machine's it is
		targets = { **{ l['slug'].lower(): ('line', l) for l in lines.values() }, **{ m['slug'].lower(): ('machine', m) for m in machines.values() } }
		return { 'plant': plant, 'zone': zone, 'targets': targets, 'under': under, 'machines': placed }
	#A slug as the model gave it:  its kind, `machine` or `line`, and its row.  One not on the list is refused with the list.
	def target( self, slug ):
		targets = self.list()['targets']
		found = targets.get( slug.strip().lower() ) if isinstance( slug, str ) else None
		if found is None:
			names = lambda kind: ', '.join( sorted(s for s, (k, _) in targets.items() if k==kind) ) or 'none'
			raise Refused( f"'{slug}' is no machine or line of this plant.  The machines are {names('machine')};  the lines are {names('line')}." )
		return found
	def route( self, kind, slug ):
		if kind=='machine':
			return f'{self.pages}/machines/{slug}/oee'
		return f"{self.pages}/lines/{slug}/{'floor' if slug==self.slug else 'oee'}"
	#What the panel shows while a tool reads, such as "Reading the Filler's stops", from the list as it is held.
	def line( self, tool, given ):
		if tool=='plant':
			return 'Reading the plant'
		slug = given.get( 'target' ) if isinstance( given, dict ) else None
		kind, row = ( self.listing or {'targets': {}} )['targets'].get( slug.strip().lower() if isinstance(slug, str) else None, (None, None) )
		return f"Reading the {row['name']}'s {tool}" if kind=='machine' else f"Reading {row['name']}'s {tool}" if kind else f'Reading {tool}'

	#--- ranges ----------------------------------------------------------------------------------------------------------
	#A read kept for five seconds, so visitors asking together share it.  Each key has a lock of its own, so a slow read holds
	#only those waiting for the same answer.
	def keep( self, key, read ):
		with self.keptLock:
			lock = self.keptLocks.setdefault( key, threading.Lock() )
		with lock:
			kept = self.kept.get( key )
			if kept is None or self.clock()-kept[0]>=KEPT:
				kept = self.kept[key] = ( self.clock(), read() )
			return kept[1]
	@staticmethod
	def current( buckets, now ): #the shift's bucket that holds now, if a shift is running
		last = buckets[-1] if buckets else None
		return last if last and last['shift'] and instant( last['end'] )>=now-datetime.timedelta( seconds=5 ) else None
	#A named range, which the hub's own buckets resolve, on the plant's calendar.
	def named( self, name, plant, now ):
		by, days = RANGES[name]
		buckets = self.hub.ql( f'oee( line:{plant["id"]}, start:"{iso(now-datetime.timedelta(days=days))}", end:"{iso(now)}", by:"{by}" ){{ start end shift }}' )['oee']
		if name=='shift':
			bucket = self.current( buckets, now )
			if bucket is None:
				raise Refused( 'No shift is running now.' )
		elif len( buckets )<( 2 if name=='yesterday' else 1 ):
			raise Refused( f"The hub answered no bucket for '{name}'." )
		else:
			bucket = buckets[-2 if name=='yesterday' else -1]
		return instant( bucket['start'] ), instant( bucket['end'] )
	#The range a tool was given, as two instants:  a name, or a start and an end.
	def span( self, name, start, end, listing ):
		now, zone = self.time(), listing['zone']
		local = lambda t: t.astimezone( zone ).isoformat( timespec='seconds' )
		if start or end:
			if not ( start and end ):
				raise Refused( 'Give both start and end, or neither and a named range.' )
			def given( text ):
				try: t = datetime.datetime.fromisoformat( text.strip() )
				except (ValueError, AttributeError): raise Refused( f"'{text}' is no ISO 8601 time, such as {local(now)}." )
				return ( t.replace(tzinfo=zone) if t.tzinfo is None else t ).astimezone( UTC )
			first, last = given( start ), given( end )
			if first>=last:
				raise Refused( 'start must be before end.' )
			if last-first>SPAN:
				raise Refused( 'A range is 31 days at most:  ask for part of it.' )
			if first>=now:
				raise Refused( f"The range is in the future:  the plant's time is {local(now)}." )
			if first<now-REACH:
				raise Refused( f'The history goes back 90 days, to {local(now-REACH)}.' )
			return first, min( last, now )
		if name not in RANGES:
			raise Refused( f"'{name}' is no range:  one of {', '.join(RANGES)}, or a start and an end." )
		return self.keep( ('range', name), lambda: self.named(name, listing['plant'], now) )

	#--- the four reads --------------------------------------------------------------------------------------------------
	#The plant now.
	def plant( self ): return self.keep( 'plant', self.readPlant )
	def readPlant( self ):
		listing, now = self.list(), self.time()
		plant, zone = listing['plant'], listing['zone']
		local = lambda t: t.astimezone( zone ).isoformat( timespec='seconds' )
		fields = f'start end shift {FIGURES} members{{ line{{ id }} machine{{ id }} {FIGURES} }}'
		#a plant with no calendar has no shifts, which the hub refuses to cut by:  its states are read all the same
		shift = plant['calendarId'] and self.current( self.hub.ql(f'oee( line:{plant["id"]}, start:"{iso(now-datetime.timedelta(days=1))}", end:"{iso(now)}", by:"shift", members:true ){{ {fields} }}')['oee'], now )
		start = instant( shift['start'] ) if shift else now-IDLE
		#the figures so far, by line and by machine:  each line's bucket has one for each of its direct members
		byLine, byMachine = {}, {}
		def members( bucket ):
			for member in bucket['members'] or []:
				if member['machine']: byMachine[member['machine']['id']] = figures( member )
				elif member['line']: byLine[member['line']['id']] = figures( member, False )
		if shift:
			members( shift )
			for line in listing['under']:
				if bucket := self.current( self.hub.ql(f'oee( line:{line["id"]}, start:"{iso(start)}", end:"{iso(now)}", by:"shift", members:true ){{ {fields} }}')['oee'], now ):
					members( bucket )
		drawn = self.hub.ql( f'oeeTimeline( line:{plant["id"]}, start:"{iso(start)}", end:"{iso(now)}" ){{ machine{{ id }} planned{{ name start end breaks }} segments{{ start end state small reason{{ name category }} }} }}' )['oeeTimeline']
		drawn = { d['machine']['id']: d for d in drawn }
		scheduled = None #the running shift's own end, from the calendar
		at = now.replace( microsecond=0 ) #the second the reads ended at:  a plant with no calendar is planned to it, and no further
		machines = []
		for machine, line in listing['machines']:
			timeline = drawn.get( machine['id'] ) or { 'planned': [], 'segments': [] }
			y = { 'slug': machine['slug'], 'name': machine['name'], 'line': line['slug'], 'route': self.route('machine', machine['slug']), **unit(machine), 'state': 'unknown', 'schedule': 'not planned' }
			for occurrence in timeline['planned']:
				if instant( occurrence['start'] )<=at<=instant( occurrence['end'] ):
					y['schedule'] = 'break' if any( instant(b['start'])<=at<instant(b['end']) for b in occurrence['breaks'] ) else 'production'
					if shift and occurrence['name']==shift['shift']:
						scheduled = occurrence['end']
			if timeline['segments']:
				segment = timeline['segments'][-1]
				began, before = instant( segment['start'] ), instant( segment['start'] )<=start+datetime.timedelta( seconds=1 )
				y['state'] = segment['state']
				y['since'] = ( 'before the shift began' if shift else 'more than 8 hours ago' ) if before else local( began )
				if segment['state']=='stopped':
					y['stop'] = { **cause(segment['reason']), **({} if before else {'minutes': minutes((instant(segment['end'])-began).total_seconds()*1000)}), **({'small': True} if segment['small'] else {}) }
			machines.append( {**y, **byMachine.get(machine['id'], {})} )
		y = { 'time': local( now ), 'zone': str( zone ), 'shift': None, 'machines': machines,
			'plant': { 'slug': plant['slug'], 'name': plant['name'], 'route': self.route('line', plant['slug']), **(figures(shift, False) if shift else {}) },
			'lines': [ {'slug': l['slug'], 'name': l['name'], 'route': self.route('line', l['slug']), **byLine.get(l['id'], {})} for l in listing['under'] ] }
		if shift:
			y['shift'] = { 'name': shift['shift'], 'start': local(start), **({'end': local(instant(scheduled))} if scheduled else {}) }
		return compact( y )

	def head( self, kind, row, first, last, listing ):
		local = lambda t: t.astimezone( listing['zone'] ).isoformat( timespec='seconds' )
		return local, { 'name': row['name'], 'kind': kind, 'route': self.route(kind, row['slug']), **unit(row), 'start': local(first), 'end': local(last) }
	#Availability, performance, quality and OEE over a range, whole or by shift or day.
	def figures( self, target, range='shift', start='', end='', by='whole' ):
		kind, row = self.target( target )
		if by not in ( 'whole', 'shift', 'day' ):
			raise Refused( f"'{by}' is no bucket:  one of whole, shift or day." )
		listing = self.list()
		first, last = self.span( range, start, end, listing )
		local, y = self.head( kind, row, first, last, listing )
		buckets = self.hub.ql( f'oee( {kind}:{row["id"]}, start:"{iso(first)}", end:"{iso(last)}"' + ('' if by=='whole' else f', by:"{by}"') + f' ){{ start end shift {FIGURES} }}' )['oee']
		y['buckets'] = [ {'start': local(instant(b['start'])), 'end': local(instant(b['end'])), **({'shift': b['shift']} if b['shift'] else {}), **figures(b, kind=='machine')} for b in buckets[-BUCKETS:] ]
		if len( buckets )>BUCKETS:
			y['cut'] = f'the newest {BUCKETS} of {len(buckets)} buckets'
		return compact( y )
	#The stops in a range, the newest fifty, and whether there are more.
	def stops( self, target, range='shift', start='', end='' ):
		kind, row = self.target( target )
		listing = self.list()
		first, last = self.span( range, start, end, listing )
		local, y = self.head( kind, row, first, last, listing )
		page = self.hub.ql( f'oeeStops( {kind}:{row["id"]}, start:"{iso(first)}", end:"{iso(last)}", limit:{STOPS} ){{ continuation stops{{ start end ms small open uncoded reason{{ name category }} machine{{ name }} }} }}' )['oeeStops']
		y['stops'] = [ {'machine': s['machine']['name'], 'start': local(instant(s['start'])), **({'end': local(instant(s['end']))} if s['end'] else {}), 'minutes': minutes(s['ms']),
			**cause(s['reason']), **{flag: True for flag in ('open', 'small', 'uncoded') if s[flag]}} for s in page['stops'] ]
		y['more'] = bool( page['continuation'] )
		return compact( y )
	#The time lost in a range, by reason, longest first.
	def losses( self, target, range='shift', start='', end='' ):
		kind, row = self.target( target )
		listing = self.list()
		first, last = self.span( range, start, end, listing )
		_, y = self.head( kind, row, first, last, listing )
		rows = self.hub.ql( f'oeeLosses( {kind}:{row["id"]}, start:"{iso(first)}", end:"{iso(last)}" ){{ kind ms stops reason{{ name category }} }}' )['oeeLosses']
		y['losses'] = [ {'kind': l['kind'], **cause(l['reason']), 'minutes': minutes(l['ms']), 'stops': l['stops']} for l in rows ]
		return compact( y )