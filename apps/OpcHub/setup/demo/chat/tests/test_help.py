import glob, json, os, re, shutil, subprocess, sys, tempfile, unittest
from help import Help, PAGES, differences, lay, topics, version
from tests.stubs import Api, REPO, events, service

ASK = [ {'type': 'text', 'text': 'Can a flow be tried on last week before it runs?'} ]

class HelpTests( unittest.TestCase ):
	def make( self ):
		self.api = Api()
		self.addCleanup( self.api.close )
		self.service = service( self, self.api )
		self.events = []
		return self.service.model
	def emit( self, event, data ): self.events.append( (event, data) )
	def tree( self ): #a checkout's help files alone, to add to and take from
		directory = tempfile.TemporaryDirectory()
		self.addCleanup( directory.cleanup )
		for topic in topics():
			os.makedirs( os.path.dirname(os.path.join(directory.name, topic['file'])), exist_ok=True )
			shutil.copy( os.path.join(REPO, topic['file']), os.path.join(directory.name, topic['file']) )
		shutil.copy( os.path.join(REPO, 'CMakePresets.common.json'), directory.name )
		return directory.name

	def test_the_system_text_is_the_same_bytes_at_each_start( self ):
		sent = []
		for _ in range( 2 ): #two starts, a request of each
			model = self.make()
			self.api.stream( events(('text', 'Yes.')) )
			self.assertEqual( model.turn([], ASK, self.emit).kind, 'end' )
			sent.append( self.api.requests[0]['body']['system'] )
		self.assertEqual( sent[0][0]['text'].encode(), sent[1][0]['text'].encode() )
		self.assertEqual( (len(sent[0]), sent[0][0]['cache_control']), (1, {'type': 'ephemeral'}) ) #one block, the breakpoint at its end
		text = sent[0][0]['text']
		with open( os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'chat-prompt.md'), encoding='utf-8' ) as f:
			self.assertTrue( text.startswith(f.read().strip()+'\n\n<help-page topic="overview" title="Overview">\n# Overview\n') )
		#the three pages whole, in topics.json's order, then the list of the other nine
		self.assertEqual( re.findall(r'<help-page topic="([^"]+)"', text), ['overview', 'gateways/oee', 'gateways/floor'] )
		with open( os.path.join(REPO, 'web/opc/control/src/assets/help/oee.md'), encoding='utf-8' ) as f:
			self.assertIn( f.read().strip()+'\n</help-page>', text )
		listed = text[text.index( '<help-topics>' ):]
		self.assertEqual( re.findall(r'^- `([^`]+)`: ', listed, re.M), ['navigation', 'lists', 'gateways', 'gateways/groups', 'gateways/flows', 'access', 'apps', 'calendars', 'about'] )
		self.assertTrue( text.endswith('where the source is, and the licence.\n</help-topics>') )
		self.assertNotIn( '{{', text )

	def test_topics_json_and_the_help_files_agree_both_ways( self ):
		self.assertEqual( differences(REPO), [] )
		self.assertEqual( len(topics()), 12 )
		tree = self.tree()
		self.assertEqual( differences(tree), [] )
		with open( os.path.join(tree, 'web/opc/control/src/assets/help/alarms.md'), 'w' ) as f: #a page added to the help with no line in topics.json
			f.write( '# Alarms' )
		self.assertEqual( differences(tree), ['web/opc/control/src/assets/help/alarms.md has no entry in topics.json'] )
		os.remove( os.path.join(tree, 'web/opc/control/src/assets/help/alarms.md') )
		os.remove( os.path.join(tree, 'web/opc/site/assets/help/about.md') ) #and an entry whose file is gone
		self.assertEqual( differences(tree), ["topics.json's 'about' names web/opc/site/assets/help/about.md, which is no help file of the repository"] )
		twice = [ *topics(), {'id': 'about', 'file': 'web/spa/control/src/assets/help/oee.md', 'covers': ''} ] #the copy is flat, a page by its file's name
		self.assertEqual( differences(REPO, twice)[1:], ["topics.json has the id 'about' twice", "topics.json has the file name 'oee.md' twice"] )

	def test_a_topics_id_is_the_sites( self ): #an answer links a page as /help/<id>, which is the site's route for it
		site = {}
		for path in [ *glob.glob(os.path.join(REPO, 'web/*/control/src/lib/**/*help-topics.ts'), recursive=True), os.path.join(REPO, 'web/opc/site/app/app.config.ts') ]:
			with open( path, encoding='utf-8' ) as f:
				site.update( re.findall(r"\bid: '([^']+)'[^}]*?\burl: 'assets/[^']*/help/([^']+\.md)'", f.read()) )
		self.assertEqual( site, { topic['id']: os.path.basename(topic['file']) for topic in topics() } )

	def test_help_answers_a_page( self ):
		model = self.make()
		self.api.stream( events(('tool', 'help', {'topic': 'gateways/flows'}), stop='tool_use') )
		self.api.stream( events(('text', 'Yes:  Replay, on its Versions tab.')) )
		turn = model.turn( [], ASK, self.emit )
		self.assertEqual( (turn.kind, turn.tools, self.events[0]), ('end', ['help'], ('tool', {'line': 'Reading the help on Flows'})) )
		result = self.api.requests[1]['body']['messages'][2]['content'][0]
		with open( os.path.join(REPO, 'web/opc/control/src/assets/help/flows.md'), encoding='utf-8' ) as f:
			self.assertEqual( (result.get('is_error'), result['content']), (None, f'<help-page topic="gateways/flows" title="Flows">\n{f.read().strip()}\n</help-page>') )
		self.assertEqual( len(self.service.hub.queries), 1 ) #the list, read at the start:  the plant is not read for a page
		#a page's link names it too, and its {{version}} is the release's
		pages = self.service.help
		self.assertEqual( pages.read('/help/gateways/flows'), result['content'] )
		for link in ( '/help/gateways/flows#replay', 'help/gateways/flows', '/help/gateways/flows?tab=versions' ): #with a heading's anchor, as the pages link one
			self.assertEqual( pages.read(link), result['content'], link )
		self.assertIn( f'OPC Hub, version **{version(REPO)}**.', pages.read('about') )
		#a page the system text carries is not sent again
		self.assertEqual( pages.read('gateways/oee'), 'The OEE page is in your instructions already, whole.' )

	def test_an_id_that_is_no_topics_answers_the_list( self ):
		model = self.make()
		self.api.stream( events(('tool', 'help', {'topic': 'flows'}), stop='tool_use') )
		self.api.stream( events(('text', 'Yes.')) )
		self.assertEqual( model.turn([], ASK, self.emit).kind, 'end' )
		self.assertEqual( self.events[0], ('tool', {'line': 'Reading the help'}) )
		result = self.api.requests[1]['body']['messages'][2]['content'][0]
		self.assertTrue( result['is_error'] )
		self.assertTrue( result['content'].startswith("'flows' is no help topic.  The topics the tool reads:\n- `navigation`: Navigation.  ") )
		self.assertEqual( re.findall(r'^- `([^`]+)`: ', result['content'], re.M), [ id for id, topic in self.service.help.topics.items() if not topic.get('prompt') ] )

	def test_the_tarballs_copy_is_the_checkouts_text( self ):
		directory = tempfile.TemporaryDirectory()
		self.addCleanup( directory.cleanup )
		copy = os.path.join( directory.name, 'chat', 'help' )
		lay( REPO, copy )
		self.assertEqual( sorted(os.listdir(copy)), sorted(os.path.basename(topic['file']) for topic in topics()) )
		self.assertEqual( Help(copy=copy).system().encode(), Help(REPO).system().encode() )
		self.assertEqual( Help(copy=copy).read('about'), Help(REPO).read('about') )
		#where the two disagree, nothing is copied
		tree = self.tree()
		with open( os.path.join(tree, 'web/spa/control/src/assets/help/keys.md'), 'w' ) as f:
			f.write( '# Keys' )
		with self.assertRaisesRegex( ValueError, r'keys\.md has no entry in topics\.json' ):
			lay( tree, os.path.join(directory.name, 'again') )
		self.assertFalse( os.path.exists(os.path.join(directory.name, 'again')) )
		#the version is the checkout's JDE_VERSION, the one its site shows, as build-demo.sh lays it
		tree = self.tree()
		presets = os.path.join( tree, 'CMakePresets.common.json' )
		with open( presets, encoding='utf-8' ) as f:
			text = re.sub( r'("JDE_VERSION":\s*")[^"]*', r'\g<1>2031.01.02', f.read() )
		with open( presets, 'w', encoding='utf-8' ) as f:
			f.write( text )
		laid = os.path.join( directory.name, 'laid' )
		subprocess.run( [sys.executable, '-B', os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'help.py'), 'lay', tree, laid], check=True )
		with open( os.path.join(laid, 'about.md'), encoding='utf-8' ) as f:
			self.assertIn( 'OPC Hub, version **2031.01.02**.', f.read() )