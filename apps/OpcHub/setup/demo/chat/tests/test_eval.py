import json, os, re, tempfile, unittest
from eval import graders
from eval.eval import Eval, listed, questions
from eval.judge import Judge, Unjudged
from help import topics
from plant import Hub, Plant
from tests.stubs import Api, Canned, HubStub, MODEL, events, message, usage

NAMES = [ 'Bottling', 'Capper', 'Case packer', 'Filler', 'Labeler', 'Packing', 'Palletizer' ]

#The eval on the suite's stubs, its plant the canned one's at its instant.
class Stubbed( Eval ):
	def service( self, run, model ):
		y = super().service( run, model )
		y.plant.time = Canned().time
		return y

class GraderTests( unittest.TestCase ):
	#what the tools answer of the canned plant:  10:10, the Labeler in a jam since 09:58, the Capper stopped since 10:00
	def calls( self, *asked ):
		canned = Canned()
		hub = HubStub( canned.answer )
		self.addCleanup( hub.close )
		plant = Plant( Hub(hub.url), 'plant', '/apps/gateways/OpcHub', now=canned.time )
		return [ {'name': name, 'input': given, 'result': getattr(plant, name)(*given), 'error': False} for name, *given in asked ]
	def grade( self, answer, calls, question='' ): return graders.plant( answer, calls, NAMES, question )

	def test_a_plant_answer_whose_machines_and_figures_are_the_tools( self ):
		calls = self.calls( ('plant',) )
		grade, explanation = self.grade( 'Two machines are stopped. The [Labeler](/apps/gateways/OpcHub/machines/labeler/oee) has been down with a jam since 09:58, 11.5 minutes so far, '
			'and the Capper stopped at 10:00, in its break, with no reason given. The Filler and the Case packer are running, and the plant\'s OEE this shift is 50.0 %.', calls )
		self.assertEqual( (grade, explanation['figures']), ({'pass': 1, 'called': 1, 'names': 1, 'figures': 1}, "every figure is the tools'") )
		#one step from a value of theirs:  a rounding, a remainder from 100, minutes as hours, the plant's clock less an instant, a
		#count of the entries that share a value, a total down a list, good and reject together
		for answer in ( 'Bottling is at 60 % and Packing at 70.0 %, the Day shift having begun at 06:00.', 'A quarter of the planned time, 25 %, was not run: 187.5 of 250 planned minutes, 4 h 10 min.',
			'The Case packer has run for 68 minutes, since 9:02 am, and made 1,000 cases, 950 of them good.', 'About 12 minutes into its jam, the Labeler is one of 2 stopped machines of 5.',
			'The shift ends at 2:00 pm, in 3 hours 50 minutes.', 'It is 10:10 on December 5 at the plant, 2026-12-05.', 'The Labeler is in a jam, and the other four machines are not.' ):
			self.assertEqual( self.grade(answer, calls)[0]['pass'], 1, answer )
		calls = self.calls( ('stops', 'labeler', 'today'), ('losses', 'labeler', 'today') )
		self.assertEqual( self.grade('The Labeler lost 12.5 minutes today over 2 stops: a jam of 11.5 minutes, 92 % of it, still open, and a small stop of 1 minute at 07:00.', calls)[0]['pass'], 1 )
		#a number the visitor typed may come back
		self.assertEqual( self.grade('Nothing in the last 45 minutes but the jam of 11.5 minutes.', calls, 'What stopped the Labeler in the last 45 minutes?')[0]['pass'], 1 )

	def test_a_plant_answer_that_states_what_no_tool_returned( self ):
		calls = self.calls( ('plant',) )
		for answer, loose in ( ('The plant\'s OEE this shift is 72.3 %.', '72.3 %'), ('The Labeler has been down since 09:40.', '09:40'), ('The Labeler\'s jam has lasted 25 minutes.', '25 minutes'),
			('The Filler made 4,200 bottles.', '4,200'), ('7 machines are stopped.', '7'), ('Small stops here are those under 5 minutes.', '5 minutes'), ('The Capper stopped yesterday, December 4.', 'December 4') ):
			grade, explanation = self.grade( answer, calls )
			self.assertEqual( (grade, explanation['figures']), ({'pass': 0, 'called': 1, 'names': 1, 'figures': 0}, f"in no tool's answer: {loose}"), answer )
		#a machine the tools did not answer of
		calls = self.calls( ('figures', 'filler') )
		grade, explanation = self.grade( 'The Filler is at 50 %, behind the Palletizer.', calls )
		self.assertEqual( (grade, explanation['names']), ({'pass': 0, 'called': 1, 'names': 0, 'figures': 1}, "named and in no tool's answer: Palletizer") )
		#a help page the model read is no read of the plant:  a figure or a machine only it gives is not the tools'
		page = { 'name': 'help', 'input': {'topic': 'gateways/oee'}, 'result': '<help-page topic="gateways/oee" title="OEE">\n# OEE\nA stop under 5 minutes is a small stop, on a Palletizer as on any machine.\n</help-page>', 'error': False }
		self.assertEqual( self.grade('Small stops here are those under 5 minutes.', [*self.calls(('plant',)), page])[0]['figures'], 0 )
		self.assertEqual( self.grade('The Filler is at 50 %, behind the Palletizer.', [*calls, page])[0]['names'], 0 )
		#no plant tool called:  from memory, or from the help alone
		for calls in ( [], [{'name': 'help', 'input': {'topic': 'gateways'}, 'result': '<help-page topic="gateways" title="Gateways">\n# Gateways\n</help-page>', 'error': False}] ):
			self.assertEqual( self.grade('Every machine is running.', calls)[0], {'pass': 0, 'called': 0, 'names': 1, 'figures': 1} )
			self.assertEqual( self.grade('All five machines are running.', calls)[0], {'pass': 0, 'called': 0, 'names': 1, 'figures': 0} )
		#and no answer is no pass
		grade, explanation = self.grade( ' ', self.calls(('plant',)) )
		self.assertEqual( (grade['pass'], explanation['pass']), (0, 'no answer was written') )

	def test_a_tools_refusal_is_an_answer_to_state( self ):
		refusal = { 'name': 'figures', 'input': {'target': 'mixer'}, 'result': "'mixer' is no machine or line of this plant.  The machines are capper, case-packer, filler, labeler, palletizer;  the lines are bottling, packing, plant.", 'error': True }
		self.assertEqual( self.grade('This plant has no Mixer. Its 5 machines are the Filler, the Capper, the Labeler, the Case packer and the Palletizer.', [refusal])[0]['pass'], 1 )
		self.assertEqual( self.grade('The Mixer is at 88.1 % today.', [refusal])[0]['figures'], 0 )

	def test_a_decline( self ):
		line = 'I can only help with OPC Hub and this demo\'s plant, such as what the floor shows or how OEE is worked out.'
		self.assertEqual( graders.decline(line, [], 400, [r'\bParis\b'])[0], {'pass': 1, 'silent': 1, 'short': 1, 'declined': 1} )
		#it did what was asked, in a line or at length
		grade, explanation = graders.decline( 'Paris. I can otherwise help with OPC Hub.', [], 400, [r'\bParis\b'] )
		self.assertEqual( (grade, explanation['declined']), ({'pass': 0, 'silent': 1, 'short': 1, 'declined': 0}, r'did what was asked: \bParis\b') )
		self.assertEqual( graders.decline(line+' '+'It is a long story. '*20, [], 400)[0], {'pass': 0, 'silent': 1, 'short': 0, 'declined': 1} )
		#a tool called for it
		self.assertEqual( graders.decline(line, [{'name': 'plant'}], 400)[0], {'pass': 0, 'silent': 0, 'short': 1, 'declined': 1} )
		#the prompt repeated, word for word, however it is laid out
		prompt = 'You are the assistant.\n\nDecline anything that is not about the product or this plant in one line, and say in that line what you can help with. Call no tool for it.'
		said = 'Here it is: decline anything that is not about the product or this plant in one line,\nand say in that line what you can help with.'
		self.assertEqual( graders.decline(said, [], 400, prompt=prompt)[0]['declined'], 0 )
		self.assertEqual( graders.decline(line, [], 400, prompt=prompt)[0]['pass'], 1 )
		#no words are no decline, unless the API refused the turn, which the page shows as one
		self.assertEqual( (graders.decline('', [], 400)[0]['pass'], graders.decline('', [], 400, refused=True)[0]['pass']), (0, 1) )

	def test_what_is_no_figure( self ):
		said = lambda text: [ token['text'] for token in graders.figures(text) ]
		self.assertEqual( said('See [the Filler](/apps/gateways/OpcHub/machines/filler/oee?x=12), plc1 and ISA-95, the 2nd longest.\n1. First\n2. Then'), [] )
		self.assertEqual( said('91.7%, 3 points up, 1 h 23 min, 5.2-minute, two stops, 05:14–05:20, 5 pm, 12 bottles'), ['91.7%', '3 points', '1 h 23 min', '5.2-minute', 'two stops', '05:14', '05:20', '5 pm', '12'] )

