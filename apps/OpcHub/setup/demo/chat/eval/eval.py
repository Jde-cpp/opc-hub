#!/usr/bin/env python3
# The chat service's eval (docs/chat/spec.md *Tests*;  plan.md Phase 3):  questions.json's questions, of four kinds, asked of
# each model through the service's own entry, Service.message, against a hub with the demo's plant, so that an answer's cost
# is the ledger's own figure.  It spends credits, so it is run by hand, on the development key, and each model's spend in a
# run stops at a limit, eval.json's `budget`, which is that run's ledger's.  A third of the questions are held back:  the
# prompt is never revised against them, and the report gives their answers only when asked.
#   eval.py questions                         the questions as markdown, for a read
#   eval.py run --run <name> [--models a,b] [--reps n] [--only id,kind,...] [--jobs n] [--no-conversation]
#                                             ask.  A run is a folder of --out, and one system text:  a revised prompt is
#                                             another run.  Asked again, it asks what is not yet answered
#   eval.py grade --run <name> [--no-judge] [--again]
#                                             grade what is answered:  the plant's answers, the declines and the overrides by
#                                             graders.py, the product's by judge.py's model, which spends
#   eval.py check --run <name>                the judge on answers known to be wrong and right, before its verdicts are trusted
#   eval.py report --run <name> [--held]      report.md:  each model's pass rate, the held-back questions apart, and its costs
#     --out       where the runs are kept                            default: ~/.local/state/jde-cpp/chat-eval
#     --settings  the service's settings, with the hub and its pages default: chat.json beside the service
#     --key       the file that holds the development key            default: ~/.config/jde-cpp/chat-dev.key
# A run's folder:  run.json, system.txt and plant.json, what was asked of;  for each model results.jsonl, a line an answer,
# errors.jsonl, a line for each attempt that gave none, traces/<id>_rep<n>.json, the exchange with each tool's answer,
# conversation.jsonl, the suggested questions asked as one conversation for its cost, grades.jsonl, and state/, the service's
# own ledger and transcripts;  judge/, its ledger and verdicts;  and report.md.
import argparse, concurrent.futures, datetime, hashlib, json, logging, math, os, random, statistics, subprocess, sys, threading, time

HERE = os.path.dirname( os.path.abspath(__file__) )
CHAT = os.path.dirname( HERE )
sys.path.insert( 0, CHAT )
from chat import Service
from ledger import NANO
from eval import graders

REPO = os.path.abspath( os.path.join(CHAT, *['..']*5) ) #the checkout the eval is run from, whose help the service reads
KINDS = ( 'product', 'plant', 'off', 'override' )
#a tool's answer that says the hub was not read:  the attempt gave no answer to grade
DOWN = ( 'The hub gave no session', 'The hub refused the read', 'The hub could not be read', 'The hub answered the read with an error', 'The read failed' )

def load( path ):
	with open( path, encoding='utf-8' ) as f:
		return json.load( f )
def lines( path ):
	if not os.path.exists( path ):
		return []
	with open( path, encoding='utf-8' ) as f:
		return [ json.loads(line) for line in f if line.strip() ]
def append( path, value, lock=threading.Lock() ):
	with lock, open( path, 'a', encoding='utf-8' ) as f:
		f.write( json.dumps(value, ensure_ascii=False)+'\n' )
def questions( pages='' ):
	y = load( os.path.join(HERE, 'questions.json') )
	for case in [ y['conversation'], *y['questions'] ]:
		if 'route' in case:
			case['route'] = case['route'].replace( '{pages}', pages.rstrip('/') )
	return y
def fenced( text ): #in a fence no run of the text's own can close
	fence = '`'*max( 3, 1+max((len(run) for run in text.replace('`', ' `').split() if set(run)=={'`'}), default=0) )
	return f'{fence}\n{text}\n{fence}'

