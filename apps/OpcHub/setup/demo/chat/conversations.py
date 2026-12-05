# The chat service's conversations (docs/chat/spec.md *Limits*, *Privacy*;  plan.md Phase 1, *The rest*):  each held in memory
# as the messages the API returned, the caps on a message, a conversation, an address and the answers written at once, and the
# transcripts, a line a turn in a file a UTC day, with no address, kept 14 days.
import datetime, ipaddress, json, logging, os, re, secrets, threading, time

log = logging.getLogger( 'chat' )
UTC = datetime.timezone.utc

#What a message is counted against:  the address, an IPv6 one by its /64.
def addressKey( address ):
	try:
		ip = ipaddress.ip_address( (address or '').strip() )
	except ValueError:
		return ( address or '' ).strip()[:64]
	if ip.version==6 and ip.ipv4_mapped:
		ip = ip.ipv4_mapped
	return str( ip ) if ip.version==4 else str( ipaddress.ip_network((ip, 64), strict=False).network_address )

class Conversation:
	def __init__( self, now ):
		self.id = secrets.token_hex( 16 )
		self.messages = [] #as the API returned them, and as the next request sends them
		self.count = 0 #the visitor's messages
		self.lastInput = 0 #the tokens its last call read, for the next call's worst case
		self.ended = False #the API refused its history
		self.used, self.busy = now, False
		self.key = None #its turn's address, as addressKey has it

class Conversations:
	#limits: chat.json's.  clock: seconds that only go forward.  now: the UTC time, whose day the addresses are counted by.
	def __init__( self, limits, clock=time.monotonic, now=None ):
		self.limits, self.clock = limits, clock
		self.now = now or ( lambda: datetime.datetime.now(UTC) )
		self.lock = threading.Lock()
		self.held, self.writing = {}, 0
		self.answering = {} #by address, its turns being written, whatever the day
		self.day, self.addresses, self.refusals = None, {}, {}

	def today( self ): #under the lock:  an address's counts are a UTC day's
		if ( day := self.now().strftime('%Y-%m-%d') )!=self.day:
			self.day, self.addresses, self.refusals = day, {}, {}
	def expire( self ): #under the lock
		idle = self.clock()-self.limits['conversationIdleMinutes']*60
		for id in [ id for id, c in self.held.items() if c.used<=idle and not c.busy ]:
			del self.held[id]
	#A visitor's message, against every cap:  the conversation it belongs to, new where the id is none the service holds, and
	#None;  or None and the kind of the cap that refused it.  A conversation that comes back is busy until `leave`.
	def enter( self, id, address, text ):
		with self.lock:
			if len( text )>self.limits['messageCharacters']:
				return None, 'length'
			self.today()
			key = addressKey( address )
			if self.addresses.get( key, 0 )>=self.limits['addressMessagesPerDay'] or self.refusals.get( key, 0 )>=self.limits['addressRefusalsPerDay']:
				return None, 'rate'
			self.expire()
			conversation = self.held.get( id ) if isinstance( id, str ) else None
			if conversation and not self.left( conversation ):
				return None, 'turns'
			#each of an address's turns being written may yet be refused, so counts toward its refusals' cap until it ends
			if self.writing>=self.limits['answersAtOnce'] or ( conversation and conversation.busy ) or self.refusals.get( key, 0 )+self.answering.get( key, 0 )>=self.limits['addressRefusalsPerDay']:
				return None, 'busy'
			if conversation is None:
				others = [ c for c in self.held.values() if not c.busy ]
				if len( self.held )>=self.limits['conversations'] and others:
					del self.held[min( others, key=lambda c: c.used ).id]
				conversation = Conversation( self.clock() )
				self.held[conversation.id] = conversation
			self.addresses[key] = self.addresses.get( key, 0 )+1
			conversation.count += 1
			conversation.used, conversation.busy, conversation.key = self.clock(), True, key
			self.writing += 1
			self.answering[key] = self.answering.get( key, 0 )+1
			return conversation, None
	#The turn is over.  `messages`: what it adds, where it ended cleanly.  `ended`: the API refused the conversation's history.
	#`refused`: the API refused its answer, the fallback's too:  at `addressRefusalsPerDay` in a UTC day the address is refused the
	#rest of it, `rate`, as Anthropic asks of a site whose users break its usage policy again and again.  An answer the fallback
	#gave in place of a refusal is no refusal.  Whether this one reached the cap.
	def leave( self, conversation, messages=None, lastInput=None, ended=False, refused=False ):
		with self.lock:
			if messages:
				conversation.messages.extend( messages )
			if lastInput is not None:
				conversation.lastInput = lastInput
			conversation.ended = conversation.ended or ended
			conversation.used, conversation.busy = self.clock(), False
			self.writing -= 1
			key = conversation.key
			if ( answering := self.answering[key]-1 ):
				self.answering[key] = answering
			else:
				del self.answering[key]
			if not refused:
				return False
			self.today()
			self.refusals[key] = self.refusals.get( key, 0 )+1
			return self.refusals[key]==self.limits['addressRefusalsPerDay']
	#The messages a conversation has left:  none once the API refused its history, or once its last call read `conversationTokens`,
	#which keeps it inside the context window and bounds what its next call can cost.  `lastInput`: the turn's, not yet left.
	def left( self, conversation, lastInput=None ):
		if conversation.ended or ( conversation.lastInput if lastInput is None else lastInput )>=self.limits['conversationTokens']:
			return 0
		return max( 0, self.limits['conversationMessages']-conversation.count )
	def forget( self, id ):
		with self.lock:
			return self.held.pop( id, None ) is not None

class Transcripts:
	def __init__( self, directory, days, now=None ):
		self.directory, self.days = directory, days
		self.now = now or ( lambda: datetime.datetime.now(UTC) )
		self.lock, self.day = threading.Lock(), None
		os.makedirs( directory, mode=0o700, exist_ok=True )
		self.sweep()
	def sweep( self ): #the files of days `days` or more before today, so that no line is kept past `days` days
		self.day = self.now().date()
		for name in os.listdir( self.directory ):
			if found := re.fullmatch( r'(\d{4}-\d{2}-\d{2})\.jsonl', name ):
				try: day = datetime.date.fromisoformat( found[1] )
				except ValueError: continue
				if ( self.day-day ).days>=self.days:
					os.remove( os.path.join(self.directory, name) )
	#A sweep as each UTC day turns, whether a turn is written that day or not, for the service's life:  its thread's body.
	def sweeping( self, sleep=time.sleep ):
		while True:
			now = self.now()
			sleep( (datetime.datetime.combine(now.date()+datetime.timedelta(days=1), datetime.time(), UTC)-now).total_seconds()+1 )
			try:
				with self.lock:
					self.sweep()
			except OSError as e:
				log.error( f'the transcripts were not swept:  {e}' )
	#A turn's line.  It has no address, and nothing the visitor's address can be told from.
	def write( self, conversation, question, answer, tools, cost, end ):
		now = self.now()
		line = json.dumps( {'time': now.strftime('%Y-%m-%dT%H:%M:%SZ'), 'conversation': conversation, 'question': question, 'answer': answer, 'tools': tools, 'cost': cost, 'end': end}, ensure_ascii=False )
		with self.lock:
			if now.date()!=self.day:
				self.sweep()
			with open( os.open(os.path.join(self.directory, f'{now:%Y-%m-%d}.jsonl'), os.O_WRONLY|os.O_APPEND|os.O_CREAT, 0o600), 'a', encoding='utf-8' ) as f:
				f.write( line+'\n' )