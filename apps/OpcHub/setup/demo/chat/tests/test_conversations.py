import datetime, json, os, tempfile, unittest
from conversations import Conversations, Transcripts, addressKey

LIMITS = { 'messageCharacters': 1000, 'conversationMessages': 20, 'conversationTokens': 100000, 'conversationIdleMinutes': 30, 'conversations': 200, 'answersAtOnce': 4, 'addressMessagesPerDay': 60, 'addressRefusalsPerDay': 3 }

class Clock:
	def __init__( self ): self.seconds, self.at = 0, datetime.datetime( 2026, 12, 5, 12, tzinfo=datetime.timezone.utc )
	def monotonic( self ): return self.seconds
	def now( self ): return self.at

class ConversationsTests( unittest.TestCase ):
	def make( self, **limits ):
		self.clock = Clock()
		return Conversations( {**LIMITS, **limits}, self.clock.monotonic, self.clock.now )
	def said( self, held, id=None, address='203.0.113.7', text='hi' ): #a message whose turn ends at once
		conversation, refused = held.enter( id, address, text )
		if conversation:
			held.leave( conversation )
		return conversation, refused
	def refusal( self, held, address ): #a message whose answer the API refused:  whether it reached the cap
		conversation, refused = held.enter( None, address, 'hi' )
		self.assertIsNone( refused )
		return held.leave( conversation, refused=True )

	def test_a_message_too_long_is_length( self ):
		held = self.make()
		self.assertEqual( self.said(held, text='x'*1001), (None, 'length') )
		conversation, refused = self.said( held, text='x'*1000 )
		self.assertIsNone( refused )
		self.assertRegex( conversation.id, r'^[0-9a-f]{32}$' ) #128 bits

	def test_a_conversation_past_its_messages_is_turns( self ):
		held = self.make( conversationMessages=3 )
		first, _ = self.said( held )
		self.assertEqual( held.left(first), 2 )
		for left in ( 1, 0 ):
			self.assertIs( self.said(held, first.id)[0], first )
			self.assertEqual( held.left(first), left )
		self.assertEqual( self.said(held, first.id), (None, 'turns') )
		self.assertIsNone( self.said(held)[1] ) #a new conversation starts another

	def test_a_conversation_past_its_tokens_or_ended_is_turns( self ):
		held = self.make( conversationTokens=1000 )
		first, _ = self.said( held )
		conversation, _ = held.enter( first.id, '203.0.113.7', 'hi' )
		self.assertEqual( (held.left(conversation, 999), held.left(conversation, 1000)), (18, 0) ) #the turn's own, before it leaves
		held.leave( conversation, lastInput=1000 )
		self.assertEqual( self.said(held, first.id), (None, 'turns') )
		#and one whose history the API refused
		second, _ = self.said( held )
		conversation, _ = held.enter( second.id, '203.0.113.7', 'hi' )
		held.leave( conversation, ended=True )
		self.assertEqual( (held.left(second), self.said(held, second.id)), (0, (None, 'turns')) )

	def test_an_address_past_its_day_is_rate( self ):
		held = self.make( addressMessagesPerDay=2 )
		for _ in range( 2 ):
			self.assertIsNone( self.said(held)[1] )
		self.assertEqual( self.said(held), (None, 'rate') )
		self.assertIsNone( self.said(held, address='203.0.113.8')[1] )
		#an IPv6 address is counted by its /64
		for address in ( '2001:db8:1:2::1', '2001:db8:1:2:ffff::9' ):
			self.assertIsNone( self.said(held, address=address)[1] )
		self.assertEqual( self.said(held, address='2001:db8:1:2:aaaa::1'), (None, 'rate') )
		self.assertIsNone( self.said(held, address='2001:db8:1:3::1')[1] )
		#the count is the UTC day's
		self.clock.at += datetime.timedelta( hours=12 )
		self.assertIsNone( self.said(held)[1] )

	def test_an_address_refused_past_its_cap_is_rate( self ):
		held = self.make( addressRefusalsPerDay=2 )
		self.assertEqual( [ self.refusal(held, '2001:db8:1:2::1'), self.refusal(held, '2001:db8:1:2:ffff::9') ], [False, True] ) #by its /64
		self.assertEqual( self.said(held, address='2001:db8:1:2:aaaa::1'), (None, 'rate') )
		self.assertIsNone( self.said(held, address='2001:db8:1:3::1')[1] )
		self.assertFalse( self.refusal(held, '203.0.113.7') )
		self.assertIsNone( self.said(held)[1] )
		#the count is the UTC day's
		self.clock.at += datetime.timedelta( hours=12 )
		self.assertIsNone( self.said(held, address='2001:db8:1:2::1')[1] )
		#and a refusal is the day's its turn ends in
		self.clock.at += datetime.timedelta( hours=23, minutes=59 )
		late, _ = held.enter( None, '203.0.113.7', 'hi' )
		self.clock.at += datetime.timedelta( minutes=2 )
		self.assertEqual( [ held.leave(late, refused=True), self.refusal(held, '203.0.113.7') ], [False, True] )

	def test_an_address_turns_being_written_count_toward_its_refusals( self ): #each may yet be refused, so none passes the cap
		held = self.make( addressRefusalsPerDay=3 )
		turns = [ held.enter(None, '2001:db8:1:2::1', 'hi')[0] for _ in range(3) ]
		self.assertEqual( held.enter(None, '2001:db8:1:2::9', 'hi'), (None, 'busy') ) #by its /64
		self.assertIsNone( self.said(held, address='203.0.113.8')[1] )
		self.assertEqual( [ held.leave(turns[0], refused=True), held.leave(turns[1], refused=True), held.leave(turns[2]) ], [False]*3 )
		#two refused:  one at a time, a turn forgotten while it is written counted still
		last, _ = held.enter( None, '2001:db8:1:2::1', 'hi' )
		self.assertTrue( held.forget(last.id) )
		self.assertEqual( held.enter(None, '2001:db8:1:2::1', 'hi'), (None, 'busy') )
		self.assertTrue( held.leave(last, refused=True) ) #the cap reached and said once, never passed
		self.assertEqual( self.said(held, address='2001:db8:1:2::1'), (None, 'rate') )
		self.assertIsNone( self.said(held, address='203.0.113.8')[1] )

	def test_an_address_key( self ):
		self.assertEqual( addressKey('203.0.113.7'), '203.0.113.7' )
		self.assertEqual( addressKey(' 2001:db8:1:2:3:4:5:6 '), '2001:db8:1:2::' )
		self.assertEqual( addressKey('::ffff:203.0.113.7'), '203.0.113.7' )
		self.assertEqual( addressKey(''), '' )
		self.assertEqual( addressKey('x'*100), 'x'*64 )

	def test_answers_past_those_written_at_once_are_busy( self ):
		held = self.make( answersAtOnce=2 )
		first, second = held.enter( None, 'a', 'hi' )[0], held.enter( None, 'b', 'hi' )[0]
		self.assertEqual( held.enter(None, 'c', 'hi'), (None, 'busy') )
		held.leave( first )
		third, refused = held.enter( None, 'c', 'hi' )
		self.assertIsNone( refused )
		#and a conversation takes one message at a time
		held.leave( third )
		self.assertEqual( held.enter(second.id, 'b', 'again'), (None, 'busy') )
		held.leave( second )
		self.assertIs( held.enter(second.id, 'b', 'again')[0], second )

	def test_a_refused_message_is_not_counted( self ):
		held = self.make( addressMessagesPerDay=2, answersAtOnce=1 )
		busy = held.enter( None, 'a', 'hi' )[0]
		self.assertEqual( held.enter(None, 'b', 'hi'), (None, 'busy') )
		self.assertEqual( held.enter(None, 'b', 'x'*1001), (None, 'length') )
		held.leave( busy )
		for _ in range( 2 ):
			self.assertIsNone( self.said(held, address='b')[1] )

	def test_a_conversation_expires_idle( self ):
		held = self.make()
		first, _ = self.said( held )
		held.leave( held.enter(first.id, 'a', 'more')[0], [{'role': 'user', 'content': 'more'}], 1200 )
		self.assertEqual( (first.messages, first.lastInput), ([{'role': 'user', 'content': 'more'}], 1200) )
		self.clock.seconds = 30*60-1
		self.assertIs( self.said(held, first.id)[0], first ) #which is a use
		self.clock.seconds += 30*60
		again, refused = self.said( held, first.id )
		self.assertIsNone( refused )
		self.assertIsNot( again, first ) #forgotten:  the id starts a new one
		self.assertEqual( (again.messages, again.count), ([], 1) )

	def test_the_one_idle_longest_is_dropped_at_the_most_held( self ):
		held = self.make( conversations=200, addressMessagesPerDay=1000 )
		ids = []
		for n in range( 200 ):
			self.clock.seconds = n
			ids.append( self.said(held)[0].id )
		self.clock.seconds = 200
		self.said( held, ids[0] ) #the oldest is used again
		self.said( held )
		self.assertEqual( len(held.held), 200 )
		self.assertNotIn( ids[1], held.held )
		self.assertIn( ids[0], held.held )

	def test_forget( self ):
		held = self.make()
		first, _ = self.said( held )
		self.assertTrue( held.forget(first.id) )
		self.assertFalse( held.forget(first.id) )
		self.assertIsNot( self.said(held, first.id)[0], first )

