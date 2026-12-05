#!/usr/bin/env python3
# The public demo's chat service (docs/chat/spec.md;  plan.md Phase 1):  the assistant's half on the box.  It holds the API key,
# runs each conversation on the Claude API, and reads the plant from the hub on loopback as a guest.  Its modules beside it:
# conversations.py, the caps and the transcripts;  ledger.py, the spend;  plant.py, the hub's client and the four reads;
# help.py, the help's pages and the system text, which is chat-prompt.md with three of them;  model.py, the one that imports
# Anthropic's SDK, which is the only package here outside the standard library.  eval/ holds the eval, run by hand.
#   chat.py (--socket <path> | --port <n>) [--settings <file>] [--state <dir>] [--key <file>] [--repo <dir>]
#     --socket    the unix socket to listen on, which nginx alone opens:  the visitor's address is its X-Forwarded-For
#     --port      a loopback port in its place, for a dev box and the suite:  the visitor's address is the peer's
#     --settings  the settings                                       default: chat.json beside this file
#     --state     where the ledger and the transcripts are kept      default: $STATE_DIRECTORY
#     --key       the file that holds the API key, and nothing else  default: $CREDENTIALS_DIRECTORY/chat.key
#     --repo      a checkout, on a dev box:  the help's pages and the version are read from it, where they are kept
#                                                                    default: the tarball's copy, help/ beside this file
#   chat.py --spend [--settings <file>] [--state <dir>]
#     the ledger's totals for the UTC day and month, for the runbook
# The wire, each route under /chat:
#   GET /chat/status                  { on, why, notice, suggestions }:  `why` is off or budget where it is not on
#   POST /chat/messages               { conversation, text, route } in, the conversation absent on the first message;  an event stream out:
#                                     start { conversation }, delta { text }, tool { line }, then end { left, cut } or error { kind },
#                                     the kinds busy, rate, length, turns, budget, refused, off and failed.  A `tool` takes the place of
#                                     the text before it:  what the model wrote before a tool's call is no part of the answer.  A body
#                                     that is not application/json is refused, 415
#   DELETE /chat/conversations/<id>   the service forgets the conversation
# A connection carries one request, as the hub's does behind the same front.
import argparse, hashlib, http.server, json, logging, os, re, signal, socketserver, threading
from conversations import Conversations, Transcripts
from help import Help
from ledger import Ledger, NANO
from plant import Hub, Plant, Refused
from model import Gone, Model, Switch

log = logging.getLogger( 'chat' )
BODY = 16384 #the most a request's body is read;  nginx holds it to 8 KB

