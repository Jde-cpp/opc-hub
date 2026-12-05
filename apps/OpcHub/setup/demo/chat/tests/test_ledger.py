import datetime, json, os, tempfile, unittest
from ledger import Ledger, NANO

PRICES = { 'claude-opus-5-5': {'input': 4, 'cacheWrite5m': 5, 'cacheWrite1h': 8, 'cacheRead': 0.2, 'output': 20},
	'claude-haiku-5-5': {'input': 0.1, 'cacheWrite5m': 0.125, 'cacheWrite1h': 0.2, 'cacheRead': 0.01, 'output': 0.5} }
OPUS = 'claude-opus-5-5'

class Clock:
	def __init__( self, *at ): self.at = datetime.datetime( *at, tzinfo=datetime.timezone.utc )
	def __call__( self ): return self.at

class LedgerTests( unittest.TestCase ):
	def make( self, clock=None, day=10, month=100 ):
		directory = tempfile.TemporaryDirectory()
		self.addCleanup( directory.cleanup )
		clock = clock or Clock( 2026, 12, 5, 12 )
		return Ledger( os.path.join(directory.name, 'ledger.json'), PRICES, day, month, clock ), clock

	def test_each_kind_of_token_at_its_price( self ):
		ledger, _ = self.make()
		million = 1_000_000
		for usage, dollars in (
			({'input_tokens': million}, 4), ({'output_tokens': million}, 20), ({'cache_read_input_tokens': million}, 0.2),
			({'cache_creation_input_tokens': million, 'cache_creation': {'ephemeral_5m_input_tokens': million, 'ephemeral_1h_input_tokens': 0}}, 5),
			({'cache_creation_input_tokens': million, 'cache_creation': {'ephemeral_5m_input_tokens': 0, 'ephemeral_1h_input_tokens': million}}, 8),
			({'cache_creation_input_tokens': million}, 5) ): #no lifetimes:  the five minutes'
			self.assertEqual( ledger.price(OPUS, usage), round(dollars*NANO), usage )
		#the spike's first call:  4 read, 1,708 written to the cache, 25 written
		self.assertEqual( ledger.price(OPUS, {'input_tokens': 4, 'cache_creation_input_tokens': 1708, 'cache_read_input_tokens': 0, 'output_tokens': 25, 'cache_creation': {'ephemeral_5m_input_tokens': 1708, 'ephemeral_1h_input_tokens': 0}}), 4*4000+1708*5000+25*20000 )
		self.assertEqual( ledger.price('claude-haiku-5-5', {'cache_read_input_tokens': 3}), 30 )

	def test_each_attempt_is_priced_at_its_own_model( self ):
		ledger, _ = self.make()
		usage = { 'input_tokens': 100, 'output_tokens': 100, 'iterations': [
			{'type': 'message', 'model': None, 'input_tokens': 1000, 'output_tokens': 10, 'cache_read_input_tokens': 0, 'cache_creation_input_tokens': 0},
			{'type': 'fallback_message', 'model': 'claude-haiku-5-5', 'input_tokens': 1000, 'output_tokens': 100, 'cache_read_input_tokens': 0, 'cache_creation_input_tokens': 0} ] }
		self.assertEqual( ledger.price(OPUS, usage), 1000*4000+10*20000 + 1000*100+100*500 )

	def test_a_model_with_no_row_is_priced_at_the_dearest( self ):
		ledger, _ = self.make()
		with self.assertLogs( 'chat', 'WARNING' ) as logged:
			self.assertEqual( ledger.price('claude-opus-4-8', {'input_tokens': 10, 'output_tokens': 10}), 10*4000+10*20000 )
		self.assertIn( 'claude-opus-4-8', logged.output[0] )

	def test_the_day_and_the_month_turn( self ):
		ledger, clock = self.make()
		ledger.settle( 0, 3*NANO )
		self.assertEqual( ledger.totals(), ('2026-12-05', 3*NANO, '2026-12', 3*NANO) )
		clock.at = datetime.datetime( 2026, 12, 6, 0, 0, 1, tzinfo=datetime.timezone.utc )
		self.assertEqual( ledger.totals(), ('2026-12-06', 0, '2026-12', 3*NANO) )
		ledger.settle( 0, NANO )
		clock.at = datetime.datetime( 2027, 1, 1, 0, 0, 1, tzinfo=datetime.timezone.utc )
		self.assertEqual( ledger.totals(), ('2027-01-01', 0, '2027-01', 0) )

	def test_a_call_whose_worst_case_would_pass_a_limit_is_refused( self ):
		ledger, clock = self.make( day=1, month=2 )
		worst = ledger.worst( OPUS, 10_000, 4096 )
		self.assertEqual( worst, 4096*20000+10_000*4000 )
		ledger.settle( 0, NANO-worst )
		self.assertTrue( ledger.reserve(worst) ) #to the limit, not past it
		self.assertFalse( ledger.reserve(1) ) #a call in flight is counted
		ledger.settle( worst, 1000 )
		self.assertFalse( ledger.reserve(worst) )
		self.assertTrue( ledger.spent(worst) )
		#the next day has the day's room again
		clock.at += datetime.timedelta( days=1 )
		self.assertTrue( ledger.reserve(worst) )
		ledger.settle( worst, NANO-worst )
		#and the day after it the month's is the less
		clock.at += datetime.timedelta( days=1 )
		self.assertTrue( ledger.reserve(worst) )
		ledger.settle( worst, worst )
		self.assertEqual( ledger.totals(), ('2026-12-07', worst, '2026-12', 2*NANO-worst+1000) )
		self.assertFalse( ledger.reserve(worst) )
		self.assertTrue( ledger.reserve(worst-1000) )

	def test_the_file_survives_a_restart( self ):
		ledger, clock = self.make()
		ledger.settle( 0, 21_598_600 )
		again = Ledger( ledger.path, PRICES, 10, 100, clock )
		self.assertEqual( again.totals(), ('2026-12-05', 21_598_600, '2026-12', 21_598_600) )
		self.assertEqual( again.spend(), '2026-12-05  $0.0216 of $10.0000\n2026-12     $0.0216 of $100.0000' )
		with open( ledger.path ) as f:
			self.assertEqual( json.load(f), {'day': '2026-12-05', 'dayNanos': 21_598_600, 'month': '2026-12', 'monthNanos': 21_598_600} )
		self.assertEqual( os.listdir(os.path.dirname(ledger.path)), ['ledger.json'] )

	def test_an_unreadable_file_opens_no_budget( self ):
		ledger, clock = self.make()
		with open( ledger.path, 'w' ) as f:
			f.write( '{"day":' )
		with self.assertLogs( 'chat', 'ERROR' ):
			again = Ledger( ledger.path, PRICES, 10, 100, clock )
		self.assertFalse( again.reserve(1) )