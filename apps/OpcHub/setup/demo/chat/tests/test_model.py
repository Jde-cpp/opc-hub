import json, time, unittest
from ledger import NANO
from model import Gone, tokens
from tests.stubs import Api, events, fixture, service, usage

ASK = [ {'type': 'text', 'text': 'Which machines are stopped right now, and why?'} ]

class ModelTests( unittest.TestCase ):
	def make( self, **limits ):
		self.api = Api()
		self.addCleanup( self.api.close )
		self.service = service( self, self.api, **limits )
		self.events = []
		return self.service.model
	def emit( self, event, data ): self.events.append( (event, data) )
	def spent( self ): return self.service.ledger.totals()[1]

	def test_a_turn_of_two_calls_with_a_tool_between_them( self ):
		model = self.make()
		self.api.stream( fixture('plant-call.sse') )
		self.api.stream( fixture('plant-answer.sse') )
		turn = model.turn( [], ASK, self.emit )
		self.assertEqual( (turn.kind, turn.cut, turn.calls, turn.tools, turn.model), ('end', False, 2, ['plant'], 'claude-opus-5-5') )
		#the tool's line, then the answer as it was written
		self.assertEqual( self.events[0], ('tool', {'line': 'Reading the plant'}) )
		self.assertTrue( all(event=='delta' for event, _ in self.events[1:]) )
		self.assertEqual( ''.join(data['text'] for _, data in self.events[1:]), turn.text )
		self.assertTrue( turn.text.startswith('Two machines are stopped right now') )
		#what it adds to the conversation:  the question, each reply as it came, and the tool's result between them
		self.assertEqual( [ m['role'] for m in turn.messages ], ['user', 'assistant', 'user', 'assistant'] )
		self.assertEqual( turn.messages[0], {'role': 'user', 'content': ASK} )
		result = turn.messages[2]['content'][0]
		self.assertEqual( (result['type'], result['tool_use_id'], result.get('is_error')), ('tool_result', 'toolu_spike01', None) )
		self.assertEqual( json.loads(result['content'])['machines'][2]['stop'], {'reason': 'Jam', 'category': 'Unplanned', 'minutes': 11.5} )
		#the request is the spec's
		first, second = self.api.requests
		self.assertEqual( (first['path'], first['headers']['anthropic-version']), ('/v1/messages', '2026-10-21') )
		self.assertIn( 'server-side-fallback-2026-07-01', first['headers']['anthropic-beta'] )
		body = first['body']
		self.assertEqual( { k: v for k, v in body.items() if k not in ('system', 'tools', 'messages') },
			{'model': 'claude-opus-5-5', 'max_tokens': 4096, 'stream': True, 'output_config': {'effort': 'low'}, 'fallbacks': 'default', 'cache_control': {'type': 'ephemeral'}} )
		self.assertEqual( (len(body['system']), body['system'][0]['cache_control']), (1, {'type': 'ephemeral'}) )
		self.assertEqual( [ (t['name'], t['eager_input_streaming']) for t in body['tools'] ], [('plant', True), ('figures', True), ('stops', True), ('losses', True), ('help', True)] )
		self.assertEqual( body['tools'][1]['input_schema']['properties']['range']['enum'], ['shift', 'today', 'yesterday', 'week'] )
		self.assertEqual( body['tools'][1]['input_schema']['required'], ['target'] )
		self.assertEqual( body['messages'], [{'role': 'user', 'content': ASK}] )
		#and the second sends the first's reply back as it came
		self.assertEqual( { k: v for k, v in second['body'].items() if k!='messages' }, { k: v for k, v in body.items() if k!='messages' } )
		self.assertEqual( json.dumps(second['body']['messages']), json.dumps(json.loads(json.dumps(turn.messages[:3], default=lambda block: block.to_dict()))) )
		#priced as the spike's two calls were
		self.assertEqual( turn.nanos, (4*4000+1708*5000+25*20000) + (2*4000+415*5000+1708*200+133*20000) )
		self.assertEqual( self.spent(), turn.nanos )
		self.assertEqual( (turn.tokens, turn.lastInput), ({'input': 6, 'cacheWrite': 2123, 'cacheRead': 1708, 'output': 158}, 2+415+1708) )

	def test_the_next_turn_sends_the_history_unchanged_thinking_blocks_too( self ):
		model = self.make()
		for name in ( 'plant-call.sse', 'plant-answer.sse', 'thinking-call.sse', 'thinking-answer.sse' ):
			self.api.stream( fixture(name) )
		first = model.turn( [], ASK, self.emit )
		again = [ {'type': 'text', 'text': 'And how long has the Labeler been down?'} ]
		with self.assertLogs( 'anthropic', 'ERROR' ): #the SDK's own line for an input it refused
			second = model.turn( first.messages, again, self.emit, first.lastInput )
		self.assertEqual( (second.kind, second.calls), ('end', 2) )
		self.assertEqual( [ block.type for block in second.messages[1]['content'] ], ['thinking', 'tool_use'] )
		sent = self.api.requests[3]['body']['messages']
		self.assertEqual( len(sent), 7 )
		self.assertEqual( json.dumps(sent[:4]), json.dumps(self.api.requests[2]['body']['messages'][:4]) )
		self.assertEqual( sent[5]['content'][0], {'type': 'thinking', 'thinking': '', 'signature': 'c3Bpa2U='} )
		#the spike's `plant` took a line, which the service's does not:  an input the tool does not take is refused before it runs
		result = sent[6]['content'][0]
		self.assertEqual( (result['tool_use_id'], result['is_error']), ('toolu_spike03', True) )
		self.assertEqual( self.events.count(('tool', {'line': 'Reading the plant'})), 2 )

	def test_a_tools_refusal_goes_back_as_one_sentence( self ):
		model = self.make()
		self.api.stream( events(('tool', 'stops', {'target': 'mixer', 'range': 'today'}), stop='tool_use') )
		self.api.stream( events(('text', 'This plant has no mixer.')) )
		turn = model.turn( [], ASK, self.emit )
		self.assertEqual( turn.kind, 'end' )
		self.assertEqual( self.events[0], ('tool', {'line': 'Reading stops'}) )
		result = self.api.requests[1]['body']['messages'][2]['content'][0]
		self.assertTrue( result['is_error'] )
		self.assertEqual( result['content'], "'mixer' is no machine or line of this plant.  The machines are capper, case-packer, filler, labeler, palletizer;  the lines are bottling, packing, plant." )

	def test_a_failed_turn_leaves_the_conversation_as_it_was( self ):
		model = self.make()
		self.api.stream( fixture('plant-call.sse') )
		self.api.error( 500, 'api_error', 'Internal server error', headers={'x-should-retry': 'false'} )
		with self.assertLogs( 'chat', 'WARNING' ):
			turn = model.turn( [], ASK, self.emit )
		self.assertEqual( (turn.kind, turn.messages, turn.calls), ('failed', None, 1) )
		self.assertEqual( self.spent(), 4*4000+1708*5000+25*20000 ) #the call that was answered is still paid for
		self.assertEqual( self.service.ledger.held, 0 )

	def test_an_answer_cut_short_at_the_token_cap( self ):
		model = self.make()
		self.api.stream( events(('text', 'The Labeler stopped at'), stop='max_tokens') )
		turn = model.turn( [], ASK, self.emit )
		self.assertEqual( (turn.kind, turn.cut, len(turn.messages)), ('end', True, 2) )
		#a tool call cut short has no result to follow it, so the turn is shown and not kept
		self.api.stream( events(('text', 'Let me look.'), ('tool', 'stops', '{"target": "fil'), stop='max_tokens') )
		turn = model.turn( [], ASK, self.emit )
		self.assertEqual( (turn.kind, turn.cut, turn.messages), ('end', True, None) )
		self.assertEqual( len(self.service.hub.queries), 1 ) #the list alone:  the tool did not run

	def test_what_is_written_before_a_tools_call_is_no_part_of_the_answer( self ):
		model = self.make()
		self.api.stream( events(('text', 'Need slugs first.'), ('tool', 'plant', {}), stop='tool_use') )
		self.api.stream( events(('text', 'All five are running.')) )
		turn = model.turn( [], ASK, self.emit )
		at = self.events.index( ('tool', {'line': 'Reading the plant'}) )
		written = lambda events: ''.join( data['text'] for name, data in events if name=='delta' )
		self.assertEqual( (written(self.events[:at]), written(self.events[at:])), ('Need slugs first.', 'All five are running.') )
		self.assertEqual( turn.text, 'All five are running.' )

	def test_a_turn_ends_with_what_it_has_at_its_calls( self ):
		model = self.make( turnCalls=2 )
		for _ in range( 2 ):
			self.api.stream( events(('text', 'Looking.'), ('tool', 'plant', {}), stop='tool_use') )
		turn = model.turn( [], ASK, self.emit )
		self.assertEqual( (turn.kind, turn.cut, turn.calls, len(self.api.requests)), ('end', True, 2, 2) )
		self.assertEqual( turn.text, '' )
		self.assertEqual( [ m['role'] for m in turn.messages ], ['user', 'assistant', 'user', 'assistant', 'user'] ) #each call has its result

	def test_a_refusal_the_fallbacks_included( self ):
		model = self.make()
		self.api.stream( events(stop='refusal', details={'type': 'refusal', 'category': 'cyber', 'explanation': None}) )
		turn = model.turn( [], ASK, self.emit )
		self.assertEqual( (turn.kind, turn.messages), ('refused', None) )
		self.api.stream( events(('fallback', 'claude-opus-5-5', 'claude-opus-5'), ('text', 'I can'), stop='refusal', model='claude-opus-5', details={'type': 'refusal', 'category': None}) )
		turn = model.turn( [], ASK, self.emit )
		self.assertEqual( (turn.kind, turn.messages, turn.model), ('refused', None, 'claude-opus-5') )

	def test_an_answer_a_fallback_model_finished( self ):
		model = self.make()
		counts = usage( 100, 50, iterations=[
			{'type': 'message', 'model': None, 'input_tokens': 1000, 'output_tokens': 10, 'cache_read_input_tokens': 0, 'cache_creation_input_tokens': 0},
			{'type': 'fallback_message', 'model': 'claude-sonnet-5-5', 'input_tokens': 1000, 'output_tokens': 40, 'cache_read_input_tokens': 0, 'cache_creation_input_tokens': 0}] )
		self.api.stream( events(('thinking',), ('text', 'The plant'), ('fallback', 'claude-opus-5-5', 'claude-sonnet-5-5'), ('thinking',), ('text', ' is running.'), model='claude-sonnet-5-5', counts=counts) )
		turn = model.turn( [], ASK, self.emit )
		self.assertEqual( (turn.kind, turn.text, turn.model), ('end', 'The plant is running.', 'claude-sonnet-5-5') )
		#sent back without the thinking before the fallback's block, that block where it was
		self.assertEqual( [ block.type for block in turn.messages[1]['content'] ], ['text', 'fallback', 'thinking', 'text'] )
		#each attempt at its own model's price
		self.assertEqual( turn.nanos, (1000*4000+10*20000) + (1000*2000+40*10000) )

	def test_a_call_before_a_fallbacks_block_is_left_out_with_its_result( self ):
		model = self.make()
		self.api.stream( events(('tool', 'plant', {}), ('fallback', 'claude-opus-5-5', 'claude-sonnet-5-5'), ('tool', 'plant', {}), stop='tool_use', model='claude-sonnet-5-5') )
		self.api.stream( events(('text', 'All five are running.')) )
		turn = model.turn( [], ASK, self.emit )
		self.assertEqual( turn.kind, 'end' )
		self.assertEqual( [ block.type for block in turn.messages[1]['content'] ], ['fallback', 'tool_use'] )
		self.assertEqual( [ result['tool_use_id'] for result in turn.messages[2]['content'] ], ['toolu_stub2'] )
		#and an answer the fallback model finished after one is kept
		self.api.stream( events(('tool', 'plant', {}), ('fallback', 'claude-opus-5-5', 'claude-sonnet-5-5'), ('text', 'All five are running.'), model='claude-sonnet-5-5') )
		turn = model.turn( [], ASK, self.emit )
		self.assertEqual( (turn.kind, [ block.type for block in turn.messages[1]['content'] ]), ('end', ['fallback', 'text']) )

	def test_a_spend_limit_the_owner_set_is_budget_until_the_next_month( self ):
		for message in ( 'You have reached your specified workspace API usage limits. You will regain access on 2027-01-01 at 00:00 UTC.',
			'You have reached your specified API usage limits. You will regain access on 2027-01-01 at 00:00 UTC.' ):
			model = self.make()
			self.service.switch.now = lambda: 1796472000 #2026-12-05 12:00 UTC
			self.api.error( 400, 'invalid_request_error', message )
			with self.assertLogs( 'chat', 'ERROR' ):
				turn = model.turn( [], ASK, self.emit )
			self.assertEqual( (turn.kind, len(self.api.requests)), ('budget', 1) )
			self.assertEqual( self.service.status()['why'], 'budget' )
			self.service.switch.now = lambda: 1798761599 #2026-12-31 23:59:59
			self.assertEqual( self.service.off(), 'budget' )
			self.service.switch.now = lambda: 1798761600
			self.assertIsNone( self.service.off() )

	def test_the_tiers_own_cap_is_budget( self ):
		model = self.make()
		for _ in range( 2 ): #it has no retry-after, and the SDK tries a 429 again all the same
			self.api.error( 429, 'rate_limit_error', 'Your organization has reached its monthly spend limit.', 'enforced_spend_limit_reached', {'retry-after-ms': '1'} )
		with self.assertLogs( 'chat', 'ERROR' ):
			turn = model.turn( [], ASK, self.emit )
		self.assertEqual( (turn.kind, self.service.off(), self.api.replies), ('budget', 'budget', []) )

	def test_a_rate_limit_or_an_overload_is_busy_after_one_retry( self ):
		for status, kind in ( (429, 'rate_limit_error'), (529, 'overloaded_error') ):
			model = self.make()
			for _ in range( 2 ):
				self.api.error( status, kind, 'Busy.', headers={'retry-after-ms': '1'} )
			with self.assertLogs( 'chat', 'WARNING' ):
				turn = model.turn( [], ASK, self.emit )
			self.assertEqual( (turn.kind, len(self.api.requests), self.service.off()), ('busy', 2, None) )
		#an error inside a stream comes under its 200
		model = self.make()
		self.api.stream( events(('text', 'The')).split(b'event: content_block_stop')[0]+b'event: error\ndata: {"type":"error","error":{"type":"overloaded_error","message":"Overloaded"}}\n\n' )
		with self.assertLogs( 'chat', 'WARNING' ):
			turn = model.turn( [], ASK, self.emit )
		self.assertEqual( (turn.kind, turn.messages), ('busy', None) )

	def test_a_key_or_an_account_refused_is_off_until_a_restart( self ):
		for status, kind in ( (401, 'authentication_error'), (402, 'billing_error'), (403, 'permission_error') ):
			model = self.make()
			self.api.error( status, kind, 'No.' )
			with self.assertLogs( 'chat', 'ERROR' ) as logged:
				turn = model.turn( [], ASK, self.emit )
			self.assertEqual( (turn.kind, self.service.off(), len(self.api.requests)), ('off', 'off', 1) )
			self.assertNotIn( 'sk-ant', logged.output[0] )
			self.service.switch.now = lambda: time.time()+10*365*86400
			self.assertEqual( self.service.status()['on'], False )

	def test_three_failures_in_a_row_turn_it_off_for_ten_minutes( self ):
		model = self.make()
		at = [ 1000.0 ]
		self.service.switch.now = lambda: at[0]
		def fail():
			self.api.error( 500, 'api_error', 'Internal server error', headers={'x-should-retry': 'false'} )
			with self.assertLogs( 'chat', 'WARNING' ):
				return model.turn( [], ASK, self.emit ).kind
		self.assertEqual( (fail(), fail(), self.service.off()), ('failed', 'failed', None) )
		self.api.stream( events(('text', 'Fine.')) ) #an answer between them starts the count again
		self.assertEqual( model.turn([], ASK, self.emit).kind, 'end' )
		self.assertEqual( (fail(), fail(), self.service.off()), ('failed', 'failed', None) )
		self.assertEqual( (fail(), self.service.off()), ('failed', 'off') )
		at[0] += 599
		self.assertEqual( self.service.off(), 'off' )
		at[0] += 1
		self.assertIsNone( self.service.off() )

	def test_a_400_past_a_first_message_ends_the_conversation_and_is_not_counted( self ):
		model = self.make()
		history = [ {'role': 'user', 'content': ASK}, {'role': 'assistant', 'content': [{'type': 'text', 'text': 'Fine.'}]} ]
		for given, ended, failures in ( (history, True, 0), ([], False, 1) ): #a first message has no history to blame
			self.api.error( 400, 'invalid_request_error', 'prompt is too long: 1000001 tokens > 1000000 maximum' )
			with self.assertLogs( 'chat', 'WARNING' ):
				turn = model.turn( given, ASK, self.emit )
			self.assertEqual( (turn.kind, turn.ended, self.service.switch.failures), ('failed', ended, failures) )

	def test_a_ledger_that_cannot_be_written_releases_each_hold_once( self ):
		model = self.make()
		def full():
			raise OSError( 28, 'No space left on device' )
		self.service.ledger.write = full
		self.api.stream( events(('text', 'Fine.')) )
		with self.assertLogs( 'chat', 'WARNING' ):
			turn = model.turn( [], ASK, self.emit )
		self.assertEqual( (turn.kind, self.service.ledger.held, self.service.switch.failures), ('failed', 0, 1) )
		self.assertEqual( self.spent(), 10*4000+20*20000 ) #counted, though not saved

	def test_an_answer_past_its_time_is_failed( self ):
		model = self.make( answerSeconds=0.3 )
		self.api.stream( events(('text', 'The Labeler stopped at 09:58 for a jam and has not run since.')), pace=0.1 )
		with self.assertLogs( 'chat', 'WARNING' ) as logged:
			turn = model.turn( [], ASK, self.emit )
		self.assertEqual( (turn.kind, turn.messages), ('failed', None) )
		self.assertIn( 'TimeoutError', logged.output[0] )
		self.assertTrue( self.api.left.wait(5) ) #the model's stream was closed
		self.assertEqual( self.spent(), 10*4000+1*20000 ) #what the call is known to have used

	def test_the_ledger_is_asked_before_each_call( self ):
		cap = 2*4096*20000 #the token cap twice, a fallback's attempt beside the model's own
		model = self.make( daySpend=(cap-1)/NANO )
		turn = model.turn( [], ASK, self.emit )
		self.assertEqual( (turn.kind, len(self.api.requests), self.service.status()['why']), ('budget', 0, 'budget') )
		#each call's worst case:  the first's with the question written, the second's with the first's input read again, and its
		#reply and the tool's result written
		model = self.make()
		held, reserve = [], self.service.ledger.reserve
		self.service.ledger.reserve = lambda worst: held.append( worst ) or reserve( worst )
		self.api.stream( fixture('plant-call.sse') )
		self.api.stream( fixture('plant-answer.sse') )
		self.assertEqual( model.turn([], ASK, self.emit).kind, 'end' )
		result = self.api.requests[1]['body']['messages'][2]
		self.assertEqual( held, [cap+tokens(ASK)*5000, cap+1712*4000+(25+tokens(result))*5000] )
		#and the second is not made where it would pass the day's limit
		first = 4*4000+1708*5000+25*20000
		model = self.make( daySpend=(first+held[1]-1)/NANO )
		self.api.stream( fixture('plant-call.sse') )
		turn = model.turn( [], ASK, self.emit )
		self.assertEqual( (turn.kind, turn.messages, len(self.api.requests)), ('budget', None, 1) )
		self.assertEqual( (self.spent(), self.service.ledger.held), (first, 0) )
		model = self.make( daySpend=(first+held[1])/NANO )
		self.api.stream( fixture('plant-call.sse') )
		self.api.stream( fixture('plant-answer.sse') )
		self.assertEqual( model.turn([], ASK, self.emit).kind, 'end' )

	def test_the_visitor_leaving_closes_the_models_stream( self ):
		model = self.make()
		self.api.stream( events(('text', 'The Labeler stopped at 09:58 for a jam and has not run since.')), pace=0.05 )
		def emit( event, data ):
			self.events.append( (event, data) )
			raise Gone()
		turn = model.turn( [], ASK, emit )
		self.assertEqual( (turn.kind, turn.messages, len(self.events)), ('gone', None, 1) )
		self.assertTrue( self.api.left.wait(5) )
		self.assertEqual( (self.spent(), self.service.ledger.held), (10*4000+1*20000, 0) )