class Service:
	#repo: a checkout whose help is read in place of the copy beside this file.  api: the Claude API's address, for the suite;
	#the SDK's own where it is None.
	def __init__( self, settings, state, key, api=None, repo=None ):
		limits = self.limits = settings['limits']
		self.settings = settings
		os.makedirs( state, mode=0o700, exist_ok=True )
		self.ledger = Ledger( os.path.join(state, 'ledger.json'), settings['prices'], limits['daySpend'], limits['monthSpend'] )
		self.transcripts = Transcripts( os.path.join(state, 'transcripts'), limits['transcriptDays'] )
		self.conversations = Conversations( limits )
		self.switch = Switch()
		self.plant = Plant( Hub(settings['hub']), settings['plant'], settings['pages'] )
		self.help = Help( repo )
		self.model = Model( settings, key, self.help, self.plant, self.ledger, self.switch, api )
		try:
			listing = self.plant.list()
			log.info( f"the plant is '{settings['plant']}' at {settings['hub']}:  {len(listing['machines'])} machine(s) on {len(listing['under'])} line(s), in {listing['zone']}" )
		except Refused as e: #the hub may start after this:  the list is read again at the first question
			log.warning( f'the plant is not read yet:  {e}' )

	#None while the assistant is on, else `off` or `budget`.
	def off( self ):
		return self.switch.off() or ( 'budget' if self.ledger.spent(self.model.worst(0)) else None )
	def status( self ):
		why = self.off()
		return { 'on': why is None, 'why': why, 'notice': self.settings['notice'], 'suggestions': self.settings['suggestions'] }
	def forget( self, id ): return self.conversations.forget( id )

	#A visitor's message, answered through `emit( event, data )`, which raises Gone once the visitor has left.
	def message( self, body, address, emit ):
		text = body['text'].strip()
		if not ( refused := self.off() ):
			conversation, refused = self.conversations.enter( body.get('conversation'), address, text )
		if refused:
			log.info( f'refused before a turn:  {refused}' )
			try: emit( 'error', {'kind': refused} )
			except Gone: pass
			return
		turn = messages = None
		try:
			emit( 'start', {'conversation': conversation.id} )
			content = [ {'type': 'text', 'text': text} ]
			#the page the visitor is on travels with the message, and never in the system text, which is cached
			if isinstance( route := body.get('route'), str ) and re.fullmatch( r'/[A-Za-z0-9/_.~%-]{0,200}', route ):
				content.append( {'type': 'text', 'text': f'(The visitor is on the page {route}.)'} )
			#the conversation, as Anthropic's abuse detection is given it:  a hash of its id, which names no visitor
			user = hashlib.sha256( conversation.id.encode() ).hexdigest()
			turn = self.model.turn( conversation.messages, content, emit, conversation.lastInput, user )
			messages = turn.messages
			if turn.kind=='end':
				emit( 'end', {'left': self.conversations.left(conversation, turn.lastInput), **({'cut': True} if turn.cut else {})} )
			elif turn.kind!='gone':
				emit( 'error', {'kind': turn.kind} )
		except Gone:
			pass
		finally:
			self.conversations.leave( conversation, messages, turn.lastInput if turn else None, turn is not None and turn.ended )
		if turn and turn.kind=='refused' and self.conversations.refused( address ):
			log.warning( f"an address had {self.limits['addressRefusalsPerDay']} answers refused this UTC day:  it is refused the rest of the day" )
		if turn:
			tokens, kind = turn.tokens, 'end, cut short' if turn.kind=='end' and turn.cut else turn.kind
			log.info( f"turn {conversation.id[:8]} model={turn.model or self.settings['model']} calls={turn.calls} input={tokens['input']} cacheWrite={tokens['cacheWrite']} cacheRead={tokens['cacheRead']} output={tokens['output']} cost=${turn.nanos/NANO:.6f} {kind}" )
			try:
				self.transcripts.write( conversation.id, text, turn.text, turn.tools, turn.nanos/NANO, kind )
			except OSError as e:
				log.error( f'the transcript was not written:  {e}' )

class Handler( http.server.BaseHTTPRequestHandler ):
	protocol_version, server_version, sys_version = 'HTTP/1.1', 'chat', ''
	timeout = 30 #a read or a write the other end leaves waiting that long ends the connection
	def log_message( self, format, *args ): pass #the journal has a line for each turn, and no address
	#the visitor's:  what nginx forwards on the socket, the peer's on the port
	def address( self ):
		if self.server.forwarded:
			return ( self.headers.get('X-Forwarded-For') or '' ).split( ',' )[-1].strip()
		return self.client_address[0]
	def answer( self, status, value=None ):
		body = b'' if value is None else json.dumps( value, separators=(',', ':') ).encode()
		self.send_response( status )
		if value is not None:
			self.send_header( 'Content-Type', 'application/json' )
		self.send_header( 'Cache-Control', 'no-store' )
		self.send_header( 'Content-Length', str(len(body)) )
		self.send_header( 'Connection', 'close' )
		self.end_headers()
		self.wfile.write( body )
	def handle_one_request( self ):
		self.close_connection = True
		try:
			super().handle_one_request()
		except OSError: #the visitor left
			pass
		self.close_connection = True
	def do_GET( self ):
		self.answer( 200, self.server.service.status() ) if self.path=='/chat/status' else self.answer( 404 )
	def do_DELETE( self ):
		if found := re.fullmatch( r'/chat/conversations/([0-9a-f]{32})', self.path ):
			self.server.service.forget( found[1] )
			self.answer( 204 )
		else:
			self.answer( 404 )
	def do_POST( self ):
		if self.path!='/chat/messages':
			return self.answer( 404 )
		#another site's page can post a form's types from its visitors' browsers with no preflight, and spend the day's budget;
		#JSON takes a preflight, which nothing here grants
		if self.headers.get_content_type()!='application/json':
			return self.answer( 415 )
		try:
			length = int( self.headers.get('Content-Length') or 0 )
		except ValueError:
			return self.answer( 400 )
		if length<0:
			return self.answer( 400 )
		if length>BODY:
			return self.answer( 413 )
		try:
			body = json.loads( self.rfile.read(length) )
		except ValueError:
			return self.answer( 400 )
		if not isinstance( body, dict ) or not isinstance( body.get('text'), str ) or not body['text'].strip():
			return self.answer( 400 )
		self.send_response( 200 )
		self.send_header( 'Content-Type', 'text/event-stream' )
		self.send_header( 'Cache-Control', 'no-store' )
		self.send_header( 'Connection', 'close' )
		self.end_headers()
		def emit( event, data ):
			try:
				self.wfile.write( f"event: {event}\ndata: {json.dumps(data, separators=(',', ':'))}\n\n".encode() )
				self.wfile.flush()
			except OSError:
				raise Gone()
		self.server.service.message( body, self.address(), emit )