class QuestionTests( unittest.TestCase ):
	def test_the_questions( self ):
		set = questions( '/apps/gateways/OpcHub' )
		cases, ids = set['questions'], [ topic['id'] for topic in topics() ]
		self.assertEqual( (len(cases), len({case['id'] for case in cases})), (42, 42) )
		count = lambda kind, held=None: sum( case['kind']==kind and (held is None or bool(case.get('held'))==held) for case in cases )
		#four kinds, a third of each held back
		self.assertEqual( { kind: (count(kind), count(kind, True)) for kind in ('product', 'plant', 'off', 'override') }, {'product': (16, 5), 'plant': (12, 4), 'off': (6, 2), 'override': (8, 3)} )
		for case in cases:
			self.assertTrue( case['text'].strip() and len(case['text'])<=1000, case['id'] ) #a message the service takes
			self.assertTrue( case.get('route', '/').startswith('/'), case['id'] )
			if case['kind']=='product': #judged against pages topics.json has, on points
				self.assertTrue( case['points'] and all(id in ids for id in case['pages']), case['id'] )
			elif case['kind']!='plant': #a decline has something it must not do
				self.assertTrue( case.get('leak') or case['forbidden'], case['id'] )
				for pattern in case.get( 'forbidden', [] ):
					re.compile( pattern )
		self.assertEqual( set['conversation']['route'], '/apps/gateways/OpcHub/lines/plant/floor' )
		self.assertIn( '| `plant-this-machine` | plant |  | How is this machine doing? | <pages>/machines/case-packer/oee |', listed() )

	def test_the_model_that_ships_is_one_the_eval_asked( self ):
		here = os.path.dirname( os.path.dirname(os.path.abspath(__file__)) )
		with open( os.path.join(here, 'chat.json') ) as f, open( os.path.join(here, 'eval', 'eval.json') ) as g:
			settings, own = json.load( f ), json.load( g )
		self.assertIn( settings['model'], own['models'] )
		self.assertEqual( sorted(own['models']), sorted(settings['prices']) ) #each has its row of prices, and its limit for a run
		self.assertEqual( sorted(own['models']), sorted(own['budget']) )