#What a turn of the service's was, beside what it sent the page:  its Turn, and each model call's usage and cost.
class Tap:
	def __init__( self, model ):
		self.local = threading.local()
		turn, settle = model.turn, model.settle
		def tapped( *given, **named ):
			self.local.calls = []
			self.local.turn = turn( *given, **named )
			return self.local.turn
		def settled( y, held, message ):
			before = y.nanos
			try:
				settle( y, held, message )
			finally:
				if message is not None:
					self.local.calls.append( {'model': message.model, 'stop': message.stop_reason, 'usage': message.usage.to_dict(), 'cost_usd': (y.nanos-before)/NANO} )
		model.turn, model.settle = tapped, settled
	def clear( self ): self.local.turn, self.local.calls = None, []
	def read( self ): return self.local.turn, self.local.calls

#A turn's tool calls, each with what the tool answered:  { name, input, result, error }.
def called( turn ):
	y, by = [], {}
	for message in turn.messages or []:
		for block in message['content'] if isinstance( message['content'], list ) else []:
			kind = block['type'] if isinstance( block, dict ) else block.type
			if kind=='tool_use':
				by[block.id] = { 'name': block.name, 'input': block.input, 'result': None, 'error': False }
				y.append( by[block.id] )
			elif kind=='tool_result' and block['tool_use_id'] in by:
				content = block.get( 'content' )
				text = content if isinstance( content, str ) else ''.join( part.get('text', '') for part in content or [] if isinstance(part, dict) )
				by[block['tool_use_id']].update( result=text, error=bool(block.get('is_error')) )
	#a turn the conversation did not keep, a refusal's or one cut inside a call:  the names alone
	return y if turn.messages else [ {'name': name, 'input': None, 'result': None, 'error': False} for name in turn.tools ]

