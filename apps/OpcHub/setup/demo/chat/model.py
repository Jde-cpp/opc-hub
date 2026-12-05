# The chat service's model (docs/chat/spec.md *The model's request*;  plan.md Phase 1, *The spike* and *A turn*):  the one module
# that imports Anthropic's SDK.  The client, the four reads of plant.py and help.py's page as typed tools, a turn's loop on the
# SDK's streaming tool runner, and the API's errors as the wire's kinds.
# The spike of 2026-12-05, on anthropic 2.17.0, settled the runner's three points.  It sends output_config, the system block's
# cache_control and `fallbacks` with its beta as given.  A turn's messages are read back from it, thinking blocks included:
# each reply as it came, and the tool results the runner made for it.  And the loop's body runs between two of its calls, with
# nothing yet sent for the next, which is where the ledger is asked.  `thread=False` has it send the whole history on each
# call, as the service holds it:  its default keeps the conversation at Anthropic.
import datetime, json, logging, threading, time
from typing import Literal
import anthropic
from anthropic import beta_tool
from anthropic.lib.tools import ToolError
from plant import Refused

log = logging.getLogger( 'chat' )
FALLBACK = 'server-side-fallback-2026-07-01'
READ = 30 #a stream silent this long has stalled:  it ends soon past the answer's time, not that time again past it
Range = Literal['shift', 'today', 'yesterday', 'week']

#A value's tokens, safely over:  two characters a token, where JSON's digits and punctuation run nearer three.
def tokens( value ): return len( json.dumps(value, ensure_ascii=False, default=str) )//2

class Gone( Exception ): pass #the visitor left:  a write to the page failed

