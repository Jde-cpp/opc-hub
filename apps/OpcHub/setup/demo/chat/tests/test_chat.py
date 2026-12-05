import datetime, hashlib, http.client, json, os, socket, subprocess, sys, tempfile, threading, time, unittest
from chat import listen
from tests.stubs import Api, events, fixture, service

def parse( body ): #an event stream as its events
	y = []
	for event in body.decode().split( '\n\n' ):
		if event:
			name, data = event.split( '\n' )
			y.append( (name.removeprefix('event: '), json.loads(data.removeprefix('data: '))) )
	return y

class ChatTests( unittest.TestCase ):
	def make( self, **limits ):
		self.api = Api()
		self.addCleanup( self.api.close )
		self.service = service( self, self.api, **limits )
		return self.serve()
	def serve( self, **where ):
		server = listen( self.service, **(where or {'port': 0}) )
		threading.Thread( target=server.serve_forever, args=(0.01,), daemon=True ).start()
		self.addCleanup( server.server_close )
		self.addCleanup( server.shutdown )
		self.port = server.server_address[1] if not where else None
		return server
	def call( self, method, path, body=None, headers={} ):
		connection = http.client.HTTPConnection( '127.0.0.1', self.port, timeout=30 )
		self.addCleanup( connection.close )
		headers = { **({'Content-Type': 'application/json'} if body is not None else {}), **headers }
		connection.request( method, path, body if isinstance( body, (bytes, type(None)) ) else json.dumps( body ), headers )
		response = connection.getresponse()
		return response.status, response.headers, response.read()
	def ask( self, text='Which machines are stopped right now, and why?', **more ):
		status, headers, body = self.call( 'POST', '/chat/messages', {'text': text, **more} )
		self.assertEqual( (status, headers['Content-Type'], headers['Connection']), (200, 'text/event-stream', 'close') )
		return parse( body )
	def transcript( self ):
		directory = os.path.join( self.service.state, 'transcripts' )
		with open( os.path.join(directory, os.listdir(directory)[0]), encoding='utf-8' ) as f:
			return [ json.loads(line) for line in f ]
	def idle( self ): #the handler is done with the turn, which is after the page has its last event
		for _ in range( 500 ):
			if not self.service.conversations.writing:
				return time.sleep( 0.02 )
			time.sleep( 0.01 )
		self.fail( 'a turn is still being written' )

	def test_status( self ):
		self.make()
		status, headers, body = self.call( 'GET', '/chat/status' )
		y = json.loads( body )
		self.assertEqual( (status, headers['Content-Type'], y['on'], y['why']), (200, 'application/json', True, None) )
		self.assertIn( 'sent to Anthropic', y['notice'] )
		self.assertEqual( (len(y['suggestions']), y['suggestions'][0]), (4, 'What am I looking at?') )
		self.assertEqual( self.api.requests, [] ) #it costs nothing
		self.service.switch.stop()
		y = json.loads( self.call('GET', '/chat/status')[2] )
		self.assertEqual( (y['on'], y['why']), (False, 'off') )
		with self.assertLogs( 'chat', 'INFO' ) as logged:
			self.assertEqual( self.ask(), [('error', {'kind': 'off'})] )
		self.assertEqual( logged.output, ['INFO:chat:refused before a turn:  off'] )

	def test_a_spent_day_is_budget( self ):
		self.make( daySpend=0 )
		with self.assertLogs( 'chat', 'INFO' ) as logged:
			self.assertEqual( self.ask(), [('error', {'kind': 'budget'})] )
		self.assertEqual( (logged.output, self.api.requests), (['INFO:chat:refused before a turn:  budget'], []) )

	def test_a_question_answered_as_events_in_order( self ):
		self.make()
		self.api.stream( fixture('plant-call.sse') )
		self.api.stream( fixture('plant-answer.sse') )
		with self.assertLogs( 'chat', 'INFO' ) as logged:
			answered = self.ask( route='/apps/gateways/OpcHub/lines/plant/floor' )
			self.idle()
		id = answered[0][1]['conversation']
		self.assertRegex( id, r'^[0-9a-f]{32}$' )
		self.assertEqual( [ event for event, _ in answered[:3] ], ['start', 'tool', 'delta'] )
		self.assertEqual( answered[1][1], {'line': 'Reading the plant'} )
		self.assertEqual( { event for event, _ in answered[2:-1] }, {'delta'} )
		self.assertEqual( answered[-1], ('end', {'left': 19}) )
		answer = ''.join( data['text'] for event, data in answered if event=='delta' )
		self.assertTrue( answer.startswith('Two machines are stopped right now') )
		#the page travels with the message, after it
		self.assertEqual( self.api.requests[0]['body']['messages'][0]['content'], [ {'type': 'text', 'text': 'Which machines are stopped right now, and why?'},
			{'type': 'text', 'text': '(The visitor is on the page /apps/gateways/OpcHub/lines/plant/floor.)'} ] )
		#each call carries the conversation as an opaque id Anthropic may use to detect abuse:  a hash of its id, no address
		user = { 'user_id': hashlib.sha256(id.encode()).hexdigest() }
		self.assertEqual( [ request['body']['metadata'] for request in self.api.requests ], [user]*2 )
		#the journal's line:  the model, the token counts, the cost and the kind
		self.assertRegex( logged.output[-1], rf'turn {id[:8]} model=claude-opus-5-5 calls=2 input=6 cacheWrite=2123 cacheRead=1708 output=158 cost=\$0\.014141 end$' )

		#the next message continues the conversation
		self.api.stream( events(('text', 'About eleven minutes.')) )
		again = self.ask( 'And how long has the Labeler been down?', conversation=id, route='/a b<script>' )
		self.idle()
		self.assertEqual( (again[0], again[-1]), (('start', {'conversation': id}), ('end', {'left': 18})) )
		self.assertEqual( self.api.requests[2]['body']['metadata'], user )
		sent = self.api.requests[2]['body']['messages']
		self.assertEqual( [ m['role'] for m in sent ], ['user', 'assistant', 'user', 'assistant', 'user'] )
		self.assertEqual( sent[4]['content'], [{'type': 'text', 'text': 'And how long has the Labeler been down?'}] ) #a route that is none is left out
		#the transcript:  a line a turn, and no address
		lines = self.transcript()
		self.assertEqual( [ sorted(line) for line in lines ], [['answer', 'conversation', 'cost', 'end', 'question', 'time', 'tools']]*2 )
		self.assertEqual( (lines[0]['conversation'], lines[0]['question'], lines[0]['answer'], lines[0]['tools'], lines[0]['cost'], lines[0]['end']), (id, 'Which machines are stopped right now, and why?', answer, ['plant'], 0.0141406, 'end') )
		self.assertNotIn( '127.0.0.1', json.dumps(lines) )
		self.assertIn( '$0.01', subprocess.run([sys.executable, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'chat.py'), '--spend', '--state', self.service.state], capture_output=True, text=True, check=True).stdout )

	def test_an_answer_cut_short_says_so( self ):
		self.make()
		self.api.stream( events(('text', 'The Labeler stopped at'), stop='max_tokens') )
		self.assertEqual( self.ask()[-1], ('end', {'left': 19, 'cut': True}) )

	def test_each_cap_is_an_error_of_its_kind( self ):
		self.make( conversationMessages=1, addressMessagesPerDay=3 )
		with self.assertLogs( 'chat', 'INFO' ) as logged:
			self.assertEqual( self.ask('x'*1001), [('error', {'kind': 'length'})] )
		self.assertEqual( logged.output, ['INFO:chat:refused before a turn:  length'] )
		self.api.stream( events(('text', 'Fine.')) )
		first = self.ask()
		self.idle()
		self.assertEqual( first[-1], ('end', {'left': 0}) )
		with self.assertLogs( 'chat', 'INFO' ) as logged:
			self.assertEqual( self.ask(conversation=first[0][1]['conversation']), [('error', {'kind': 'turns'})] )
		self.assertEqual( logged.output, ['INFO:chat:refused before a turn:  turns'] )
		self.api.error( 500, 'api_error', 'Internal server error', headers={'x-should-retry': 'false'} )
		with self.assertLogs( 'chat', 'WARNING' ):
			failed = self.ask()
			self.idle()
		self.assertEqual( [ event for event, _ in failed ], ['start', 'error'] )
		self.assertEqual( failed[1][1], {'kind': 'failed'} )
		self.api.stream( events(stop='refusal') )
		self.assertEqual( self.ask()[-1], ('error', {'kind': 'refused'}) )
		self.idle()
		with self.assertLogs( 'chat', 'INFO' ) as logged:
			self.assertEqual( self.ask(), [('error', {'kind': 'rate'})] )
		self.assertEqual( logged.output, ['INFO:chat:refused before a turn:  rate'] ) #no address
		self.assertEqual( [ line['end'] for line in self.transcript() ], ['end', 'failed', 'refused'] )

	def test_an_address_the_api_refused_past_its_cap_is_refused_its_day( self ):
		self.make( addressRefusalsPerDay=2 )
		def ask( address ):
			got = []
			self.service.message( {'text': 'How is OEE calculated?'}, address, lambda event, data: got.append((event, data)) )
			return got
		self.api.stream( events(stop='refusal', details={'type': 'refusal', 'category': 'cyber', 'explanation': None}) )
		self.api.stream( events(('fallback', 'claude-opus-5-5', 'claude-opus-5'), ('text', 'I can'), stop='refusal', model='claude-opus-5', details={'type': 'refusal', 'category': None}) )
		with self.assertLogs( 'chat', 'WARNING' ) as logged:
			self.assertEqual( [ ask('203.0.113.7')[-1] for _ in range(2) ], [('error', {'kind': 'refused'})]*2 )
		self.assertEqual( len(logged.output), 1 )
		self.assertRegex( logged.output[0], r'an address had 2 answers refused this UTC day:  it is refused the rest of the day$' )
		self.assertNotIn( '203.0.113', logged.output[0] )
		users = [ request['body']['metadata']['user_id'] for request in self.api.requests ]
		self.assertEqual( len(set(users)), 2 ) #a conversation each
		self.assertNotIn( '203.0.113', json.dumps([request['body']['metadata'] for request in self.api.requests]) )
		#the rest of the day:  refused before any call
		self.assertEqual( ask('203.0.113.7'), [('error', {'kind': 'rate'})] )
		self.assertEqual( len(self.api.requests), 2 )
		#another address, whose answers the fallback gave in place of a refusal:  answered, and no refusal counted
		for _ in range( 3 ):
			self.api.stream( events(('fallback', 'claude-opus-5-5', 'claude-opus-5'), ('text', 'OEE is availability by performance by quality.'), model='claude-opus-5') )
		self.assertEqual( [ ask('198.51.100.9')[-1][0] for _ in range(3) ], ['end']*3 )
		#the next UTC day
		tomorrow = datetime.datetime.now( datetime.timezone.utc )+datetime.timedelta( days=1 )
		self.service.conversations.now = lambda: tomorrow
		self.api.stream( events(('text', 'OEE is availability by performance by quality.')) )
		self.assertEqual( ask('203.0.113.7')[-1], ('end', {'left': 19}) )

	def test_answers_at_once( self ):
		self.make( answersAtOnce=1 )
		self.api.stream( events(('text', 'The Labeler stopped at 09:58 for a jam.')), pace=0.05 )
		first = []
		asking = threading.Thread( target=lambda: first.extend(self.ask()) )
		asking.start()
		for _ in range( 500 ):
			if self.service.conversations.writing:
				break
			time.sleep( 0.01 )
		with self.assertLogs( 'chat', 'INFO' ) as logged:
			self.assertEqual( self.ask(), [('error', {'kind': 'busy'})] )
		asking.join()
		self.assertIn( 'INFO:chat:refused before a turn:  busy', logged.output )
		self.assertEqual( first[-1], ('end', {'left': 19}) )

	def test_what_is_no_request_of_the_wire( self ):
		self.make()
		for method, path, body, status in ( ('GET', '/chat/messages', None, 404), ('GET', '/', None, 404), ('POST', '/chat/status', {'text': 'hi'}, 404), ('DELETE', '/chat/conversations/../ledger', None, 404),
			('POST', '/chat/messages', b'{"text":', 400), ('POST', '/chat/messages', {'text': '  '}, 400), ('POST', '/chat/messages', {'text': 7}, 400), ('POST', '/chat/messages', ['hi'], 400),
			('POST', '/chat/messages', {'text': 'x'*20000}, 413) ):
			self.assertEqual( self.call(method, path, body)[0], status, (method, path) )
		self.assertEqual( self.call('POST', '/chat/messages', b'', {'Content-Length': '-1'})[0], 400 )
		self.assertEqual( self.api.requests, [] )

	def test_only_json_is_taken( self ): #another site's page posts a form's types from its visitors' browsers with no preflight
		self.make()
		for kind in ( 'text/plain', 'application/x-www-form-urlencoded', 'multipart/form-data; boundary=x', '' ):
			self.assertEqual( self.call('POST', '/chat/messages', {'text': 'hi'}, {'Content-Type': kind})[0], 415, kind )
		self.assertEqual( self.api.requests, [] )
		self.api.stream( events(('text', 'Fine.')) )
		status, _, body = self.call( 'POST', '/chat/messages', {'text': 'hi'}, {'Content-Type': 'application/json; charset=utf-8'} )
		self.assertEqual( (status, parse(body)[-1]), (200, ('end', {'left': 19})) )

	def test_a_conversation_the_api_refuses_ends( self ):
		self.make()
		self.api.stream( events(('text', 'Fine.')) )
		id = self.ask()[0][1]['conversation']
		self.idle()
		self.api.error( 400, 'invalid_request_error', 'prompt is too long: 1000001 tokens > 1000000 maximum' )
		with self.assertLogs( 'chat', 'WARNING' ):
			self.assertEqual( self.ask(conversation=id)[-1], ('error', {'kind': 'failed'}) )
			self.idle()
		self.assertEqual( (self.ask(conversation=id), self.service.switch.failures), ([('error', {'kind': 'turns'})], 0) )

	def test_new_conversation_forgets_it( self ):
		self.make()
		for _ in range( 2 ):
			self.api.stream( events(('text', 'Fine.')) )
		first = self.ask()[0][1]['conversation']
		self.idle()
		status, _, body = self.call( 'DELETE', f'/chat/conversations/{first}' )
		self.assertEqual( (status, body), (204, b'') )
		again = self.ask( conversation=first )
		self.assertNotEqual( again[0][1]['conversation'], first ) #an id the service does not hold starts a new one
		self.assertEqual( len(self.api.requests[1]['body']['messages']), 1 )

	def test_a_write_that_fails_closes_the_models_stream( self ):
		self.make()
		self.api.stream( events(('text', 'The Labeler stopped at 09:58 for a jam and has not run since, which is the line\'s longest stop of the shift so far.')), pace=0.05 )
		body = json.dumps( {'text': 'Which machines are stopped?'} )
		visitor = socket.create_connection( ('127.0.0.1', self.port), timeout=30 )
		visitor.sendall( f'POST /chat/messages HTTP/1.1\r\nHost: x\r\nContent-Type: application/json\r\nContent-Length: {len(body)}\r\n\r\n{body}'.encode() )
		read = b''
		while b'event: delta' not in read:
			read += visitor.recv( 4096 )
		visitor.close() #the visitor left, an answer half written
		with self.assertLogs( 'chat', 'INFO' ) as logged:
			self.assertTrue( self.api.left.wait(10) )
			self.idle()
		self.assertRegex( logged.output[-1], r'cost=\$0\.000060 gone$' )
		self.assertEqual( self.transcript()[0]['end'], 'gone' )
		self.assertLess( len(self.transcript()[0]['answer']), 100 )

	def test_the_socket_and_the_address_nginx_forwards( self ):
		self.make( addressMessagesPerDay=1 )
		directory = tempfile.TemporaryDirectory()
		self.addCleanup( directory.cleanup )
		path = os.path.join( directory.name, 'chat.sock' )
		with open( path, 'w' ): #one left by a service that was killed
			pass
		self.serve( socket=path )
		self.assertEqual( os.stat(path).st_mode&0o777, 0o660 )
		def ask( address ):
			body = json.dumps( {'text': 'hi'} )
			with socket.socket( socket.AF_UNIX ) as visitor:
				visitor.settimeout( 30 )
				visitor.connect( path )
				visitor.sendall( f'POST /chat/messages HTTP/1.1\r\nHost: x\r\nX-Forwarded-For: {address}\r\nContent-Type: application/json\r\nContent-Length: {len(body)}\r\n\r\n{body}'.encode() )
				read = b''
				while chunk := visitor.recv( 4096 ):
					read += chunk
			return parse( read.split(b'\r\n\r\n', 1)[1] )
		for _ in range( 2 ):
			self.api.stream( events(('text', 'Hello.')) )
		self.assertEqual( ask('203.0.113.7')[-1], ('end', {'left': 19}) )
		self.idle()
		self.assertEqual( ask('203.0.113.7'), [('error', {'kind': 'rate'})] )
		self.assertEqual( ask('198.51.100.1, 203.0.113.8')[-1], ('end', {'left': 19}) ) #the last is the one nginx saw