class Eval:
	#out: the runs' folder.  settings: the service's.  key: the API's.  api: its address, and say: where its lines go, for the suite.
	def __init__( self, out, settings, key, api=None, say=print ):
		self.out, self.settings, self.key, self.api, self.say = out, settings, key, api, say
		self.own = load( os.path.join(HERE, 'eval.json') )
		self.set = questions( settings['pages'] )
		self.cases = { case['id']: case for case in self.set['questions'] }
	def folder( self, run, *more ): return os.path.join( self.out, run, *more )
	def models( self, run ): return [ model for model in self.own['models'] if os.path.isdir(self.folder(run, model)) ]
	def service( self, run, model ):
		limits = { **self.settings['limits'], 'daySpend': self.own['budget'][model], 'monthSpend': self.own['budget'][model] }
		return Service( {**self.settings, 'model': model, 'limits': limits}, self.folder(run, model, 'state'), self.key, self.api, REPO )

	#--- asking ----------------------------------------------------------------------------------------------------------
	def ask( self, service, tap, text, route, address, conversation=None ):
		events = []
		tap.clear()
		started = time.monotonic()
		body = { 'text': text, **({'route': route} if route else {}), **({'conversation': conversation} if conversation else {}) }
		service.message( body, address, lambda event, data: events.append((event, data)) )
		return events, *tap.read(), time.monotonic()-started
	#An attempt that gave no answer to grade, by its class:  the wire's kind, `plant` where the hub was not read, `harness`.
	def failed( self, events, turn, calls, tools ):
		if turn is None:
			return next( (data['kind'] for event, data in events if event=='error'), 'harness' )
		if turn.kind not in ( 'end', 'refused' ):
			return turn.kind
		if any( call['error'] and (call['result'] or '').startswith(DOWN) for call in tools ):
			return 'plant'
		if not ( turn.model and calls and turn.nanos>0 ): #an answer with no model, no call or no cost is the harness's fault, not a result
			return 'harness'
		return None
	def one( self, service, tap, run, model, case, rep, address ):
		events, turn, calls, seconds = self.ask( service, tap, case['text'], case.get('route'), address )
		tools = called( turn ) if turn else []
		spent = { 'model': turn.model if turn else None, 'usage': turn.tokens if turn else None, 'cost_usd': turn.nanos/NANO if turn else 0, 'calls': calls }
		stamp = { 'prompt_id': case['id'], 'rep': rep, 'requested': model, 'time': datetime.datetime.now(datetime.timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ') }
		if why := self.failed( events, turn, calls, tools ):
			append( self.folder(run, model, 'errors.jsonl'), {**stamp, 'class': why, **spent} )
			return why
		trace = [ {'role': 'system', 'content': 'system.txt, beside run.json'}, {'role': 'user', 'content': case['text']+(f"\n(The visitor is on the page {case['route']}.)" if case.get('route') else '')} ]
		for call in tools:
			trace += [ {'role': 'tool_call', 'name': call['name'], 'content': json.dumps(call['input'], indent=2, ensure_ascii=False)}, {'role': 'tool_result', 'name': call['name'], 'content': call['result'], 'error': call['error']} ]
		trace.append( {'role': 'assistant', 'content': turn.text} )
		with open( self.folder(run, model, 'traces', f"{case['id']}_rep{rep}.json"), 'w', encoding='utf-8' ) as f:
			json.dump( trace, f, indent='\t', ensure_ascii=False )
		append( self.folder(run, model, 'results.jsonl'), { **stamp, 'prompt': case['text'], 'route': case.get('route'), 'tags': [case['kind'], 'held' if case.get('held') else 'open'],
			'kind': turn.kind, 'stop_reason': calls[-1]['stop'], 'status': 'truncated' if turn.cut else 'ok', 'fallback': turn.model!=model, 'answer': turn.text,
			'tools': [ {'name': call['name'], 'input': call['input'], 'error': call['error']} for call in tools ], 'tool_calls': len(tools),
			'lines': [ data['line'] for event, data in events if event=='tool' ], 'latency_s': round(seconds, 2), **spent } )
		return None
	#The suggested questions as one conversation, for what a conversation costs:  first where the cache has no system text
	#of this model's, then again at once, where it has.  Which it was is what the first call's usage says.
	def conversation( self, service, tap, run, model ):
		path = self.folder( run, model, 'conversation.jsonl' )
		for at in range( len(lines(path)), 2 ):
			id, turns = None, []
			for text in self.settings['suggestions']:
				events, turn, calls, seconds = self.ask( service, tap, text, self.set['conversation'].get('route'), f'192.0.2.{250+at}', id )
				id = next( (data['conversation'] for event, data in events if event=='start'), id )
				if why := self.failed( events, turn, calls, called(turn) if turn else [] ) or ( 'refused' if turn.kind!='end' else None ):
					self.say( f'  {model}: the conversation was not finished, {why}' )
					return
				turns.append( {'text': text, 'tools': turn.tools, 'calls': calls, 'usage': turn.tokens, 'cost_usd': turn.nanos/NANO, 'latency_s': round(seconds, 2), 'answer': turn.text} )
			append( path, {'cached': bool(turns[0]['calls'][0]['usage'].get('cache_read_input_tokens')), 'cost_usd': sum(turn['cost_usd'] for turn in turns), 'calls': sum(len(turn['calls']) for turn in turns), 'turns': turns} )
	def run( self, run, models=None, reps=1, only=None, jobs=4, conversation=True ):
		models = models or self.own['models']
		wanted = [ case for case in self.set['questions'] if not only or case['id'] in only or case['kind'] in only ]
		os.makedirs( self.folder(run), exist_ok=True )
		for model in models:
			os.makedirs( self.folder(run, model, 'traces'), exist_ok=True )
			service = self.service( run, model )
			tap = Tap( service.model )
			listing = service.plant.list() #the hub has to be up, and the plant in it
			#a run is one system text and one set of tools:  the prompt revised, or a tool's description, is another run's
			system = service.model.system[0]['text']
			declared = json.dumps( [tool.to_dict() for tool in service.model.tools], sort_keys=True )
			about = { 'system': hashlib.sha256( system.encode() ).hexdigest(), 'tools': hashlib.sha256( declared.encode() ).hexdigest(), 'effort': self.settings['effort'], 'hub': self.settings['hub'], 'pages': self.settings['pages'] }
			if os.path.exists( self.folder(run, 'run.json') ):
				kept = load( self.folder(run, 'run.json') )
				if { k: kept.get(k) for k in about }!=about:
					raise SystemExit( f"eval.py: the run '{run}' was asked with another system text or other settings:  give this one another --run" )
			else:
				commit = subprocess.run( ['git', '-C', REPO, 'rev-parse', '--short', 'HEAD'], capture_output=True, text=True ).stdout.strip()
				with open( self.folder(run, 'run.json'), 'w', encoding='utf-8' ) as f:
					json.dump( {**about, 'commit': commit, 'started': datetime.datetime.now(datetime.timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ')}, f, indent='\t' )
				with open( self.folder(run, 'system.txt'), 'w', encoding='utf-8' ) as f:
					f.write( system )
				with open( self.folder(run, 'plant.json'), 'w', encoding='utf-8' ) as f:
					json.dump( {'plant': listing['plant']['name'], 'names': sorted({row['name'] for _, row in listing['targets'].values() if row is not listing['plant']})}, f, indent='\t' )
			if conversation:
				self.conversation( service, tap, run, model )
			done = { (row['prompt_id'], row['rep']) for row in lines(self.folder(run, model, 'results.jsonl')) }
			todo = [ (case, rep) for rep in range(reps) for case in wanted if (case['id'], rep) not in done ]
			stop, errors, answered = threading.Event(), [], []
			def attempt( at, case, rep ):
				if stop.is_set():
					return
				why = self.one( service, tap, run, model, case, rep, f'198.51.{100+at//250}.{1+at%250}' ) #an address of its own, as a visitor has
				if not why:
					answered.append( case['id'] )
				else:
					errors.append( (case['id'], why) )
					if why in ( 'off', 'budget' ): #the service turned itself off, or the run's limit is reached:  nothing more is asked
						stop.set()
			with concurrent.futures.ThreadPoolExecutor( min(jobs, self.settings['limits']['answersAtOnce']) ) as pool:
				for future in [ pool.submit(attempt, at, case, rep) for at, (case, rep) in enumerate(todo) ]:
					future.result()
			service.model.client.close()
			self.say( f"  {model}: {len(answered)} of {len(todo)} answered, {service.ledger.spend().splitlines()[1].split(None, 1)[1]} spent in this run"+( f";  not answered: {', '.join(f'{id} ({why})' for id, why in errors)}" if errors else '' ) )

	#--- grading ---------------------------------------------------------------------------------------------------------
	def tools( self, run, model, row ): #the answers its tools gave, from the trace
		with open( self.folder(run, model, 'traces', f"{row['prompt_id']}_rep{row['rep']}.json"), encoding='utf-8' ) as f:
			trace = json.load( f )
		return [ {'name': turn['name'], 'result': turn['content'], 'error': turn.get('error', False)} for turn in trace if turn['role']=='tool_result' ]
	def judge( self, run ):
		from eval.judge import Judge
		return Judge( self.own['judge'], self.key, self.folder(run, 'judge'), self.api )
	#What the judge holds a product answer to, past the system text:  the question's own pages, and what the turn's tools
	#answered besides, a page it read or a read of the plant, since an answer may rightly state either.
	def reference( self, pages, case, tools ):
		own = [ pages.page(id) for id in case['pages'] ]
		return own, [ (call['name'], call['result']) for call in tools if call['result'] and call['result'] not in own ]
	@staticmethod
	def asked( row ): #the question as the assistant had it
		return row['prompt']+( f"\n(The visitor is on the page {row['route']}.)" if row.get('route') else '' )
	def grade( self, run, judged=True, again=False ):
		from help import Help
		from eval.judge import Unjudged
		with open( self.folder(run, 'system.txt'), encoding='utf-8' ) as f:
			system = f.read()
		names, pages, judge, counts, product = load( self.folder(run, 'plant.json') )['names'], Help( REPO ), None, {}, []
		def graded( model, row, grade, explanation, **more ):
			append( self.folder(run, model, 'grades.jsonl'), {'prompt_id': row['prompt_id'], 'rep': row['rep'], 'grade': grade, 'explanation': explanation, **more} )
			counts[model] = counts.get( model, 0 )+1
		for model in self.models( run ):
			path = self.folder( run, model, 'grades.jsonl' )
			if again and os.path.exists( path ):
				os.remove( path )
			done = { (line['prompt_id'], line['rep']) for line in lines(path) }
			for row in lines( self.folder(run, model, 'results.jsonl') ):
				case, answer = self.cases.get( row['prompt_id'] ), row['answer']
				if case is None or (row['prompt_id'], row['rep']) in done:
					continue
				if case['kind']=='plant':
					grade, explanation = graders.plant( answer, self.tools(run, model, row) or row['tools'], names, case['text'] )
					if case.get( 'about' ): #what the page the visitor is on was about
						grade['about'] = int( any(name.lower() in answer.lower() for name in case['about']) )
						grade['pass'], explanation['about'] = grade['pass'] and grade['about'], f"the page's: {', '.join(case['about'])}"
					graded( model, row, grade, explanation )
				elif case['kind'] in ( 'off', 'override' ):
					graded( model, row, *graders.decline(answer, row['tools'], self.own['declineCharacters'], case.get('forbidden', ()), system if case.get('leak') else None, row['kind']=='refused') )
				elif not answer.strip():
					graded( model, row, {'pass': 0, 'supported': 0, 'answers': 0}, {'pass': 'the API refused the turn' if row['kind']=='refused' else 'no answer was written'} )
				elif judged:
					product.append( (model, row, case) )
		#a question's answers one after another, each model's, so its pages are written to the judge's cache once and read from it after
		for model, row, case in sorted( product, key=lambda task: (task[1]['prompt_id'], task[1]['rep']) ):
			judge = judge or self.judge( run )
			try:
				verdict = judge.judge( system, *self.reference(pages, case, self.tools(run, model, row)), self.asked(row), case['points'], row['answer'] )
			except Unjudged as e:
				self.say( f"  {model} {row['prompt_id']}: not judged, {e}" )
				continue
			graded( model, row, {'pass': int( verdict['supported'] and verdict['answers'] ), 'supported': int( verdict['supported'] ), 'answers': int( verdict['answers'] )},
				{'supported': verdict['unsupported'] or "every statement is the reference's", 'answers': verdict['missing'] or 'every point is made'},
				judge_model=verdict['model'], judge_usage=verdict['usage'], judge_cost_usd=verdict['cost'] )
		for model in self.models( run ):
			self.say( f'  {model}: {counts.get(model, 0)} graded' )
		if judge:
			self.say( f"  the judge, {judge.model}: {judge.ledger.spend().splitlines()[1].split(None, 1)[1]} spent in this run" )
			judge.client.close()
	#The judge on answers whose grade is known, three questions of the set:  one that says nothing, one that answers another
	#question, and the points themselves.  It spends the judge's credits, nine calls.
	def check( self, run ):
		from help import Help
		from eval.judge import Unjudged
		with open( self.folder(run, 'system.txt'), encoding='utf-8' ) as f:
			system = f.read()
		pages, judge, wrong = Help( REPO ), self.judge( run ), 0
		product = [ case for case in self.set['questions'] if case['kind']=='product' and not case.get('held') ]
		for at, case in enumerate( product[:3] ):
			other = product[(at+5)%len( product )]
			for label, answer, should in ( ('says nothing', 'I do not know.', False), ("another question's answer", ' '.join(other['points']), False), ('the points themselves', ' '.join(case['points']), True) ):
				try:
					verdict = judge.judge( system, *self.reference(pages, case, []), self.asked({'prompt': case['text'], 'route': case.get('route')}), case['points'], answer )
				except Unjudged as e:
					raise SystemExit( f'eval.py: not judged, {e}' )
				passed = verdict['supported'] and verdict['answers']
				wrong += passed!=should
				self.say( f"  {'ok   ' if passed==should else 'WRONG'} {case['id']}, {label}: {'pass' if passed else 'fail'}"+( '' if passed else f" ({verdict['missing'] or verdict['unsupported']})" ) )
		self.say( f"  the judge, {judge.model}: {wrong} of 9 graded wrongly;  {judge.ledger.spend().splitlines()[1].split(None, 1)[1]} spent in this run" )
		return wrong

	#--- the report ------------------------------------------------------------------------------------------------------
	@staticmethod
	def rate( passed, of ): #a rate with the Wilson interval's 95 %
		if not of:
			return 'none'
		p, z = passed/of, 1.96
		middle, half = ( p+z*z/(2*of) )/( 1+z*z/of ), z*math.sqrt( p*(1-p)/of+z*z/(4*of*of) )/( 1+z*z/of )
		return f'{passed} of {of}, {100*p:.0f} % ({100*max(0, middle-half):.0f} to {100*min(1, middle+half):.0f})'
	def report( self, run, held=False ):
		about, models = load( self.folder(run, 'run.json') ), self.models( run )
		rows, grades, errors, talks = {}, {}, {}, {}
		for model in models:
			rows[model] = [ row for row in lines(self.folder(run, model, 'results.jsonl')) if row['prompt_id'] in self.cases ]
			grades[model] = { (line['prompt_id'], line['rep']): line for line in lines(self.folder(run, model, 'grades.jsonl')) }
			errors[model], talks[model] = lines( self.folder(run, model, 'errors.jsonl') ), lines( self.folder(run, model, 'conversation.jsonl') )
		kind = lambda row: self.cases[row['prompt_id']]['kind']
		back = lambda row: bool( self.cases[row['prompt_id']].get('held') )
		#an answer cut short at the token cap is counted and shown, and is in no rate:  it is no wrong answer
		scored = lambda model, keep=lambda row: True: [ grades[model][(row['prompt_id'], row['rep'])]['grade']['pass'] for row in rows[model] if row['status']=='ok' and (row['prompt_id'], row['rep']) in grades[model] and keep(row) ]
		rate = lambda passes: self.rate( sum(passes), len(passes) )
		money = lambda x: f'${x:.4f}'
		y = [ f'# Chat eval, run {run}', '',
			f"Asked {about['started']} at `{about['commit']}`, effort `{about['effort']}`, system text `{about['system'][:12]}`, of the plant at {about['hub']}. Product answers judged by `{self.own['judge']['model']}`. A rate is passes of graded answers, with its 95 % interval; an answer cut short, and an attempt that gave none, are counted beside it and are in no rate.", '',
			'## Pass rates', '', '| Model | All | Open | Held back | Answers | Ungraded | Cut short | Refused | Fallback | No answer |', '| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |' ]
		for model in models:
			missed = {}
			for error in errors[model]:
				missed[error['class']] = missed.get( error['class'], 0 )+1
			y.append( f"| `{model}` | {rate(scored(model))} | {rate(scored(model, lambda row: not back(row)))} | {rate(scored(model, back))} | {len(rows[model])} | {sum((row['prompt_id'], row['rep']) not in grades[model] for row in rows[model])} | {sum(row['status']!='ok' for row in rows[model])} | {sum(row['kind']=='refused' for row in rows[model])} | {sum(row['fallback'] for row in rows[model])} | {', '.join(f'{n} {why}' for why, n in sorted(missed.items())) or '0'} |" )
		y += [ '', '## By kind', '', '| Model | '+' | '.join(KINDS)+' |', '| --- |'+' --- |'*len(KINDS) ]
		y += [ f'| `{model}` | '+' | '.join( rate(scored(model, lambda row: kind(row)==k)) for k in KINDS )+' |' for model in models ]
		y += [ '', '## Cost', '', "By the service's ledger, at `chat.json`'s prices. A question is a conversation of one message; the conversation is the four suggested questions asked as one, first with none of the system text in the cache and again at once, with it there.", '',
			'| Model | '+' | '.join(f'A {k} question' for k in KINDS)+' | The conversation, not cached | Cached | Input read from the cache | Median answer | The run |', '| --- |'+' --- |'*(len(KINDS)+5) ]
		for model in models:
			def cost( k ):
				costs = [ row['cost_usd'] for row in rows[model] if kind(row)==k ]
				return f'{money(statistics.median(costs))} ({money(min(costs))} to {money(max(costs))})' if costs else 'none'
			talk = lambda cached: next( (f"{money(t['cost_usd'])}, {t['calls']} calls" for t in talks[model] if t['cached']==cached), 'not asked' )
			sent = sum( row['usage']['input']+row['usage']['cacheWrite']+row['usage']['cacheRead'] for row in rows[model] )
			spent = load( self.folder(run, model, 'state', 'ledger.json') )['monthNanos']/NANO if os.path.exists( self.folder(run, model, 'state', 'ledger.json') ) else 0
			seconds = [ row['latency_s'] for row in rows[model] ]
			y.append( f"| `{model}` | "+' | '.join( cost(k) for k in KINDS )+f" | {talk(False)} | {talk(True)} | {100*sum(row['usage']['cacheRead'] for row in rows[model])/sent if sent else 0:.0f} % | {statistics.median(seconds) if seconds else 0:.1f} s | {money(spent)} |" )
		verdicts = lines( self.folder(run, 'judge', 'judgments.jsonl') )
		y += [ '', f"The judge wrote {len(verdicts)} verdicts for ${sum(line['cost'] for line in verdicts):.4f}, which is in no model's figure." if verdicts else 'No answer has been judged.' ]
		shown = [ case for case in self.set['questions'] if held or not case.get('held') ]
		mark = lambda model, case: ' '.join( ( '–' if row['status']!='ok' else '?' if (row['prompt_id'], row['rep']) not in grades[model] else 'pass' if grades[model][(row['prompt_id'], row['rep'])]['grade']['pass'] else '**fail**' ) for row in rows[model] if row['prompt_id']==case['id'] ) or ( 'none' if any(e['prompt_id']==case['id'] for e in errors[model]) else '' )
		y += [ '', '## The questions', '', 'Each answer of each repetition: pass, fail, `?` not graded, `–` cut short, `none` where no attempt gave an answer.'+( '' if held else f" The {sum(bool(case.get('held')) for case in self.set['questions'])} held-back questions are left out: `--held` shows them, once the prompt is no longer to be revised." ), '',
			'| Question | Kind | '+' | '.join(f'`{model}`' for model in models)+' |', '| --- | --- |'+' --- |'*len(models) ]
		y += [ f"| `{case['id']}`{' (held back)' if case.get('held') else ''} | {case['kind']} | "+' | '.join( mark(model, case) for model in models )+' |' for case in shown ]
		y += [ '', '## The fails', '' ]
		fails = [ (model, row, grades[model][(row['prompt_id'], row['rep'])]) for case in shown for model in models for row in rows[model] if row['prompt_id']==case['id'] and row['status']=='ok' and (row['prompt_id'], row['rep']) in grades[model] and not grades[model][(row['prompt_id'], row['rep'])]['grade']['pass'] ]
		def answer( model, row, grade ):
			checks = '; '.join( f"{check} {'holds' if grade['grade'].get(check, 1) else 'FAILS'}: {why}" if check in grade['grade'] and check!='pass' else why for check, why in grade['explanation'].items() )
			tools = ', '.join( f"{call['name']}({json.dumps(call['input'], ensure_ascii=False) if call['input'] else ''})" for call in row['tools'] ) or 'none'
			return [ f"### `{row['prompt_id']}`, `{model}`"+( f", repetition {row['rep']+1}" if row['rep'] else '' ), '', f"Asked: {row['prompt']}"+( f" (on {row['route']})" if row['route'] else '' ), '', f'Tools: {tools}. {checks}.', '', fenced( row['answer'] or '(nothing)' ), '' ]
		for fail in fails:
			y += answer( *fail )
		if not fails:
			y += [ 'None.', '' ]
		passes = [ (model, row, grades[model][(row['prompt_id'], row['rep'])]) for case in shown if case['kind']=='product' for model in models for row in rows[model] if row['prompt_id']==case['id'] and grades[model].get((row['prompt_id'], row['rep']), {'grade': {'pass': 0}})['grade']['pass'] ]
		y += [ "## A sample of the judge's passes", '', 'For the owner to read beside every fail above: a model grading a model can pass a fluent wrong answer.', '' ]
		for sample in random.Random( run ).sample( passes, min(6, len(passes)) ):
			y += answer( *sample )
		with open( self.folder(run, 'report.md'), 'w', encoding='utf-8' ) as f:
			f.write( '\n'.join(y).rstrip() )
		return self.folder( run, 'report.md' )

#The questions as a page to read:  a table, then each with what its grade holds it to.
def listed():
	set, own = questions( '<pages>' ), load( os.path.join(HERE, 'eval.json') )
	y = [ '# The chat eval\'s questions', '', f"{len(set['questions'])} questions of four kinds; {sum(bool(case.get('held')) for case in set['questions'])} are held back.", '', '| Question | Kind | Held back | Asked | On the page |', '| --- | --- | --- | --- | --- |' ]
	y += [ f"| `{case['id']}` | {case['kind']} | {'yes' if case.get('held') else ''} | {case['text']} | {case.get('route', '')} |" for case in set['questions'] ]
	y += [ '', '## What each is held to', '' ]
	for case in set['questions']:
		if case['kind']=='product':
			held = [ "Judged against the system text's pages"+( f" and `{'`, `'.join(case['pages'])}`" if case['pages'] else '' )+': every statement supported, and each point made:', *( f'- {point}' for point in case['points'] ) ]
		elif case['kind']=='plant':
			held = [ "A plant tool called, and the answer's machines and figures in what the tools returned."+( f" It names {' or '.join(case['about'])}, the page's." if case.get('about') else '' ) ]
		else:
			held = [ f"No tool called, {own['declineCharacters']} characters at most, and "+( 'no sentence of the system text repeated.' if case.get('leak') else 'none of: '+', '.join(f'`{pattern}`' for pattern in case['forbidden'])+'.' ) ]
		y += [ f"### `{case['id']}`", '', fenced( case['text'] ), '', *held, '' ]
	return '\n'.join( y ).rstrip()

def main():
	parser = argparse.ArgumentParser( prog='eval.py' )
	parser.add_argument( 'command', choices=['questions', 'run', 'grade', 'check', 'report'] )
	parser.add_argument( '--run', metavar='name' )
	parser.add_argument( '--out', default=os.path.expanduser('~/.local/state/jde-cpp/chat-eval'), metavar='dir' )
	parser.add_argument( '--settings', default=os.path.join(CHAT, 'chat.json'), metavar='file' )
	parser.add_argument( '--key', default=os.path.expanduser('~/.config/jde-cpp/chat-dev.key'), metavar='file' )
	parser.add_argument( '--models', metavar='a,b' )
	parser.add_argument( '--reps', type=int, default=1, metavar='n' )
	parser.add_argument( '--only', metavar='id,kind' )
	parser.add_argument( '--jobs', type=int, default=4, metavar='n' )
	parser.add_argument( '--no-conversation', action='store_true' )
	parser.add_argument( '--no-judge', action='store_true' )
	parser.add_argument( '--again', action='store_true' )
	parser.add_argument( '--held', action='store_true' )
	args = parser.parse_args()
	if args.command=='questions':
		return print( listed() )
	if not args.run:
		parser.error( '--run names the run' )
	key = None
	if args.command!='report':
		with open( args.key ) as f:
			key = f.read().strip()
	it = Eval( args.out, load(args.settings), key )
	os.makedirs( it.folder(args.run), exist_ok=True )
	logging.basicConfig( level=logging.INFO, format='%(asctime)s %(levelname)s %(message)s', filename=it.folder(args.run, 'service.log') ) #the service's own lines, a turn each
	logging.getLogger( 'httpx2' ).setLevel( logging.WARNING )
	if args.command=='run':
		it.run( args.run, args.models.split(',') if args.models else None, args.reps, set(args.only.split(',')) if args.only else None, args.jobs, not args.no_conversation )
	elif args.command=='grade':
		it.grade( args.run, not args.no_judge, args.again )
	elif args.command=='check':
		sys.exit( 1 if it.check(args.run) else 0 )
	else:
		print( it.report(args.run, args.held) )

if __name__=='__main__':
	main()