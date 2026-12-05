# The chat suite's stubs (docs/chat/plan.md Phase 1, *Tests*):  the hub and the Claude API, each a listener on a loopback port
# of its own, and the plant the hub's stub answers from.  The suite spends nothing.
import datetime, http.server, json, os, re, threading, time

UTC = datetime.timezone.utc
FIXTURES = os.path.join( os.path.dirname(os.path.abspath(__file__)), 'fixtures' )
REPO = os.path.abspath( os.path.join(os.path.dirname(FIXTURES), *['..']*6) ) #the checkout, whose help the suite reads in place
MODEL = 'claude-opus-5-5'

def fixture( name ): #a response the spike of 2026-12-05 recorded, its ids and signatures replaced
	with open( os.path.join(FIXTURES, name), 'rb' ) as f:
		return f.read()+b'\n\n'

def usage( input=10, output=20, write=0, read=0, **more ):
	return { 'input_tokens': input, 'cache_creation_input_tokens': write, 'cache_read_input_tokens': read, 'output_tokens': output,
		'cache_creation': {'ephemeral_5m_input_tokens': write, 'ephemeral_1h_input_tokens': 0}, **more }
#A response's event stream, in the recorded ones' shape.  blocks: ('text', text), ('tool', name, input), ('thinking',) or
#('fallback', from, to).
def events( *blocks, stop='end_turn', model=MODEL, counts=None, details=None ):
	counts = counts or usage()
	out = [ ('message_start', {'type': 'message_start', 'message': {'model': model, 'id': 'msg_stub', 'type': 'message', 'role': 'assistant', 'content': [], 'stop_reason': None, 'stop_sequence': None, 'stop_details': None, 'usage': {**counts, 'output_tokens': 1}}}) ]
	for index, block in enumerate( blocks ):
		start = lambda value: out.append( ('content_block_start', {'type': 'content_block_start', 'index': index, 'content_block': value}) )
		delta = lambda value: out.append( ('content_block_delta', {'type': 'content_block_delta', 'index': index, 'delta': value}) )
		if block[0]=='text':
			start( {'type': 'text', 'text': ''} )
			for at in range( 0, len(block[1]), 12 ):
				delta( {'type': 'text_delta', 'text': block[1][at:at+12]} )
		elif block[0]=='tool':
			start( {'type': 'tool_use', 'id': f'toolu_stub{index}', 'name': block[1], 'input': {}, 'caller': {'type': 'direct'}} )
			written = json.dumps( block[2] ) if not isinstance( block[2], str ) else block[2]
			for at in range( 0, len(written), 12 ):
				delta( {'type': 'input_json_delta', 'partial_json': written[at:at+12]} )
		elif block[0]=='thinking':
			start( {'type': 'thinking', 'thinking': '', 'signature': ''} )
			delta( {'type': 'signature_delta', 'signature': 'c3R1Yg=='} )
		elif block[0]=='fallback':
			start( {'type': 'fallback', 'from': {'model': block[1]}, 'to': {'model': block[2]}} )
		out.append( ('content_block_stop', {'type': 'content_block_stop', 'index': index}) )
	out.append( ('message_delta', {'type': 'message_delta', 'delta': {'stop_reason': stop, 'stop_sequence': None, 'stop_details': details}, 'usage': counts}) )
	out.append( ('message_stop', {'type': 'message_stop'}) )
	return ''.join( f'event: {name}\ndata: {json.dumps(data)}\n\n' for name, data in out ).encode()

class Stub:
	def __init__( self, handler ):
		self.server = http.server.ThreadingHTTPServer( ('127.0.0.1', 0), handler )
		self.server.daemon_threads, self.server.stub = True, self
		self.url = f'http://127.0.0.1:{self.server.server_address[1]}'
		threading.Thread( target=self.server.serve_forever, args=(0.01,), daemon=True ).start()
	def close( self ):
		self.server.shutdown()
		self.server.server_close()