#Whether the assistant is on, as the API's errors leave it (plan.md Phase 1, the errors' table).
class Switch:
	def __init__( self, now=time.time ):
		self.now, self.lock = now, threading.Lock()
		self.until, self.why, self.failures = 0, None, 0
	def off( self ): #None while it is on, else `off` or `budget`
		with self.lock:
			return self.why if self.now()<self.until else None
	def budget( self ): #a spend limit at Anthropic:  off until the next UTC month
		now = datetime.datetime.fromtimestamp( self.now(), datetime.timezone.utc )
		with self.lock:
			self.until, self.why = datetime.datetime( now.year+now.month//12, now.month%12+1, 1, tzinfo=datetime.timezone.utc ).timestamp(), 'budget'
	def stop( self ): #the key or the account refused:  off until the unit restarts
		with self.lock:
			self.until, self.why = float( 'inf' ), 'off'
	def failed( self ): #three in a row turn it off for ten minutes
		with self.lock:
			self.failures += 1
			if self.failures>=3:
				self.failures = 0
				if self.now()>=self.until:
					self.until, self.why = self.now()+600, 'off'
					log.error( 'three turns in a row failed:  the assistant is off for ten minutes' )
	def answered( self ):
		with self.lock:
			self.failures = 0

#The four reads and the help's page as the model calls them.  The SDK holds each input to its types, and plant.py and help.py
#check it again before use.
def tools( plant, pages ):
	def read( reader, *given ):
		try:
			return reader( *given )
		except Refused as e:
			raise ToolError( str(e) )
		except Exception:
			log.exception( 'a read of the plant failed' )
			raise ToolError( 'The read failed.' )

	@beta_tool( name='plant', eager_input_streaming=True )
	def now() -> str:
		"""The plant right now:  its local time, the shift that is running and the figures so far in it, and every line and machine with its slug, its state and since when, the stop in progress and its reason, and the route of its page.  A machine's count may have a decimal:  one that straddles the shift's start is shared out.  Call it for any question about what is happening now, such as which machines are running or stopped, and first whenever you need a machine's or a line's slug for another tool."""
		return read( plant.plant )

	@beta_tool( eager_input_streaming=True )
	def figures( target: str, range: Range = 'shift', start: str = '', end: str = '', by: Literal['whole', 'shift', 'day'] = 'whole' ) -> str:
		"""Availability, performance, quality and OEE for one machine or one line over a range of time, with the minutes behind them and, for a machine, its good and rejected counts, which may have a decimal where a count straddles the range's edge and is shared out.  A line's minutes are its machines' added together.  `excludedMinutes`, stops coded Excluded such as No orders, and `unknownMinutes`, time the signals were not read, are given only when there are any, and neither is in the planned time.  Call it for a question about how a machine or a line performed over a shift, a day, a week, or between two times.

		Args:
			target: The slug of a machine or a line, as `plant` lists them.
			range: A named range:  `shift` is the running shift so far, `today` and `yesterday` are the plant's production days, `week` is the week so far.  It is ignored when `start` and `end` are given.
			start: An ISO 8601 time, such as 2026-12-05T06:00:00-05:00;  one with no offset is the plant's local time.  Give it with `end`, at most 31 days apart, and not in the future.
			end: An ISO 8601 time, as `start`.
			by: `whole` for one figure over the range, `shift` or `day` for one for each shift or each day in it.
		"""
		return read( plant.figures, target, range, start, end, by )

	@beta_tool( eager_input_streaming=True )
	def stops( target: str, range: Range = 'shift', start: str = '', end: str = '' ) -> str:
		"""The stops of one machine, or of every machine of one line, in a range of time, newest first:  each with its machine, its start, its length in minutes and its reason.  It answers the newest fifty and says whether there are more.  Call it for a question about when, how often or why something stopped.

		Args:
			target: The slug of a machine or a line, as `plant` lists them.
			range: A named range:  `shift` is the running shift so far, `today` and `yesterday` are the plant's production days, `week` is the week so far.  It is ignored when `start` and `end` are given.
			start: An ISO 8601 time, such as 2026-12-05T06:00:00-05:00;  one with no offset is the plant's local time.  Give it with `end`, at most 31 days apart, and not in the future.
			end: An ISO 8601 time, as `start`.
		"""
		return read( plant.stops, target, range, start, end )

	@beta_tool( eager_input_streaming=True )
	def losses( target: str, range: Range = 'shift', start: str = '', end: str = '' ) -> str:
		"""The time one machine or one line lost in a range of time, by reason, longest first, with the number of stops behind each.  Call it for a question about what cost the most time.

		Args:
			target: The slug of a machine or a line, as `plant` lists them.
			range: A named range:  `shift` is the running shift so far, `today` and `yesterday` are the plant's production days, `week` is the week so far.  It is ignored when `start` and `end` are given.
			start: An ISO 8601 time, such as 2026-12-05T06:00:00-05:00;  one with no offset is the plant's local time.  Give it with `end`, at most 31 days apart, and not in the future.
			end: An ISO 8601 time, as `start`.
		"""
		return read( plant.losses, target, range, start, end )

	@beta_tool( name='help', eager_input_streaming=True )
	def page( topic: str ) -> str:
		"""One page of the product's help, whole, by its topic id.  Call it before you answer a question about the product that the pages in your instructions do not cover, with the id of the listed topic whose line fits the question.  An id that is no topic's answers the list of topics.

		Args:
			topic: A topic id as the list in your instructions gives it, such as gateways/flows.
		"""
		return read( pages.read, topic )

	return [ now, figures, stops, losses, page ]

#A reply as the next request sends it back:  as it came, but for one a fallback model finished, where the API takes the blocks
#before the last `fallback` block without their thinking and tool calls, that block kept where it was.
def echo( message ):
	content = list( message.content )
	boundary = max( (i for i, block in enumerate(content) if block.type=='fallback'), default=None )
	if boundary is not None:
		content = [ block for i, block in enumerate(content) if i>=boundary or block.type not in ('thinking', 'redacted_thinking', 'tool_use') ]
	return { 'role': 'assistant', 'content': content }

class Turn:
	def __init__( self ):
		self.kind, self.cut = 'failed', False #the wire's: end, refused, budget, busy, off or failed;  and `gone`, the visitor having left
		self.messages = None #what it adds to the conversation, where it ended cleanly
		self.ended = False #the API refused the conversation's history, so nothing more can be sent on it
		self.text, self.tools = '', []
		self.nanos, self.calls, self.model, self.lastInput = 0, 0, None, None
		self.tokens = { 'input': 0, 'cacheWrite': 0, 'cacheRead': 0, 'output': 0 }

class Model:
	#settings: chat.json's.  pages: help.py's Help, whose system text is the same bytes on every call.  api: the API's address,
	#for the suite.
	def __init__( self, settings, key, pages, plant, ledger, switch, api=None ):
		limits = settings['limits']
		self.name, self.effort = settings['model'], settings['effort']
		self.cap, self.calls, self.seconds = limits['callTokens'], limits['turnCalls'], limits['answerSeconds']
		self.system = [ {'type': 'text', 'text': pages.system(), 'cache_control': {'type': 'ephemeral'}} ]
		self.plant, self.pages, self.ledger, self.switch = plant, pages, ledger, switch
		self.tools = tools( plant, pages )
		self.client = anthropic.Anthropic( api_key=key, base_url=api, max_retries=1, timeout=anthropic.Timeout(READ, connect=10) )

	#What the panel shows while a tool reads.
	def line( self, tool, given ): return self.pages.line( given ) if tool=='help' else self.plant.line( tool, given )
	#A call's worst case:  the token cap written twice, the model's own attempt and a fallback's, the conversation's last input
	#read again, and `added`, the tokens the turn has added since, written to the cache.
	def worst( self, lastInput, added=0 ):
		return self.ledger.worst( self.name, lastInput, 2*self.cap, added )

	#A call's cost into the ledger in place of what was held for it, from the reply or what there is of one.
	def settle( self, y, held, message ):
		usage = message.usage.to_dict() if message is not None else {}
		nanos = self.ledger.price( self.name, usage )
		self.ledger.settle( held, nanos )
		y.nanos += nanos
		if message is not None:
			y.model = message.model
			for name, key in ( ('input', 'input_tokens'), ('cacheWrite', 'cache_creation_input_tokens'), ('cacheRead', 'cache_read_input_tokens'), ('output', 'output_tokens') ):
				y.tokens[name] += usage.get( key ) or 0
			y.lastInput = sum( usage.get(key) or 0 for key in ('input_tokens', 'cache_creation_input_tokens', 'cache_read_input_tokens') )

	#One turn:  the visitor's message, `content`, after `history`, until the model answers.  `emit( event, data )` sends the
	#page a `delta` or a `tool` event, and raises Gone when the visitor has left.  `lastInput`: the tokens the conversation's
	#last call read.  `user`:  each call's metadata.user_id, an opaque id Anthropic may use to detect abuse.
	def turn( self, history, content, emit, lastInput=0, user=None ):
		y, added = Turn(), [ {'role': 'user', 'content': content} ]
		deadline = time.monotonic()+self.seconds
		held = self.worst( lastInput, tokens(content) )
		if not self.ledger.reserve( held ):
			y.kind = 'budget'
			return y
		runner = None
		try:
			runner = self.client.beta.messages.tool_runner( model=self.name, max_tokens=self.cap, max_iterations=self.calls, stream=True, thread=False,
				system=self.system, cache_control={'type': 'ephemeral'}, output_config={'effort': self.effort}, fallbacks='default', betas=[FALLBACK],
				tools=self.tools, messages=[*history, *added], **({'metadata': {'user_id': user}} if user else {}) )
			for stream in runner:
				try:
					for event in stream:
						if time.monotonic()>deadline:
							raise TimeoutError( f'{self.seconds} s passed' )
						if event.type=='text':
							y.text += event.text
							emit( 'delta', {'text': event.text} )
						elif event.type=='content_block_stop' and event.content_block.type=='tool_use':
							y.tools.append( event.content_block.name )
							y.text = '' #what was written before a tool's call is no part of the answer:  the panel takes it off at the `tool` event
							emit( 'tool', {'line': self.line(event.content_block.name, event.content_block.input)} )
					message = stream.get_final_message()
				except BaseException: #what the call is known to have used:  its input, and the output as last counted
					try: partial = stream.current_message_snapshot
					except Exception: partial = None
					releasing, held = held, 0 #released once, though the ledger's write fails
					self.settle( y, releasing, partial )
					raise
				releasing, held = held, 0
				self.settle( y, releasing, message )
				y.calls += 1
				reply = echo( message )
				added.append( reply )
				calls = { block.id for block in reply['content'] if block.type=='tool_use' }
				if message.stop_reason=='refusal':
					y.kind = 'refused'
					break
				if message.stop_reason!='tool_use': #the answer, whole or cut short at the token cap
					y.kind, y.cut = 'end', message.stop_reason!='end_turn'
					if not calls: #a tool call cut short has no result to follow it
						y.messages = added
					break
				results = runner.generate_tool_call_response()
				if results is None:
					raise ValueError( 'a tool call with no result' )
				#the runner answers every call of the reply, those `echo` left out before a fallback's block among them
				results = { **results, 'content': [ result for result in results['content'] if result['tool_use_id'] in calls ] }
				added.append( results )
				if y.calls>=self.calls: #the turn ends with what it has
					y.kind, y.cut, y.messages = 'end', True, added
					break
				if time.monotonic()>deadline:
					raise TimeoutError( f'{self.seconds} s passed' )
				worst = self.worst( y.lastInput or 0, (message.usage.output_tokens or 0)+tokens(results) )
				if not self.ledger.reserve( worst ):
					y.kind = 'budget'
					break
				held = worst
		except Gone:
			y.kind = 'gone'
		except anthropic.BadRequestError as e: #a spend limit the owner set, the organization's or the workspace's, is a 400
			y.kind = 'budget' if ( e.api_message or '' ).startswith( 'You have reached your specified' ) else 'failed'
			#any other, after a first message, may be the conversation's own history, past the context window or otherwise:  the
			#conversation ends, and the switch is not told, so one visitor's conversation cannot turn it off for the rest
			y.ended = y.kind=='failed' and bool( history )
			self.said( y, e )
		except anthropic.RateLimitError as e: #the usage tier's own monthly cap is a 429 with a code and no retry-after
			y.kind = 'budget' if e.error_code=='enforced_spend_limit_reached' else 'busy'
			self.said( y, e )
		except anthropic.OverloadedError as e:
			y.kind = 'busy'
			self.said( y, e )
		except ( anthropic.AuthenticationError, anthropic.PaymentRequiredError, anthropic.PermissionDeniedError ) as e:
			y.kind = 'off'
			self.said( y, e )
		except anthropic.APIStatusError as e: #an error inside a stream comes under the response's own 200
			y.kind = 'busy' if e.type in ( 'overloaded_error', 'rate_limit_error' ) else 'failed'
			self.said( y, e )
		except Exception as e: #no connection, the time passing, a tool's input that is no json, or anything else
			y.kind = 'failed'
			log.warning( f'a turn failed:  {type(e).__name__}: {e}' )
		finally:
			if held:
				self.ledger.settle( held, 0 )
			if runner is not None:
				runner.close()
		if y.kind=='failed':
			if not y.ended:
				self.switch.failed()
		elif y.kind!='gone':
			self.switch.answered()
		return y

	def said( self, y, e ):
		what = f'{e.status_code} {e.type or ""} {e.error_code or ""}: {e.api_message or ""}'
		if y.kind=='off':
			self.switch.stop()
			log.error( f'the API refused the key or the account, {what}:  the assistant is off until the service restarts' )
		elif y.kind=='budget':
			self.switch.budget()
			log.error( f"a spend limit at Anthropic is reached, {what}:  the assistant is off until the next UTC month" )
		else:
			log.warning( f'the API answered {what}' )