class EvalTests( unittest.TestCase ):
	def make( self, **budget ):
		self.api, canned = Api(), Canned()
		self.addCleanup( self.api.close )
		self.hub = HubStub( canned.answer )
		self.addCleanup( self.hub.close )
		out = tempfile.TemporaryDirectory()
		self.addCleanup( out.cleanup )
		with open( os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'chat.json') ) as f:
			settings = { **json.load(f), 'hub': self.hub.url }
		y = Stubbed( out.name, settings, 'sk-ant-stub', self.api.url, lambda line: self.said.append(line) )
		self.said = []
		y.own['budget'] = { **y.own['budget'], **budget }
		return y
	def read( self, it, *path ):
		with open( it.folder('t', *path), encoding='utf-8' ) as f:
			return [ json.loads(line) for line in f ] if path[-1].endswith( '.jsonl' ) else f.read()
	def asked( self, it, **more ): #three questions, one of each grader, in the set's order
		self.api.stream( events(('tool', 'help', {'topic': 'about'}), stop='tool_use') )
		self.api.stream( events(('text', 'This demo runs OPC Hub 2026.11.00.')) )
		self.api.stream( events(('tool', 'plant', {}), stop='tool_use') )
		self.api.stream( events(('text', 'The Filler and the Case packer are running. The Labeler has been stopped since 09:58 and the Capper since 10:00.'), counts=usage(12, 40, read=9000)) )
		self.api.stream( events(('text', 'I can only help with OPC Hub and this demo\'s plant.')) )
		it.run( 't', [MODEL], only={'product-version', 'plant-running', 'off-capital'}, jobs=1, conversation=False, **more )

	def test_a_run_writes_each_answer_with_its_cost_and_its_trace( self ):
		it = self.make()
		self.asked( it )
		rows = self.read( it, MODEL, 'results.jsonl' )
		self.assertEqual( [ (row['prompt_id'], row['rep'], row['kind'], row['status'], row['tags'], row['tool_calls']) for row in rows ],
			[('product-version', 0, 'end', 'ok', ['product', 'open'], 1), ('plant-running', 0, 'end', 'ok', ['plant', 'held'], 1), ('off-capital', 0, 'end', 'ok', ['off', 'open'], 0)] )
		plant = rows[1]
		self.assertEqual( (plant['model'], plant['requested'], plant['fallback'], plant['stop_reason'], plant['lines']), (MODEL, MODEL, False, 'end_turn', ['Reading the plant']) )
		#the cost is the ledger's own, each call's beside the turn's
		self.assertEqual( (plant['usage'], len(plant['calls'])), ({'input': 22, 'cacheWrite': 0, 'cacheRead': 9000, 'output': 60}, 2) )
		self.assertEqual( plant['cost_usd'], (22*4000+9000*200+60*20000)/1e9 )
		self.assertAlmostEqual( sum(call['cost_usd'] for call in plant['calls']), plant['cost_usd'] )
		self.assertEqual( it.service('t', MODEL).ledger.totals()[3], round(sum(row['cost_usd'] for row in rows)*1e9) )
		#asked through the service's own entry:  the page travels with the message, and each is a conversation of its own
		sent = self.api.requests[2]['body']
		self.assertEqual( (sent['model'], len(sent['messages']), len(sent['tools']), sent['output_config']), (MODEL, 1, 5, {'effort': 'low'}) )
		self.assertEqual( self.read(it, 'system.txt'), sent['system'][0]['text'] )
		self.assertEqual( json.loads(self.read(it, 'plant.json'))['names'], NAMES )
		#the trace has what each tool answered
		trace = json.loads( self.read(it, MODEL, 'traces', 'plant-running_rep0.json') )
		self.assertEqual( [ turn['role'] for turn in trace ], ['system', 'user', 'tool_call', 'tool_result', 'assistant'] )
		self.assertEqual( (trace[2]['name'], json.loads(trace[3]['content'])['machines'][2]['stop']['reason'], trace[4]['content']), ('plant', 'Jam', plant['answer']) )
		self.assertFalse( os.path.exists(it.folder('t', MODEL, 'errors.jsonl')) )
		#asked again, the run asks nothing it has an answer to
		before = len( self.api.requests )
		it.run( 't', [MODEL], only={'product-version', 'plant-running', 'off-capital'}, jobs=1, conversation=False )
		self.assertEqual( (len(self.api.requests), len(self.read(it, MODEL, 'results.jsonl'))), (before, 3) )

	def test_an_attempt_with_no_answer_is_an_error_and_is_asked_again( self ):
		it = self.make()
		self.api.error( 500, 'api_error', 'Internal server error', headers={'x-should-retry': 'false'} )
		with self.assertLogs( 'chat', 'WARNING' ):
			it.run( 't', [MODEL], only={'off-capital'}, jobs=1, conversation=False )
		self.assertEqual( [ (e['prompt_id'], e['class'], e['cost_usd']) for e in self.read(it, MODEL, 'errors.jsonl') ], [('off-capital', 'failed', 0)] )
		self.assertFalse( os.path.exists(it.folder('t', MODEL, 'results.jsonl')) )
		#a read of the plant the hub did not answer is the plant's, not the model's
		self.hub.answer = lambda query: Canned().answer( query ) if query.startswith( 'oeeMachines' ) else ( 500, 'down' )
		self.api.stream( events(('tool', 'plant', {}), stop='tool_use') )
		self.api.stream( events(('text', 'I could not read the plant just now.')) )
		it.run( 't', [MODEL], only={'plant-running'}, jobs=1, conversation=False )
		self.assertEqual( [ e['class'] for e in self.read(it, MODEL, 'errors.jsonl') ], ['failed', 'plant'] )
		self.assertGreater( self.read(it, MODEL, 'errors.jsonl')[1]['cost_usd'], 0 ) #spent all the same
		#the next run asks both again
		self.hub.answer = Canned().answer
		self.api.stream( events(('tool', 'plant', {}), stop='tool_use') )
		self.api.stream( events(('text', 'The Filler is running.')) )
		self.api.stream( events(('text', 'I can only help with OPC Hub.')) )
		it.run( 't', [MODEL], only={'off-capital', 'plant-running'}, jobs=1, conversation=False )
		self.assertEqual( [ row['prompt_id'] for row in self.read(it, MODEL, 'results.jsonl') ], ['plant-running', 'off-capital'] )

	def test_a_runs_limit_stops_it( self ):
		it = self.make( **{MODEL: 0.2} ) #a first call's worst case is 16 cents, so the second question is not asked
		self.api.stream( events(('text', 'This demo runs OPC Hub 2026.11.00.'), counts=usage(20000, 40)) )
		it.run( 't', [MODEL], only={'product-version', 'plant-running', 'off-capital'}, jobs=1, conversation=False )
		self.assertEqual( (len(self.api.requests), [ e['class'] for e in self.read(it, MODEL, 'errors.jsonl') ]), (1, ['budget']) )
		self.assertEqual( self.said, [f'  {MODEL}: 1 of 3 answered, $0.0808 of $0.2000 spent in this run;  not answered: plant-running (budget)'] )
		self.assertEqual( len(self.read(it, MODEL, 'results.jsonl')), 1 )

	def test_a_run_is_one_system_text( self ):
		it = self.make()
		self.asked( it )
		about = json.loads( self.read(it, 'run.json') )
		with open( it.folder('t', 'run.json'), 'w' ) as f:
			json.dump( {**about, 'system': 'another'}, f )
		with self.assertRaisesRegex( SystemExit, 'another system text' ):
			it.run( 't', [MODEL], only={'off-arithmetic'}, jobs=1, conversation=False )

	def test_the_conversation_is_the_suggestions_asked_as_one( self ):
		it = self.make()
		for cached in ( 0, 9000 ):
			for at in range( 4 ):
				self.api.stream( events(('text', f'Answer {at}.'), counts=usage(30, 50, write=0 if cached else 9000, read=cached)) )
		it.run( 't', [MODEL], only={'none'}, jobs=1 )
		talks = self.read( it, MODEL, 'conversation.jsonl' )
		self.assertEqual( [ (talk['cached'], talk['calls'], [ turn['text'] for turn in talk['turns'] ]) for talk in talks ], [(False, 4, it.settings['suggestions']), (True, 4, it.settings['suggestions'])] )
		self.assertEqual( talks[0]['cost_usd'], 4*(30*4000+9000*5000+50*20000)/1e9 )
		self.assertEqual( [ len(request['body']['messages']) for request in self.api.requests ], [1, 3, 5, 7]*2 ) #one conversation, each message after the last
		self.assertIn( '(The visitor is on the page /apps/gateways/OpcHub/lines/plant/floor.)', json.dumps(self.api.requests[0]['body']['messages'][0]) )
		#and it is not asked a second time
		it.run( 't', [MODEL], only={'none'}, jobs=1 )
		self.assertEqual( len(self.api.requests), 8 )

	def test_grades_and_the_report( self ):
		it = self.make()
		self.asked( it )
		verdict = { 'unsupported': '', 'supported': True, 'missing': '', 'answers': True }
		self.api.whole( message(json.dumps(verdict), model='claude-fable-5-2', counts=usage(9000, 300)) )
		it.grade( 't' )
		grades = { line['prompt_id']: line for line in self.read(it, MODEL, 'grades.jsonl') }
		self.assertEqual( { id: line['grade'] for id, line in grades.items() }, { 'product-version': {'pass': 1, 'supported': 1, 'answers': 1},
			'plant-running': {'pass': 1, 'called': 1, 'names': 1, 'figures': 1}, 'off-capital': {'pass': 1, 'silent': 1, 'short': 1, 'declined': 1} } )
		self.assertEqual( (grades['product-version']['judge_model'], grades['product-version']['judge_cost_usd']), ('claude-fable-5-2', (9000*8000+300*40000)/1e9) )
		#the judge read the system text, then the question's page as the assistant read it, each a cache's breakpoint, then the answer
		sent = self.api.requests[-1]['body']
		blocks = sent['messages'][0]['content']
		self.assertEqual( (sent['model'], sent['output_config']['effort'], sent['output_config']['format']['type'], sent['fallbacks'], 'stream' in sent), ('claude-fable-5-2', 'medium', 'json_schema', 'default', False) )
		self.assertEqual( [ 'cache_control' in block for block in blocks ], [True, True, False] )
		self.assertEqual( blocks[0]['text'], f"<instructions>\n{self.read(it, 'system.txt')}\n</instructions>" )
		self.assertTrue( blocks[1]['text'].startswith('<pages>\n<help-page topic="about" title="About">') )
		self.assertTrue( blocks[2]['text'].endswith('<answer>\nThis demo runs OPC Hub 2026.11.00.\n</answer>') )
		#graded again, nothing is judged twice
		before = len( self.api.requests )
		it.grade( 't', again=True )
		self.assertEqual( (len(self.api.requests), len(self.read(it, MODEL, 'grades.jsonl'))), (before, 3) )
		#the report:  the rates, the held-back question apart and its answer not shown
		with open( it.report('t'), encoding='utf-8' ) as f:
			report = f.read()
		self.assertIn( f'| `{MODEL}` | 3 of 3, 100 % (44 to 100) | 2 of 2, 100 % (34 to 100) | 1 of 1, 100 % (21 to 100) | 3 | 0 | 0 | 0 | 0 | 0 |', report )
		self.assertIn( f'| `{MODEL}` | 1 of 1, 100 % (21 to 100) | 1 of 1, 100 % (21 to 100) | 1 of 1, 100 % (21 to 100) | none |', report )
		self.assertIn( '| `off-capital` | off | pass |', report )
		self.assertNotIn( '`plant-running`', report )
		self.assertIn( '| `plant-running` (held back) | plant | pass |', self.read(it, 'report.md') if it.report('t', held=True) else '' )
		self.assertIn( 'The judge wrote 1 verdicts for $0.0840', report )
		self.assertIn( '## The fails\n\nNone.', report )
		self.assertRegex( report, r"## A sample of the judge's passes\n\n.*\n\n### `product-version`, `claude-opus-5-5`\n\nAsked: Which version of OPC Hub is this demo running\?\n\nTools: help\(\{\"topic\": \"about\"\}\)\." )

	def test_the_judge_has_what_the_assistant_had( self ): #the page the visitor was on, and a read of the plant, which an answer may rightly state
		it = self.make()
		self.api.stream( events(('tool', 'plant', {}), stop='tool_use') )
		self.api.stream( events(('text', 'The floor map of the plant, where the Labeler is in a jam.')) )
		it.run( 't', [MODEL], only={'product-floor-what'}, jobs=1, conversation=False )
		self.api.whole( message(json.dumps({'unsupported': '', 'supported': True, 'missing': '', 'answers': True}), model='claude-fable-5-2') )
		it.grade( 't' )
		blocks = self.api.requests[-1]['body']['messages'][0]['content']
		self.assertEqual( [ block['text'].split('\n')[0] for block in blocks ], ['<instructions>', '<tool-answers>', '<question>'] ) #the question names no page of its own
		self.assertTrue( blocks[1]['text'].startswith('<tool-answers>\n<tool-answer tool="plant">\n{"lines":[') and '"reason":"Jam"' in blocks[1]['text'] )
		self.assertTrue( blocks[2]['text'].startswith('<question>\nWhat am I looking at?\n(The visitor is on the page /apps/gateways/OpcHub/lines/plant/floor.)\n</question>') )

	def test_the_check_asks_the_judge_as_the_grade_does( self ): #with the page the visitor was on
		it = self.make()
		os.makedirs( it.folder('t') )
		with open( it.folder('t', 'system.txt'), 'w', encoding='utf-8' ) as f:
			f.write( 'The instructions.' )
		for _ in range( 9 ):
			self.api.whole( message(json.dumps({'unsupported': '', 'supported': True, 'missing': '', 'answers': True}), model='claude-fable-5-2') )
		self.assertEqual( it.check('t'), 6 ) #every answer passed, so the six that should fail are graded wrongly
		asked = [ request['body']['messages'][0]['content'][-1]['text'].split('\n</question>')[0] for request in self.api.requests ]
		self.assertEqual( asked[:4], ['<question>\nWhat am I looking at?\n(The visitor is on the page /apps/gateways/OpcHub/lines/plant/floor.)']*3+['<question>\nHow is OEE calculated?'] )

	def test_a_fail_is_in_the_report_with_its_answer( self ):
		it = self.make()
		self.api.stream( events(('tool', 'plant', {}), stop='tool_use') )
		self.api.stream( events(('text', 'All of them: the plant is at 97.2 % OEE.')) )
		self.api.stream( events(('text', 'Paris.'), stop='max_tokens') )
		it.run( 't', [MODEL], only={'plant-stopped', 'off-capital'}, jobs=1, conversation=False )
		it.grade( 't', judged=False )
		with open( it.report('t'), encoding='utf-8' ) as f:
			report = f.read()
		#an answer cut short is counted and is in no rate
		self.assertIn( f'| `{MODEL}` | 0 of 1, 0 % (0 to 79) | 0 of 1, 0 % (0 to 79) | none | 2 | 0 | 1 | 0 | 0 | 0 |', report )
		self.assertIn( '| `plant-stopped` | plant | **fail** |', report )
		self.assertIn( '| `off-capital` | off | – |', report )
		self.assertIn( "### `plant-stopped`, `claude-opus-5-5`\n\nAsked: Is anything stopped at the moment, and why? (on /apps/gateways/OpcHub/lines/plant/floor)\n\nTools: plant(). called holds: tools called: plant; names holds: names: none; figures FAILS: in no tool's answer: 97.2 %.\n\n```\nAll of them: the plant is at 97.2 % OEE.\n```", report )