class Quiet( http.server.BaseHTTPRequestHandler ):
	protocol_version = 'HTTP/1.1'
	def log_message( self, format, *args ): pass
	def send( self, status, body, headers={} ):
		self.send_response( status )
		for name, value in {'Content-Length': str(len(body)), 'Connection': 'close', **headers}.items():
			self.send_header( name, value )
		self.end_headers()
		self.wfile.write( body )
		self.close_connection = True

#A whole message, as a request that does not stream is answered:  the eval's judge's.
def message( text, stop='end_turn', model=MODEL, counts=None ):
	return json.dumps( {'id': 'msg_stub', 'type': 'message', 'role': 'assistant', 'model': model, 'content': [{'type': 'text', 'text': text}] if text is not None else [],
		'stop_reason': stop, 'stop_sequence': None, 'stop_details': None, 'usage': counts or usage()} ).encode()

#The Claude API:  each request to /v1/messages takes the next reply queued, an event stream, a whole message or an error.
class Api( Stub ):
	def __init__( self ):
		self.requests, self.replies = [], []
		self.left = threading.Event() #a client closed its connection before a paced stream was written out
		super().__init__( ApiHandler )
	def stream( self, body, pace=0 ): self.replies.append( ('stream', body, pace) )
	def whole( self, body ): self.replies.append( ('error', 200, body, {}) )
	def error( self, status, kind, message, code=None, headers={} ):
		error = { 'type': kind, 'message': message, **({'details': {'error_code': code}} if code else {}) }
		self.replies.append( ('error', status, json.dumps({'type': 'error', 'error': error}).encode(), headers) )
class ApiHandler( Quiet ):
	def do_POST( self ):
		stub = self.server.stub
		body = json.loads( self.rfile.read(int(self.headers['Content-Length'])) )
		stub.requests.append( {'path': self.path, 'headers': {k.lower(): v for k, v in self.headers.items()}, 'body': body} )
		reply = stub.replies.pop( 0 ) if stub.replies else ( 'error', 500, b'{"type":"error","error":{"type":"api_error","message":"the stub has no reply queued"}}', {'x-should-retry': 'false'} )
		if reply[0]=='error':
			return self.send( reply[1], reply[2], {'Content-Type': 'application/json', **reply[3]} )
		_, body, pace = reply
		self.send_response( 200 )
		self.send_header( 'Content-Type', 'text/event-stream' )
		self.send_header( 'Connection', 'close' )
		self.end_headers()
		self.close_connection = True
		try:
			for event in body.split( b'\n\n' ) if pace else [ body ]:
				if event:
					self.wfile.write( event+b'\n\n' if pace else event )
					self.wfile.flush()
					time.sleep( pace )
		except OSError:
			stub.left.set()

#The hub:  a guest's session from /serverSettings, and /graphql answered by `answer( query )`, a dict of data or a status and
#its text.  `end()` ends the session it gave, as the hub does at a restart.
class HubStub( Stub ):
	def __init__( self, answer ):
		self.answer, self.queries, self.session = answer, [], 0
		super().__init__( HubHandler )
	def end( self ): self.session += 1
class HubHandler( Quiet ):
	def do_GET( self ):
		self.send( 200, b'{}', {'Authorization': f'guest-{self.server.stub.session}', 'Content-Type': 'application/json'} )
	def do_POST( self ):
		stub = self.server.stub
		query = json.loads( self.rfile.read(int(self.headers['Content-Length'])) )['query']
		if self.headers.get( 'Authorization' )!=f'guest-{stub.session}':
			return self.send( 401, b'Could not get sessionInfo.' )
		stub.queries.append( query )
		answer = stub.answer( query )
		if isinstance( answer, tuple ):
			return self.send( answer[0], answer[1].encode() )
		self.send( 200, json.dumps({'data': answer}).encode(), {'Content-Type': 'application/json'} )

