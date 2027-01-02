#include <jde/app/client/clientSubscriptions.h>
#include <jde/ql/types/Subscription.h>
#include <jde/app/client/IAppClient.h>

#define let const auto
namespace Jde::App::Client{
	static constexpr ELogTags _subTags{ ELogTags::QL | ELogTags::Client };
	static vector<Subscriptions::Request> _requests; static std::mutex _requestMutex;
	constexpr uint _maxReplayFailures{ 3 };
	Ω findRequest( vector<Subscriptions::Request>& requests, const IAppClient* client, const sp<QL::IListener>& listener, str query, const jobject& variables )ι->vector<Subscriptions::Request>::iterator{
		return find_if( requests, [&](let& r){ return r.Client==client && r.Listener==listener && r.Query==query && r.Variables==variables; } );
	}
	α Subscriptions::Remember( const IAppClient* client, string query, jobject variables, sp<QL::IListener> listener )ι->void{
		lg _{ _requestMutex };
		auto p = findRequest( _requests, client, listener, query, variables );
		if( p==_requests.end() )
			_requests.push_back( Request{client, move(query), move(variables), move(listener)} );
		else
			p->Failures = 0;//L5: this only runs on an ack, so reaching here is the server accepting the request - the count starts over.
	}
	α Subscriptions::Clear()ι->void{
		lg _{ _requestMutex };
		_requests.clear();
	}
	α Subscriptions::NoteReplayFailure( const Request& request )ι->bool{
		lg _{ _requestMutex };
		auto p = findRequest( _requests, request.Client, request.Listener, request.Query, request.Variables );
		if( p==_requests.end() )
			return false;//dropped already, by another session's replay.
		if( ++p->Failures<_maxReplayFailures )
			return false;
		_requests.erase( p );
		return true;
	}
	α Subscriptions::Remembered()ι->vector<Request>{
		lg _{ _requestMutex };
		return _requests;
	}
	//Subscribe only builds the await - the write happens when it is suspended on - so each one has to be awaited, and that
	//has to happen off the connect path.  Sequential rather than fanned out: they share one socket, and an ack has to land
	//before the next request reuses the id space.
	Ω replay( sp<IAppClient> client, vector<Subscriptions::Request> requests, function<void()> replayed )ι->Web::Client::ClientSocketAwait<jarray>::Task{
		uint done{};
		for( let& r : requests ){
			try{
				co_await client->Subscribe( string{r.Query}, r.Variables, r.Listener );
				++done;
			}
			catch( runtime_error& e ){
				//A session that died mid-replay fails the request in flight and, "Not connected.", each one after it:  none was refused, and
				//the next session replays them all.
				let dropped = client->Connected() && Subscriptions::NoteReplayFailure( r );
				//One LOG rather than an if/else: the level macros expand to an `if`, so a bare `else` after one binds to theirs.
				LOG( dropped ? ELogLevel::Error : ELogLevel::Warning, _subTags, "Could not replay subscription '{}'{}: {}", r.Query, dropped ? Ƒ(" - dropped, refused on {} consecutive replays", _maxReplayFailures) : string{}, e.what() );
			}
		}
		INFOT( _subTags, "Replayed {} of {} subscription request(s) on the new session.", done, requests.size() );
		if( replayed )
			replayed();
	}
	α Subscriptions::Replay( sp<IAppClient> client, function<void()> replayed )ι->uint{
		auto requests = Remembered();
		std::erase_if( requests, [&]( let& r ){ return r.Client!=client.get(); } );//another client's are its own session's to carry.
		let count = (uint)requests.size();
		replay( move(client), move(requests), move(replayed) );
		return count;
	}
}