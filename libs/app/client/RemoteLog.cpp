#include <jde/app/client/RemoteLog.h>
#include <jde/app/log/LogSettingsAwait.h>
#include <jde/fwk/process/process.h>
#include <jde/app/client/IAppClient.h>

#define let const auto

namespace Jde::App::Client{
	RemoteLog::RemoteLog( const jobject& settings, sp<IAppClient> client )ι:
		BufferedLogger{ "RemoteLog", settings, Json::FindNumber<uint32>(settings, "maxEntries").value_or(10'000) },
		_client{ move(client) },
		_maxBatch{ std::max<uint32>(Json::FindNumber<uint32>(settings, "maxBatch").value_or(100), 1) }{
		Process::AddShutdown( this );
	}
	RemoteLog::~RemoteLog(){
		Process::RemoveShutdown( this );//first: the ctor registered a raw `this`, and nothing else takes it back out.
		Stop();
	}
	//SIGTERM, terminate, is systemctl's ordinary stop, so it sends its last lines too.  The client's own shutdown, which follows,
	//writes what is queued before it closes the socket.
	α RemoteLog::Shutdown( bool, SL )ι->void{
		StopTimer();
		Drain( 1s );//a round under way, whose batches go ahead of these.
		_mutex.lock();
		Flush();
		ul _{ _mutex };
		_client = nullptr;
	}
	α RemoteLog::Init( sp<IAppClient> client )ι->void{
		SetLogTarget( "appServer", []()ι->LogLevels*{ return Logging::FindLogger<RemoteLog>(); } );
		Logging::Add<RemoteLog>( "remote", move(client) );
	}

	α RemoteLog::Write( const Logging::Record& r )ι->void{
		if( !empty(r.Tags & _tags) )//recursion guard
			return;
		auto entry = r.Entry();//before the lock:  the first logger to ask formats the arguments.
		entry.OwnNames();//the send can come after a FreeLibrary of the library that logged it.
		bool firstDrop;
		{
			ul _{ _mutex };
			if( !_client )
				return;
			_entries.push_back( move(entry) );
			firstDrop = Cap();
			ArmTimer();
		}
		if( firstDrop )//once per outage, not once per entry.
			WARN( "Remote log buffer passed {} entries - the app server is not taking them.  Dropping the oldest.", MaxSize() );
	}
	α RemoteLog::Drop()ι->uint{
		let drop = _entries.size()/2;
		_entries.erase( _entries.begin(), _entries.begin()+drop );
		return drop;
	}
	//At most what the entry adds to its batch (Log.proto):  its fields, and each string as though the session hadn't sent it.
	Ω wireSize( const Logging::Entry& e )ι->uint{
		uint y = 256+e.Text().size()+e.File().size()+e.Function().size();
		for( let& arg : e.Arguments ){
			let text = std::get_if<string>( &arg );
			y += 16+( text ? text->size() : 0 );
		}
		return y;
	}
	α RemoteLog::Flush()ι->void{
		if( _entries.empty() || !_client || !_client->Connected() ){
			_mutex.unlock();
			return;
		}
		auto entries = move( _entries );
		_entries.clear();//a moved-from vector is only "valid but unspecified", and the round's Size() reads it next.
		let client = _client;
		let dropped = TakeDropped();
		_mutex.unlock();
		if( dropped )//outside the lock, and after the swap, so the count reported is the one this batch leaves behind.
			WARN( "Remote log dropped {} entries while the app server was unreachable.", dropped );
		if( let tooLarge = std::erase_if( entries, []( let& e ){ return wireSize(e)>MaxBatchBytes; } ); tooLarge )
			WARN( "Remote log left out {} entries of more than {} bytes, which the app server may not read.", tooLarge, MaxBatchBytes );
		for( auto begin = entries.begin(); begin!=entries.end(); ){
			auto end = begin;
			for( uint bytes{}; end!=entries.end() && (uint)(end-begin)<_maxBatch && (bytes+=wireSize(*end))<=MaxBatchBytes; )
				++end;
			if( !client->Write({std::make_move_iterator(begin), std::make_move_iterator(end)}) ){
				WARN( "Remote log lost {} entries - the session closed before the batch reached it.", entries.end()-begin );
				break;//the session is gone; every remaining batch would fail the same way.
			}
			begin = end;
		}
	}
}