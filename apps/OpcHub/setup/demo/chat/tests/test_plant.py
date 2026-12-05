import datetime, http.client, json, threading, unittest, unittest.mock
from plant import LIST, Hub, Plant, Refused
from tests.stubs import Canned, HubStub

class PlantTests( unittest.TestCase ):
	def make( self, answer=None ):
		self.canned = Canned()
		self.hub = HubStub( answer or self.canned.answer )
		self.addCleanup( self.hub.close )
		self.clock = [ 0 ]
		return Plant( Hub(self.hub.url), 'plant', '/apps/gateways/OpcHub', self.canned.time, lambda: self.clock[0] )

	def test_the_plant_from_canned_answers( self ):
		plant = self.make()
		y = json.loads( plant.plant() )
		self.assertEqual( y['time'], '2026-12-05T10:10:00-05:00' )
		self.assertEqual( y['zone'], 'America/New_York' )
		self.assertEqual( y['shift'], {'name': 'Day', 'start': '2026-12-05T06:00:00-05:00', 'end': '2026-12-05T14:00:00-05:00'} )
		self.assertEqual( y['plant'] | {'slug': 'plant', 'name': 'Plant', 'route': '/apps/gateways/OpcHub/lines/plant/floor', 'oee': 0.5, 'plannedMinutes': 250.0, 'partial': True}, y['plant'] )
		self.assertFalse( any('good' in row or 'reject' in row for row in (y['plant'], *y['lines'])) ) #a line's counts are in its machines' own units
		self.assertTrue( all(m['good']==950 and m['reject']==50 for m in y['machines']) )
		self.assertEqual( [ (l['slug'], l['route'], l['oee']) for l in y['lines'] ], [('bottling', '/apps/gateways/OpcHub/lines/bottling/oee', 0.6), ('packing', '/apps/gateways/OpcHub/lines/packing/oee', 0.7)] )
		machines = { m['slug']: m for m in y['machines'] }
		self.assertEqual( list(machines), ['filler', 'capper', 'labeler', 'case-packer', 'palletizer'] )
		self.assertEqual( [m.get('countUnit') for m in machines.values()], ['bottles', 'bottles', 'bottles', 'cases', None] )
		#running since before the shift
		filler = machines['filler']
		self.assertEqual( (filler['state'], filler['since'], filler['schedule'], filler['line'], filler['oee']), ('running', 'before the shift began', 'production', 'bottling', 0.5) )
		self.assertEqual( filler['route'], '/apps/gateways/OpcHub/machines/filler/oee' )
		self.assertNotIn( 'stop', filler )
		#in a coded stop
		labeler = machines['labeler']
		self.assertEqual( (labeler['state'], labeler['since'], labeler['schedule']), ('stopped', '2026-12-05T09:58:30-05:00', 'production') )
		self.assertEqual( labeler['stop'], {'reason': 'Jam', 'category': 'Unplanned', 'minutes': 11.5} )
		#in a break
		capper = machines['capper']
		self.assertEqual( (capper['state'], capper['since'], capper['schedule'], capper['stop']), ('stopped', '2026-12-05T10:00:00-05:00', 'break', {'minutes': 10.0}) )
		self.assertEqual( (machines['case-packer']['state'], machines['case-packer']['since'], machines['case-packer']['oee']), ('running', '2026-12-05T09:02:00-05:00', 0.8) )
		self.assertEqual( (machines['palletizer']['state'], machines['palletizer']['schedule']), ('unknown', 'not planned') )
		#compact, its keys sorted
		self.assertEqual( plant.plant(), json.dumps(y, sort_keys=True, separators=(',', ':')) )
		#the list, the plant's shifts with its lines', each line's machines, and the timeline from the shift's start
		queries = self.hub.queries
		self.assertEqual( [ q.split('{')[0].strip() for q in queries ], [ 'oeeMachines',
			'oee( line:1, start:"2026-12-04T15:10:00Z", end:"2026-12-05T15:10:00Z", by:"shift", members:true )',
			'oee( line:2, start:"2026-12-05T11:00:00Z", end:"2026-12-05T15:10:00Z", by:"shift", members:true )',
			'oee( line:3, start:"2026-12-05T11:00:00Z", end:"2026-12-05T15:10:00Z", by:"shift", members:true )',
			'oeeTimeline( line:1, start:"2026-12-05T11:00:00Z", end:"2026-12-05T15:10:00Z" )' ] )

	def test_visitors_asking_together_share_a_read( self ):
		plant = self.make()
		first = plant.plant()
		self.clock[0] = 4.9
		self.assertIs( plant.plant(), first )
		asked = len( self.hub.queries )
		self.clock[0] = 5
		plant.plant()
		self.assertEqual( len(self.hub.queries), asked+4 ) #the list is good for a minute
		self.clock[0] = 60
		plant.plant()
		self.assertEqual( len(self.hub.queries), asked+4+5 )

	def test_a_slow_read_holds_only_its_own_key( self ):
		plant = self.make()
		reading, release = threading.Event(), threading.Event()
		def slow():
			reading.set()
			release.wait( 10 )
			return 'slow'
		asking = threading.Thread( target=plant.keep, args=('slow', slow) )
		asking.start()
		self.assertTrue( reading.wait(5) )
		other = []
		answering = threading.Thread( target=lambda: other.append(plant.keep('other', lambda: 'other')) )
		answering.start()
		answering.join( 2 )
		held = answering.is_alive() #behind the slow read
		release.set()
		asking.join()
		answering.join()
		self.assertEqual( (held, other), (False, ['other']) )
		self.assertEqual( plant.keep('slow', lambda: 'again'), 'slow' )

	def test_an_answer_cut_short_is_refused( self ):
		with unittest.mock.patch( 'urllib.request.urlopen', side_effect=http.client.IncompleteRead(b'{"da', 20) ):
			with self.assertRaisesRegex( Refused, 'could not be read' ):
				Hub( 'http://127.0.0.1:1' ).ql( LIST )

	def test_a_slug_not_on_the_list_is_refused_with_no_query( self ):
		plant = self.make()
		plant.list()
		asked = len( self.hub.queries )
		for read in ( plant.figures, plant.stops, plant.losses ):
			with self.assertRaises( Refused ) as refused:
				read( 'mixer' )
			self.assertEqual( str(refused.exception), "'mixer' is no machine or line of this plant.  The machines are capper, case-packer, filler, labeler, palletizer;  the lines are bottling, packing, plant." )
		with self.assertRaises( Refused ): #a deleted machine is not on it
			plant.stops( 'scrapped' )
		with self.assertRaises( Refused ):
			plant.stops( 'filler"){ id } users{ loginName' )
		self.assertEqual( len(self.hub.queries), asked )

	def test_a_named_range_from_the_hubs_buckets( self ):
		plant = self.make()
		listing = plant.list()
		at = lambda *t: datetime.datetime( *t, tzinfo=datetime.timezone.utc )
		for name, start, end, asked in (
			('shift', at(2026, 12, 5, 11), at(2026, 12, 5, 15, 10), 'oee( line:1, start:"2026-12-04T15:10:00Z", end:"2026-12-05T15:10:00Z", by:"shift" ){ start end shift }'),
			('today', at(2026, 12, 5, 11), at(2026, 12, 5, 15, 10), 'oee( line:1, start:"2026-12-02T15:10:00Z", end:"2026-12-05T15:10:00Z", by:"day" ){ start end shift }'),
			('yesterday', at(2026, 12, 4, 11), at(2026, 12, 5, 11), 'oee( line:1, start:"2026-12-02T15:10:00Z", end:"2026-12-05T15:10:00Z", by:"day" ){ start end shift }'),
			('week', at(2026, 11, 30, 11), at(2026, 12, 5, 15, 10), 'oee( line:1, start:"2026-11-27T15:10:00Z", end:"2026-12-05T15:10:00Z", by:"week" ){ start end shift }') ):
			self.assertEqual( plant.span(name, '', '', listing), (start, end), name )
			self.assertEqual( self.hub.queries[-1], asked )
		with self.assertRaises( Refused ):
			plant.span( 'fortnight', '', '', listing )

	def test_two_instants( self ):
		plant = self.make()
		listing = plant.list()
		at = lambda *t: datetime.datetime( *t, tzinfo=datetime.timezone.utc )
		asked = len( self.hub.queries )
		#no offset is the plant's zone, and an end past now is now
		self.assertEqual( plant.span('shift', '2026-12-05T06:00:00', '2026-12-05T23:00:00-05:00', listing), (at(2026, 12, 5, 11), at(2026, 12, 5, 15, 10)) )
		self.assertEqual( plant.span('shift', '2026-11-04T15:10:00Z', '2026-12-05T15:10:00Z', listing), (at(2026, 11, 4, 15, 10), at(2026, 12, 5, 15, 10)) ) #31 days
		for start, end, said in (
			('2026-11-03T15:10:00Z', '2026-12-05T15:10:00Z', 'A range is 31 days at most:  ask for part of it.'), #32 days
			('2026-12-05T12:00:00Z', '2026-12-05T11:00:00Z', 'start must be before end.'),
			('2026-12-05T16:00:00Z', '2026-12-05T17:00:00Z', "The range is in the future:  the plant's time is 2026-12-05T10:10:00-05:00."),
			('2026-09-01T00:00:00Z', '2026-09-02T00:00:00Z', 'The history goes back 90 days, to 2026-09-06T11:10:00-04:00.'),
			('2026-12-05T12:00:00Z', '', 'Give both start and end, or neither and a named range.'),
			('this morning', 'now', "'this morning' is no ISO 8601 time, such as 2026-12-05T10:10:00-05:00.") ):
			with self.assertRaises( Refused ) as refused:
				plant.span( 'shift', start, end, listing )
			self.assertEqual( str(refused.exception), said )
		self.assertEqual( len(self.hub.queries), asked )

	def test_figures_stops_and_losses( self ):
		plant = self.make()
		y = json.loads( plant.figures('Bottling', 'yesterday', by='shift') )
		self.assertEqual( self.hub.queries[-1].split('{')[0].strip(), 'oee( line:2, start:"2026-12-04T11:00:00Z", end:"2026-12-05T11:00:00Z", by:"shift" )' )
		self.assertEqual( (y['name'], y['kind'], y['route'], y['start'], y['end']), ('Bottling', 'line', '/apps/gateways/OpcHub/lines/bottling/oee', '2026-12-04T06:00:00-05:00', '2026-12-05T06:00:00-05:00') )
		self.assertEqual( [ (b['shift'], b['start'], b['oee'], b['plannedMinutes']) for b in y['buckets'] ],
			[('Day', '2026-12-04T06:00:00-05:00', 0.5, 480.0), ('Evening', '2026-12-04T14:00:00-05:00', 0.5, 480.0), ('Night', '2026-12-04T22:00:00-05:00', 0.5, 480.0)] )
		self.assertNotIn( 'partial', y['buckets'][0] )
		whole = json.loads( plant.figures('filler', 'shift', '2026-12-05T08:00:00', '2026-12-05T09:00:00') )
		self.assertEqual( self.hub.queries[-1].split('{')[0].strip(), 'oee( machine:1, start:"2026-12-05T13:00:00Z", end:"2026-12-05T14:00:00Z" )' )
		self.assertEqual( len(whole['buckets']), 1 )
		self.assertEqual( (whole['countUnit'], 'countUnit' in y), ('bottles', False) )
		self.assertNotIn( 'shift', whole['buckets'][0] )
		with self.assertRaises( Refused ):
			plant.figures( 'filler', by='hour' )

		y = json.loads( plant.stops('labeler', 'today') )
		self.assertEqual( self.hub.queries[-1].split('{')[0].strip(), 'oeeStops( machine:3, start:"2026-12-05T11:00:00Z", end:"2026-12-05T15:10:00Z", limit:50 )' )
		self.assertEqual( y['stops'], [ {'machine': 'Labeler', 'start': '2026-12-05T09:58:30-05:00', 'minutes': 11.5, 'reason': 'Jam', 'category': 'Unplanned', 'open': True},
			{'machine': 'Labeler', 'start': '2026-12-05T07:00:00-05:00', 'end': '2026-12-05T07:01:00-05:00', 'minutes': 1.0, 'small': True} ] )
		self.assertIs( y['more'], True )

		y = json.loads( plant.losses('plant', 'week') )
		self.assertEqual( self.hub.queries[-1].split('{')[0].strip(), 'oeeLosses( line:1, start:"2026-11-30T11:00:00Z", end:"2026-12-05T15:10:00Z" )' )
		self.assertEqual( y['losses'], [{'kind': 'reason', 'reason': 'Jam', 'category': 'Unplanned', 'minutes': 11.5, 'stops': 1}, {'kind': 'small', 'minutes': 1.0, 'stops': 1}] )
		self.assertEqual( y['route'], '/apps/gateways/OpcHub/lines/plant/floor' )

	def test_figures_say_the_time_taken_out_and_a_count_to_a_tenth( self ):
		plant = self.make()
		bucket = json.loads( plant.figures('palletizer') )['buckets'][0]
		self.assertEqual( bucket['good'], 950 )
		self.assertNotIn( 'excludedMinutes', bucket )
		self.assertNotIn( 'unknownMinutes', bucket )
		self.canned.good, self.canned.excluded, self.canned.unknown = 92.88009642238337, 3600000, 11701
		self.clock[0] += 5 #past the five seconds a read is kept
		bucket = json.loads( plant.figures('palletizer') )['buckets'][0]
		self.assertEqual( (bucket['good'], bucket['excludedMinutes'], bucket['unknownMinutes']), (92.9, 60.0, 0.2) )
		line = json.loads( plant.figures('packing') )['buckets'][0]
		self.assertEqual( (line.get('good'), line.get('reject'), line['excludedMinutes']), (None, None, 60.0) )

	def test_figures_are_cut_to_a_hundred_buckets( self ):
		canned = Canned()
		def answer( query ):
			if query.startswith( 'oee(' ) and 'machine:1' in query:
				return { 'oee': [ canned.bucket(canned.shift+datetime.timedelta(minutes=n), canned.shift+datetime.timedelta(minutes=n+1)) for n in range(130) ] }
			return canned.answer( query )
		plant = self.make( answer )
		y = json.loads( plant.figures('filler', 'shift') )
		self.assertEqual( (len(y['buckets']), y['buckets'][0]['start'], y['cut']), (100, '2026-12-05T06:30:00-05:00', 'the newest 100 of 130 buckets') )

	def test_what_the_hub_refuses_is_one_sentence( self ):
		canned = Canned()
		refusals = { 'oeeStops(': (400, "'Pumping' has no calendar, so no shifts:  by shift needs one.\nat OeeQLAwait.cpp"), 'oeeLosses(': {'oeeLosses': None} }
		plant = self.make( lambda query: next((said for name, said in refusals.items() if query.startswith(name)), None) or canned.answer(query) )
		with self.assertRaises( Refused ) as refused:
			plant.stops( 'filler', 'today' )
		self.assertEqual( str(refused.exception), "The hub refused the read (400):  'Pumping' has no calendar, so no shifts:  by shift needs one." )
		with self.assertRaises( Refused ) as refused:
			plant.losses( 'filler', 'today' )
		self.assertEqual( str(refused.exception), 'The hub answered the read with an error.' )
		self.hub.close()
		self.clock[0] = 100
		with self.assertRaises( Refused ) as refused:
			plant.stops( 'filler', 'today' )
		self.assertIn( 'The hub could not be read:', str(refused.exception) )

	def test_a_session_the_hub_ended_is_asked_for_again_once( self ):
		plant = self.make()
		plant.list()
		self.hub.end()
		self.assertEqual( json.loads(plant.losses('filler', 'today'))['name'], 'Filler' )
		self.assertEqual( plant.hub.session, 'guest-1' )

	def test_no_shift_running( self ):
		canned = Canned()
		def answer( query ):
			y = canned.answer( query )
			for bucket in y.get( 'oee', [] ) if isinstance( y, dict ) else []:
				bucket['shift'] = None
			return y
		plant = self.make( answer )
		y = json.loads( plant.plant() )
		self.assertIsNone( y['shift'] )
		self.assertNotIn( 'oee', y['plant'] )
		self.assertEqual( y['machines'][2]['state'], 'stopped' )
		self.assertIn( 'oeeTimeline( line:1, start:"2026-12-05T07:10:00Z"', self.hub.queries[-1] )
		with self.assertRaises( Refused ) as refused:
			plant.stops( 'filler', 'shift' )
		self.assertEqual( str(refused.exception), 'No shift is running now.' )

	def test_a_plant_with_no_calendar( self ):
		canned = Canned()
		def answer( query ):
			y = canned.answer( query )
			if query.startswith( 'oeeMachines' ):
				y['oeeLines'][0]['calendarId'] = None
			return y
		plant = self.make( answer )
		y = json.loads( plant.plant() )
		self.assertEqual( (y['shift'], y['zone'], y['time']), (None, 'UTC', '2026-12-05T15:10:00+00:00') )
		self.assertEqual( (y['machines'][0]['state'], y['machines'][3]['since']), ('running', '2026-12-05T14:02:00+00:00') )
		self.assertEqual( [ q.split('(')[0] for q in self.hub.queries ], [LIST, 'oeeTimeline'] ) #none by shift, which the hub would refuse

	def test_the_line_shown_while_a_tool_reads( self ):
		plant = self.make()
		self.assertEqual( plant.line('stops', {'target': 'filler'}), 'Reading stops' ) #the list is not read for it
		plant.list()
		self.assertEqual( plant.line('plant', {}), 'Reading the plant' )
		self.assertEqual( plant.line('stops', {'target': 'filler'}), "Reading the Filler's stops" )
		self.assertEqual( plant.line('figures', {'target': 'bottling', 'range': 'week'}), "Reading Bottling's figures" )
		self.assertEqual( plant.line('losses', {'target': 'mixer'}), 'Reading losses' )
		self.assertEqual( plant.line('losses', None), 'Reading losses' )