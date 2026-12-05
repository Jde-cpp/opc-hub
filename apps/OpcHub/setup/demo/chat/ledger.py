# The chat service's ledger (docs/chat/spec.md *The ledger*, plan.md Phase 1):  what the model's calls cost, by the UTC day and
# month, kept in a file so a restart keeps it.  It is the service's estimate, there to stop early;  the Console's cost page is
# the bill.  Amounts are whole nanodollars:  a price per million tokens is a thousand of them a token, so the sums are exact.
import datetime, json, logging, os, threading

log = logging.getLogger( 'chat' )
NANO = 1_000_000_000

def dollars( nanos ): return f'${nanos/NANO:,.4f}'

class Ledger:
	#prices: chat.json's, { model: { input, cacheWrite5m, cacheWrite1h, cacheRead, output } } in dollars per million tokens;  the limits in dollars
	def __init__( self, path, prices, dayLimit, monthLimit, now=None ):
		self.path = path
		self.rates = { model: {kind: round(price*1000) for kind, price in row.items()} for model, row in prices.items() }
		self.dearest = max( self.rates.values(), key=lambda row: row['output'] )
		self.dayLimit, self.monthLimit = round( dayLimit*NANO ), round( monthLimit*NANO )
		self.now = now or ( lambda: datetime.datetime.now(datetime.timezone.utc) )
		self.lock = threading.Lock()
		self.day, self.month, self.dayNanos, self.monthNanos, self.held = '', '', 0, 0, 0
		try:
			with open( path ) as f:
				kept = json.load( f )
			self.day, self.month, self.dayNanos, self.monthNanos = str( kept['day'] ), str( kept['month'] ), int( kept['dayNanos'] ), int( kept['monthNanos'] )
		except FileNotFoundError:
			pass
		except (OSError, ValueError, KeyError, TypeError) as e:
			#an unreadable ledger must not open the budget again:  the month reads as spent until the file is removed, or the month turns
			log.error( f'the ledger at {path} is unreadable, {e}:  the assistant is off until it is removed, or the month turns' )
			self.day, self.month = self.today()
			self.dayNanos, self.monthNanos = self.dayLimit, self.monthLimit

	def today( self ):
		now = self.now()
		return now.strftime( '%Y-%m-%d' ), now.strftime( '%Y-%m' )
	def turn( self ): #the day and the month as they turn, under the lock
		day, month = self.today()
		if day!=self.day:
			self.day, self.dayNanos = day, 0
		if month!=self.month:
			self.month, self.monthNanos = month, 0

	def row( self, model ):
		if model not in self.rates:
			log.warning( f"no price for the model '{model}':  priced at the dearest row" )
		return self.rates.get( model, self.dearest )
	@staticmethod
	def cost( row, usage ):
		writes = usage.get( 'cache_creation' ) or {}
		if writes.get( 'ephemeral_5m_input_tokens' ) is None and writes.get( 'ephemeral_1h_input_tokens' ) is None:
			writes = { 'ephemeral_5m_input_tokens': usage.get('cache_creation_input_tokens') } #no lifetimes given:  the default's
		return ( (usage.get('input_tokens') or 0)*row['input'] + (writes.get('ephemeral_5m_input_tokens') or 0)*row['cacheWrite5m']
			+ (writes.get('ephemeral_1h_input_tokens') or 0)*row['cacheWrite1h'] + (usage.get('cache_read_input_tokens') or 0)*row['cacheRead']
			+ (usage.get('output_tokens') or 0)*row['output'] )
	#A response's cost from its usage, a dict.  `iterations` has an entry for each attempt, a fallback's with its own model, and is
	#what is billed;  the top-level counts are the last attempt's alone.
	def price( self, model, usage ):
		attempts = usage.get( 'iterations' ) or [ usage ]
		return sum( self.cost(self.row(attempt.get('model') or model), attempt) for attempt in attempts )
	#A call's worst case:  `cap` tokens written, the conversation's last input read again at the full price, and `added`, the
	#tokens the turn has added since, written to the cache.
	def worst( self, model, lastInput, cap, added=0 ):
		row = self.row( model )
		return cap*row['output'] + lastInput*row['input'] + added*row['cacheWrite5m']

	#Whether a call of that worst case fits under both limits with the calls in flight, and if so holds it until `settle`.
	def reserve( self, worst ):
		with self.lock:
			self.turn()
			if self.dayNanos+self.held+worst>self.dayLimit or self.monthNanos+self.held+worst>self.monthLimit:
				return False
			self.held += worst
			return True
	def settle( self, worst, nanos ): #the call's cost in place of what was held for it
		with self.lock:
			self.turn()
			self.held -= worst
			self.dayNanos += nanos
			self.monthNanos += nanos
			self.write()
	def spent( self, worst ): #whether no call of that worst case would be let through now
		with self.lock:
			self.turn()
			return self.dayNanos+worst>self.dayLimit or self.monthNanos+worst>self.monthLimit
	def totals( self ):
		with self.lock:
			self.turn()
			return self.day, self.dayNanos, self.month, self.monthNanos

	def write( self ): #whole, and renamed into place
		temp = self.path+'.tmp'
		with open( temp, 'w' ) as f:
			json.dump( {'day': self.day, 'dayNanos': self.dayNanos, 'month': self.month, 'monthNanos': self.monthNanos}, f )
			f.flush()
			os.fsync( f.fileno() )
		os.replace( temp, self.path )

	def spend( self ): #--spend's two lines
		day, dayNanos, month, monthNanos = self.totals()
		return f'{day}  {dollars(dayNanos)} of {dollars(self.dayLimit)}\n{month}     {dollars(monthNanos)} of {dollars(self.monthLimit)}'