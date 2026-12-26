#include "SubscribeLog.h"
#include <jde/fwk/process/thread.h>
#include <jde/ql/types/Subscription.h>
#include <jde/app/log/LogFilter.h>
#include <jde/web/server/IWebsocketSession.h>

#define let const auto

namespace Jde::App::Server{
	using Web::Server::IWebsocketSession; using Web::Server::SocketId;
	struct SessionSubscription{
		SocketId Socket;
		wp<IWebsocketSession> Session;//weak:  a line's thread, holding who knows what lock, can be the last to let go of a snapshot.
		QL::Subscription Sub;
		LogFilter Filter;//Sub's arguments.
		function<bool(ProgInstPK)> MayRead;//the Gate's answer for this subscriber;  empty = every entry.
	};

	//What the subscriptions ask of the logger's levels, as parts of them (TagLevels):  a line takes the lowest level of any part, so
	//each has one, with a level for every tag it names, as a line needs only one of them to match.  own:  the levels without any.
	Ω floors( const TagLevels& own, const vector<sp<const SessionSubscription>>& subs )ι->vector<TagLevels>{
		vector<TagLevels> y;
		for( let& s : subs ){
			let minLevel = s->Filter.MinLevel();
			if( !minLevel )
				continue;//no line passes.
			let level = *minLevel;
			let tags = s->Filter.Tags();
			if( own.DefaultLevel()<=level && std::ranges::none_of(own.Levels, [=]( let& kv ){ return kv.second>level; }) )
				continue;//they let its lines through already.
			TagLevels part;
			part.Default = tags==ELogTags::All ? level : ELogLevel::NoLog;
			for( let& [set, configured] : own.Levels ){
				if( configured==ELogLevel::NoLog )//turned off in the settings:  no subscription turns it on.
					part.Levels.emplace( set, configured );
			}
			for( auto bits = tags==ELogTags::All ? 0 : underlying(tags); bits; bits &= bits-1 )
				part.Levels.try_emplace( (ELogTags)(bits & (~bits+1)), level );
			if( !std::ranges::contains(y, part) )
				y.push_back( move(part) );
		}
		return y;
	}

	thread_local bool _writing{};
	SubscribeLog::SubscribeLog( jobject settings, const uint32& appPK, const ConnectionPK& connectionPK, Gate gate )ε:
		ILogger{ "SubscribeLog", move(settings) },
		_appPK( appPK ),
		_connectionPK( connectionPK ),
		_gate{ move(gate) },
		_subs{ ms<Subscriptions>() },
		_thread{ [this]( std::stop_token stop ){ Deliver(stop); } }
	{}

	α SubscribeLog::Shutdown( bool, SL )ι->void{
		//Not Update:  the levels would be rebuilt over a list of loggers that is itself being torn down, and no longer matter.
		auto subs = ms<const Subscriptions>();
		{
			ul _{ _mutex };
			_subs.swap( subs );
		}
		{
			std::lock_guard _{ _queueMutex };
			_queue.clear();
		}
		if( _thread.joinable() && _thread.get_id()!=std::this_thread::get_id() ){
			_thread.request_stop();
			_thread.join();
		}
	}

	//The levels follow from the subscriptions there are, so the last to go leaves the settings' own.  They are taken from the
	//snapshot current once Edit has its lock, not from this call's:  of two at once, the later edit sees both.
	α SubscribeLog::Update( const function<bool(Subscriptions&)>& edit )ι->void{
		sp<const Subscriptions> replaced;//let go of outside the lock.
		{
			ul _{ _mutex };
			auto subs = ms<Subscriptions>( *_subs );
			if( !edit(*subs) )
				return;
			replaced = std::exchange( _subs, move(subs) );
		}
		Edit( [this]( TagLevels& overrides ){
			auto own = Effective();
			own.Parts.clear();//the last Update's.
			overrides.Parts = floors( own, *Current() );
		} );
	}

	α SubscribeLog::Unsubscribe( SocketId socketId, const vector<QL::SubscriptionId>& ids )ι->void{
		Update( [&]( Subscriptions& subs ){
			return std::erase_if( subs, [&]( let& s ){ return s->Socket==socketId && ( ids.empty() || std::ranges::contains(ids, s->Sub.Id) ); } )>0;
		} );
	}