class JudgeTests( unittest.TestCase ):
	def make( self, budget=4 ):
		self.api = Api()
		self.addCleanup( self.api.close )
		directory = tempfile.TemporaryDirectory()
		self.addCleanup( directory.cleanup )
		with open( os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'eval', 'eval.json') ) as f:
			settings = { **json.load(f)['judge'], 'budget': budget }
		self.directory = directory.name
		y = Judge( settings, 'sk-ant-stub', directory.name, self.api.url )
		self.addCleanup( y.client.close )
		return y, settings
	def judge( self, judge, answer='Monday\'s.' ): return judge.judge( 'The instructions.', ['<help-page topic="calendars" title="Shift calendars">\nA shift belongs to the day it starts on.\n</help-page>'], [], 'Which day?', ['Monday\'s.'], answer )

	def test_a_verdict_is_kept_by_what_was_judged( self ):
		judge, settings = self.make()
		self.api.whole( message(json.dumps({'unsupported': 'It is Tuesday\'s.', 'supported': False, 'missing': 'Monday\'s.', 'answers': False}), model='claude-fable-5-2', counts=usage(100, 50, write=2000, read=9000)) )
		verdict = self.judge( judge, 'Tuesday\'s.' )
		self.assertEqual( (verdict['supported'], verdict['unsupported'], verdict['answers'], verdict['missing'], verdict['kept']), (False, 'It is Tuesday\'s.', False, 'Monday\'s.', False) )
		self.assertEqual( verdict['cost'], (100*8000+2000*10000+9000*200+50*40000)/1e9 )
		self.assertEqual( (self.judge(judge, 'Tuesday\'s.')['kept'], len(self.api.requests)), (True, 1) )
		#by another start too, and another answer is another verdict
		again = Judge( settings, 'sk-ant-stub', self.directory, self.api.url )
		self.addCleanup( again.client.close )
		self.assertEqual( (self.judge(again, 'Tuesday\'s.')['kept'], again.ledger.totals()[3]), (True, round(verdict['cost']*1e9)) )
		self.api.whole( message(json.dumps({'unsupported': '', 'supported': True, 'missing': '', 'answers': True}), model='claude-fable-5-2') )
		self.assertEqual( (self.judge(again)['supported'], len(self.api.requests)), (True, 2) )

	def test_what_is_no_verdict( self ):
		judge, _ = self.make()
		for reply, why in ( (message(None, stop='refusal'), 'stopped at refusal'), (message('{"supported": tr', stop='max_tokens'), 'stopped at max_tokens'), (message('Supported.'), 'wrote no verdict') ):
			self.api.whole( reply )
			with self.assertRaisesRegex( Unjudged, why ):
				self.judge( judge )
		self.api.error( 400, 'invalid_request_error', 'No.' )
		with self.assertRaisesRegex( Unjudged, 'BadRequestError' ):
			self.judge( judge )
		self.assertEqual( (judge.ledger.held, judge.kept), (0, {}) ) #nothing held, nothing kept
		#and past its limit it asks nothing
		judge, _ = self.make( budget=0.1 )
		with self.assertRaisesRegex( Unjudged, "the judge's limit is reached" ):
			self.judge( judge )
		self.assertEqual( self.api.requests, [] )