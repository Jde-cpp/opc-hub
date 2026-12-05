#!/usr/bin/env python3
# The chat service's help (docs/chat/spec.md *What it knows*;  plan.md Phase 3):  topics.json's pages, the system text made of
# chat-prompt.md, the pages it carries whole and the list of the rest, and the `help` tool's answer.  The pages are the
# tarball's copy, help/ beside this file, which build-demo.sh lays through `lay` below, or a checkout's own, read in place.
# Nothing here changes between two starts of one release:  the system text is the same bytes each time, which is what the
# API's cache needs.
#   help.py lay <repo> <dir>             copy the repository's pages into <dir>, flat, {{version}} filled in with its version,
#                                        the one its site shows.  It fails, and copies nothing, where a help file of the
#                                        repository has no entry in topics.json, or an entry has no file
#   help.py check <repo>                 that check alone
import glob, json, os, re, sys
from plant import Refused

HERE = os.path.dirname( os.path.abspath(__file__) )
#where the repository keeps a help page (web/CLAUDE.md *Help content*):  each library's, and the site's
PAGES = ( 'web/*/control/src/assets/help/*.md', 'web/opc/site/assets/help/*.md' )

def topics():
	with open( os.path.join(HERE, 'topics.json'), encoding='utf-8' ) as f:
		return json.load( f )
#The version a checkout's site shows, the libraries' and the services' one (build-deb.sh reads it so).
def version( repo ):
	with open( os.path.join(repo, 'CMakePresets.common.json'), encoding='utf-8' ) as f:
		found = re.search( r'"JDE_VERSION":\s*"([^"]*)"', f.read() )
	if not found:
		raise ValueError( f'no JDE_VERSION in {repo}/CMakePresets.common.json' )
	return found[1]
#What topics.json and a checkout's help files disagree on, a sentence each:  nothing where they agree, both ways.
def differences( repo, listed=None ):
	listed = topics() if listed is None else listed
	files = sorted( os.path.relpath(path, repo).replace(os.sep, '/') for pattern in PAGES for path in glob.glob(os.path.join(repo, pattern)) )
	named = [ topic['file'] for topic in listed ]
	y = [ f'{file} has no entry in topics.json' for file in files if file not in named ]
	y += [ f"topics.json's '{topic['id']}' names {topic['file']}, which is no help file of the repository" for topic in listed if topic['file'] not in files ]
	for key, of in ( ('id', lambda topic: topic['id']), ('file name', lambda topic: os.path.basename(topic['file'])) ): #the copy is flat
		seen = [ of(topic) for topic in listed ]
		y += [ f"topics.json has the {key} '{value}' twice" for value in sorted(set(seen)) if seen.count(value)>1 ]
	return y
#The repository's pages into `directory`, each by its file's name, as the release has them, with the version its site shows.
def lay( repo, directory ):
	if found := differences( repo ):
		raise ValueError( ';  '.join(found) )
	release = version( repo )
	os.makedirs( directory, exist_ok=True )
	for topic in topics():
		with open( os.path.join(repo, topic['file']), encoding='utf-8' ) as f:
			text = f.read()
		with open( os.path.join(directory, os.path.basename(topic['file'])), 'w', encoding='utf-8' ) as f:
			f.write( text.replace('{{version}}', release) )

class Help:
	#repo: a checkout's root, whose pages and version are read in place;  None for the copy `lay` made, help/ beside this file.
	def __init__( self, repo=None, copy=os.path.join(HERE, 'help') ):
		release = version( repo ) if repo else None
		self.topics, self.pages = {}, {}
		for topic in topics():
			with open( os.path.join(repo, topic['file']) if repo else os.path.join(copy, os.path.basename(topic['file'])), encoding='utf-8' ) as f:
				text = f.read().strip()
			title = re.match( r'#\s+(.+)', text )
			self.topics[topic['id']] = { **topic, 'title': title[1].strip() if title else topic['id'] }
			self.pages[topic['id']] = text.replace( '{{version}}', release ) if repo else text
	#A page as the model reads it, in the system text and from the tool alike.
	def page( self, id ):
		return f'<help-page topic="{id}" title="{self.topics[id]["title"]}">\n{self.pages[id]}\n</help-page>'
	#The pages the system text does not carry, a line each.
	def listing( self ):
		return '\n'.join( f"- `{id}`: {topic['title']}.  {topic['covers']}" for id, topic in self.topics.items() if not topic.get('prompt') )
	#The system text:  the prompt, the pages it carries whole and the list of the rest, in topics.json's order.
	def system( self ):
		with open( os.path.join(HERE, 'chat-prompt.md'), encoding='utf-8' ) as f:
			prompt = f.read().strip()
		return '\n\n'.join( [prompt, *(self.page(id) for id, topic in self.topics.items() if topic.get('prompt')), f'<help-topics>\n{self.listing()}\n</help-topics>'] )
	def find( self, topic ): #an id as the model gave it, or as a link has it, /help/gateways/flows#replay
		return self.topics.get( re.split(r'[#?]', topic.strip().lower())[0].strip('/').removeprefix('help/').strip('/') ) if isinstance( topic, str ) else None
	#The `help` tool's answer:  the page.  An id that is no topic's is refused with the list, so the model can correct itself.
	def read( self, topic ):
		found = self.find( topic )
		if found is None:
			raise Refused( f"'{topic}' is no help topic.  The topics the tool reads:\n{self.listing()}" )
		if found.get( 'prompt' ):
			return f"The {found['title']} page is in your instructions already, whole."
		return self.page( found['id'] )
	#What the panel shows while the tool reads, such as "Reading the help on Flows".
	def line( self, given ):
		found = self.find( given.get('topic') ) if isinstance( given, dict ) else None
		return f"Reading the help on {found['title']}" if found else 'Reading the help'

def main():
	if len( sys.argv )==3 and sys.argv[1]=='check':
		found = differences( sys.argv[2] )
	elif len( sys.argv )==4 and sys.argv[1]=='lay':
		found = differences( sys.argv[2] )
		if not found:
			lay( *sys.argv[2:] )
	else:
		sys.exit( 'usage: help.py lay <repo> <dir> | help.py check <repo>' )
	if found:
		sys.exit( 'help.py: '+'\nhelp.py: '.join(found) )

if __name__=='__main__':
	main()