	α SubscribeLog::Add( sp<IWebsocketSession> session, vector<QL::Subscription>&& subs, UserPK executer )ε->void{
		let mayRead = _gate ? _gate( executer ) : function<bool(ProgInstPK)>{};
		Subscriptions added;
		for( auto& sub : subs ){
			LogFilter filter{ sub.Fields };
			added.push_back( ms<SessionSubscription>(session->Id(), session, move(sub), move(filter), mayRead) );
		}
		Update( [&]( Subscriptions& current ){
			current.insert( current.end(), added.begin(), added.end() );
			return !added.empty();
		} );
	}

	struct LiveLine final : LogLine{
		LiveLine( const Logging::Entry& e, ProgramPK appPK, ProgInstPK instancePK )ι:
			LogLine{ e.Time, e.Level, e.Tags, e.Line, e.UserPK, appPK, instancePK }, _entry{ e }{}
		α TemplateId()Ι->uuid override{ return _entry.Id(); }
		α Text()Ι->string override{ return string{ _entry.Text() }; }
		α Message()Ι->string override{ return _entry.Message(); }
		α Args()Ι->vector<string> override{
			vector<string> y;
			for( let& arg : _entry.Arguments )
				y.push_back( Logging::ArgText(arg) );
			return y;
		}
		α FileId()Ι->uuid override{ return _entry.FileId(); }
		α File()Ι->string override{ return string{ _entry.File() }; }
		α FunctionId()Ι->uuid override{ return _entry.FunctionId(); }
		α Function()Ι->string override{ return string{ _entry.Function() }; }
	private:
		const Logging::Entry& _entry;
	};
	struct WriteGuard final : noncopyable{
		WriteGuard()ι{ _writing = true; }
		~WriteGuard(){ _writing = false; }
	};
	α SubscribeLog::Write( const Logging::Record& r )ι->void{
		if( _writing )
			return;//re-entered while matching, or logged on the delivery thread - by a session's WriteSubscription or a gate:  the subscriber does not want its delivery echoed back to it, and dispatching it would not terminate.
		let subs = Current();
		if( subs->empty() )
			return;
		WriteGuard guard;
		let& m = r.Entry();
		let appPK = r.AppPK ? r.AppPK : _appPK;//a forwarded entry's origin, otherwise this process.
		let connectionPK = r.AppPK ? (ConnectionPK)r.InstancePK : _connectionPK;
		let forwarded = r.AppPK && r.InstancePK && ( appPK!=_appPK || connectionPK!=_connectionPK );//as ProtoLog stores it.
		const LiveLine line{ m, forwarded ? appPK : 0, forwarded ? connectionPK : 0 };
		Subscriptions matches;
		for( let& s : *subs ){
			if( s->Filter.Test(line) )
				matches.push_back( s );
		}
		if( matches.empty() )
			return;
		auto entry = m;
		entry.OwnNames();//the delivery can come after a FreeLibrary of the library that logged it.
		{
			std::lock_guard _{ _queueMutex };
			_queue.push_back( {move(entry), appPK, connectionPK, move(matches)} );
		}
		_cv.notify_one();
	}
	α SubscribeLog::Deliver( std::stop_token stop )ι->void{
		Thread::SetName( "SubscribeLog" );
		_writing = true;//for the thread's life:  what a delivery logs goes to the other loggers, not back into the queue.
		vector<Delivery> batch;
		while( true ){
			{
				std::unique_lock l{ _queueMutex };
				if( !_cv.wait(l, stop, [this]{ return !_queue.empty(); }) )
					return;
				batch.swap( _queue );
			}
			for( let& d : batch ){
				for( let& s : d.Matches ){
					if( let session = s->Session.lock(); session && (!s->MayRead || s->MayRead(d.ConnectionPK)) )//ConnectionPK:  the instance's pk, as Logging::Log passes it.
						session->WriteSubscription( d.AppPK, d.ConnectionPK, d.Entry, s->Sub );
				}
			}
			batch.clear();
		}
	}
}