class TranscriptsTests( unittest.TestCase ):
	def make( self ):
		directory = tempfile.TemporaryDirectory()
		self.addCleanup( directory.cleanup )
		self.clock = Clock()
		return directory.name

	def test_a_line_has_no_address( self ):
		directory = self.make()
		transcripts = Transcripts( directory, 14, self.clock.now )
		transcripts.write( 'c0ffee', 'Which machines are stopped?', 'The Labeler, for a jam.', ['plant'], 0.014141, 'end' )
		transcripts.write( 'c0ffee', 'Größe?', '', [], 0.0, 'refused' )
		with open( os.path.join(directory, '2026-12-05.jsonl'), encoding='utf-8' ) as f:
			lines = [ json.loads(line) for line in f ]
		self.assertEqual( lines[0], {'time': '2026-12-05T12:00:00Z', 'conversation': 'c0ffee', 'question': 'Which machines are stopped?', 'answer': 'The Labeler, for a jam.', 'tools': ['plant'], 'cost': 0.014141, 'end': 'end'} )
		self.assertEqual( (lines[1]['question'], lines[1]['end']), ('Größe?', 'refused') )
		self.assertEqual( os.stat(os.path.join(directory, '2026-12-05.jsonl')).st_mode&0o777, 0o600 )

	def test_a_file_14_days_old_is_removed( self ): #so that no line is kept past 14 days
		directory = self.make()
		for name in ( '2026-11-21.jsonl', '2026-11-22.jsonl', '2026-12-04.jsonl', 'notes.txt', '2026-13-99.jsonl' ):
			with open( os.path.join(directory, name), 'w' ) as f:
				f.write( '{}\n' )
		transcripts = Transcripts( directory, 14, self.clock.now )
		self.assertEqual( sorted(os.listdir(directory)), ['2026-11-22.jsonl', '2026-12-04.jsonl', '2026-13-99.jsonl', 'notes.txt'] )
		#and as each day turns
		self.clock.at += datetime.timedelta( days=1 )
		transcripts.write( 'c0ffee', 'q', 'a', [], 0.0, 'end' )
		self.assertEqual( sorted(os.listdir(directory)), ['2026-12-04.jsonl', '2026-12-06.jsonl', '2026-13-99.jsonl', 'notes.txt'] )

	def test_a_sweep_as_each_day_turns_though_nothing_is_written( self ):
		directory = self.make()
		self.clock.at = datetime.datetime( 2026, 12, 5, 23, tzinfo=datetime.timezone.utc )
		with open( os.path.join(directory, '2026-11-22.jsonl'), 'w' ) as f:
			f.write( '{}\n' )
		transcripts = Transcripts( directory, 14, self.clock.now )
		slept = []
		class Done( Exception ): pass
		def sleep( seconds ):
			if slept:
				raise Done()
			slept.append( seconds )
			self.clock.at += datetime.timedelta( seconds=seconds )
		with self.assertRaises( Done ):
			transcripts.sweeping( sleep )
		self.assertEqual( (slept, os.listdir(directory)), ([3601.0], []) )