class PortServer( http.server.ThreadingHTTPServer ):
	daemon_threads, forwarded = True, False
class SocketServer( socketserver.ThreadingMixIn, socketserver.UnixStreamServer ):
	daemon_threads, forwarded = True, True

def listen( service, socket=None, port=None ):
	if socket:
		if os.path.exists( socket ):
			os.remove( socket )
		server = SocketServer( socket, Handler )
		os.chmod( socket, 0o660 ) #the unit's group is nginx's
	else:
		server = PortServer( ('127.0.0.1', port), Handler )
	server.service = service
	return server

def main():
	here = os.path.dirname( os.path.abspath(__file__) )
	parser = argparse.ArgumentParser( prog='chat.py' )
	where = parser.add_mutually_exclusive_group( required=True )
	where.add_argument( '--socket', metavar='path' )
	where.add_argument( '--port', type=int, metavar='n' )
	where.add_argument( '--spend', action='store_true' )
	parser.add_argument( '--settings', default=os.path.join(here, 'chat.json'), metavar='file' )
	parser.add_argument( '--state', default=os.environ.get('STATE_DIRECTORY'), metavar='dir' )
	parser.add_argument( '--key', default=os.path.join(os.environ['CREDENTIALS_DIRECTORY'], 'chat.key') if 'CREDENTIALS_DIRECTORY' in os.environ else None, metavar='file' )
	parser.add_argument( '--repo', metavar='dir' )
	args = parser.parse_args()
	logging.basicConfig( level=logging.INFO, format='%(levelname)s %(message)s' )
	logging.getLogger( 'httpx2' ).setLevel( logging.WARNING )
	if not args.state:
		parser.error( '--state, or $STATE_DIRECTORY, says where the ledger is kept' )
	with open( args.settings ) as f:
		settings = json.load( f )
	if args.spend:
		print( Ledger(os.path.join(args.state, 'ledger.json'), settings['prices'], settings['limits']['daySpend'], settings['limits']['monthSpend']).spend() )
		return
	if not args.key:
		parser.error( '--key, or $CREDENTIALS_DIRECTORY/chat.key, holds the API key' )
	with open( args.key ) as f:
		key = f.read().strip()
	try:
		service = Service( settings, args.state, key, repo=args.repo )
	except FileNotFoundError as e: #no copy of the help beside this file, which build-demo.sh lays:  a checkout has its own
		parser.error( f'{e.filename} is not there:  on a dev box, --repo <checkout> reads the help where the repository keeps it' )
	threading.Thread( target=service.transcripts.sweeping, daemon=True ).start()
	server = listen( service, args.socket, args.port )
	signal.signal( signal.SIGTERM, lambda *_: threading.Thread(target=server.shutdown).start() )
	log.info( f"listening on {args.socket or f'127.0.0.1:{server.server_address[1]}'}, the model {settings['model']} at {settings['effort']} effort" )
	try:
		server.serve_forever()
	except KeyboardInterrupt:
		pass
	finally:
		server.server_close()
		if args.socket and os.path.exists( args.socket ):
			os.remove( args.socket )

if __name__=='__main__':
	main()