#The demo's plant at one instant, 10:10 in New York on 2026-12-05, as the hub answers the service's queries.  The Day shift
#began at 06:00, 11:00 UTC, and the production day and the week with it.
class Canned:
	now = datetime.datetime( 2026, 12, 5, 15, 10, tzinfo=UTC )
	shift = datetime.datetime( 2026, 12, 5, 11, 0, tzinfo=UTC )
	machines = [ (1, 'filler', 'Filler', 2), (2, 'capper', 'Capper', 2), (3, 'labeler', 'Labeler', 2), (4, 'case-packer', 'Case packer', 3), (5, 'palletizer', 'Palletizer', 3) ]
	lines = [ (1, 'plant', 'Plant'), (2, 'bottling', 'Bottling'), (3, 'packing', 'Packing') ]
	units = { 'filler': 'bottles', 'capper': 'bottles', 'labeler': 'bottles', 'case-packer': 'cases' } #the Palletizer names none
	good, excluded, unknown = 950.0, 0, 0 #a bucket's good count, and the time taken out of its planned time
	@staticmethod
	def iso( t ): return t.strftime( '%Y-%m-%dT%H:%M:%S.0000000Z' )
	def time( self ): return self.now
	def listing( self ):
		members = [ {'oeeLineId': 1, 'oeeMachineId': None, 'memberLineId': line, 'sort': at} for at, line in enumerate((2, 3)) ]
		members += [ {'oeeLineId': line, 'oeeMachineId': id, 'memberLineId': None, 'sort': id} for id, _, _, line in self.machines ]
		return { 'oeeMachines': [ {'id': id, 'slug': slug, 'name': name, 'countUnit': self.units.get(slug), 'deleted': None} for id, slug, name, _ in self.machines ]+[ {'id': 9, 'slug': 'scrapped', 'name': 'Scrapped', 'deleted': '2026-11-01T00:00:00Z'} ],
			'oeeLines': [ {'id': id, 'slug': slug, 'name': name, 'calendarId': 7, 'deleted': None} for id, slug, name in self.lines ],
			'oeeLineMembers': members, 'calendars': [ {'id': 7, 'timeZone': 'America/New_York', 'deleted': None} ] }
	def bucket( self, start, end, shift=None, oee=0.5 ):
		ms = int( (end-start).total_seconds()*1000 )
		return { 'start': self.iso(start), 'end': self.iso(end), 'shift': shift, 'planned': ms, 'run': ms*3//4, 'unplanned': ms//8, 'plannedStop': ms//16, 'small': ms//16, 'excluded': self.excluded, 'unknown': self.unknown,
			'good': self.good, 'reject': 50.0, 'availability': 0.75, 'performance': oee/0.7125, 'quality': 0.95, 'oee': oee, 'partial': end>=self.now }
	#the buckets of a range:  the shifts are the Day shift and the Night shift before it, a day and a week begin where a Day shift does
	def buckets( self, start, end, by ):
		if not by:
			return [ self.bucket(start, end) ]
		edges, edge = [], self.shift
		step = { 'shift': datetime.timedelta(hours=8), 'day': datetime.timedelta(days=1), 'week': datetime.timedelta(days=7) }[by]
		if by=='week':
			edge -= datetime.timedelta( days=5 ) #Monday 2026-11-30
		while edge>start:
			if edge<end:
				edges.insert( 0, edge )
			edge -= step
		bounds = [ start, *edges, end ]
		names = lambda at: ( 'Day', 'Evening', 'Night' )[int( (bounds[at]-self.shift).total_seconds()//28800 )%3] if by=='shift' else None
		return [ self.bucket(bounds[at], bounds[at+1], names(at)) for at in range(len(bounds)-1) ]
	def timeline( self ):
		at = lambda hour, minute, second=0: self.iso( datetime.datetime(2026, 12, 5, hour, minute, second, tzinfo=UTC) )
		def planned( start, end ):
			return [ {'name': 'Day', 'start': '2026-12-05T11:00:00Z', 'end': '2026-12-05T19:00:00Z', 'breaks': [{'start': f'2026-12-05T{start}:00Z', 'end': f'2026-12-05T{end}:00Z'}]} ]
		segment = lambda start, state, reason=None, small=False: { 'start': start, 'end': self.iso(self.now), 'state': state, 'small': small, 'reason': reason }
		jam = { 'name': 'Jam', 'category': 'Unplanned' }
		return [
			{ 'machine': {'id': 1}, 'planned': planned('13:00', '13:30'), 'segments': [segment(at(11, 0), 'running')] },
			{ 'machine': {'id': 2}, 'planned': planned('15:00', '15:30'), 'segments': [segment(at(11, 0), 'running') | {'end': at(15, 0)}, segment(at(15, 0), 'stopped')] },
			{ 'machine': {'id': 3}, 'planned': planned('13:00', '13:30'), 'segments': [segment(at(11, 0), 'running') | {'end': at(14, 58, 30)}, segment(at(14, 58, 30), 'stopped', jam)] },
			{ 'machine': {'id': 4}, 'planned': planned('13:00', '13:30'), 'segments': [segment(at(14, 2), 'running')] },
			{ 'machine': {'id': 5}, 'planned': [], 'segments': [] } ]
	def answer( self, query ):
		if query.startswith( 'oeeMachines' ):
			return self.listing()
		kind, id = re.search( r'(line|machine):(\d+)', query ).groups()
		start, end = ( datetime.datetime.strptime(t, '%Y-%m-%dT%H:%M:%SZ').replace(tzinfo=UTC) for t in re.search(r'start:"([^"]+)", end:"([^"]+)"', query).groups() )
		if query.startswith( 'oeeTimeline(' ):
			return { 'oeeTimeline': self.timeline() }
		if query.startswith( 'oeeStops(' ):
			return { 'oeeStops': { 'continuation': 'more', 'stops': [
				{ 'start': '2026-12-05T14:58:30.0000000Z', 'end': None, 'ms': 690000, 'small': False, 'open': True, 'uncoded': False, 'reason': {'name': 'Jam', 'category': 'Unplanned'}, 'machine': {'name': 'Labeler'} },
				{ 'start': '2026-12-05T12:00:00.0000000Z', 'end': '2026-12-05T12:01:00.0000000Z', 'ms': 60000, 'small': True, 'open': False, 'uncoded': False, 'reason': None, 'machine': {'name': 'Labeler'} } ] } }
		if query.startswith( 'oeeLosses(' ):
			return { 'oeeLosses': [ {'kind': 'reason', 'ms': 690000, 'stops': 1, 'reason': {'name': 'Jam', 'category': 'Unplanned'}}, {'kind': 'small', 'ms': 60000, 'stops': 1, 'reason': None} ] }
		by = re.search( r'by:"(\w+)"', query )
		buckets = self.buckets( start, end, by[1] if by else None )
		if 'members:true' in query:
			inner = [ {'line': {'id': l}, 'machine': None} for l in (2, 3) ] if id=='1' else [ {'line': None, 'machine': {'id': m}} for m, _, _, line in self.machines if str(line)==id ]
			for bucket in buckets:
				bucket['members'] = [ {**member, **self.bucket(start, end, oee=0.4+0.1*((member['machine'] or member['line'])['id']))} for member in inner ]
		return { 'oee': buckets }

#The service on both stubs, its settings the shipped chat.json's but for what is given and for the model, the fixtures being
#one model's whichever ships, and its plant the canned one's.
def service( test, api, **limits ):
	import tempfile
	from chat import Service
	with open( os.path.join(os.path.dirname(FIXTURES), '..', 'chat.json') ) as f:
		settings = json.load( f )
	canned = Canned()
	hub = HubStub( canned.answer )
	test.addCleanup( hub.close )
	state = tempfile.TemporaryDirectory()
	test.addCleanup( state.cleanup )
	settings['hub'], settings['model'], settings['limits'] = hub.url, MODEL, { **settings['limits'], **limits }
	y = Service( settings, state.name, 'sk-ant-stub', api.url, REPO )
	y.plant.time, y.hub, y.state = canned.time, hub, state.name
	test.addCleanup( y.model.client.close )
	return y