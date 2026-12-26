#include <jde/web/client/socket/IClientSocketSession.h>
#include <jde/fwk/co/BlockAwait.h>
#include <jde/fwk/process/execution.h>

namespace Jde{
	constexpr ELogTags _connectTag{ ELogTags::Socket | ELogTags::Client };
	constexpr ELogTags _connectPedanticTag{ ELogTags::Socket | ELogTags::Client | ELogTags::Pedantic };
	constexpr ELogTags _writeTag{ ELogTags::SocketClientWrite };
	constexpr ELogTags _readTag{ ELogTags::SocketClientRead };
}
namespace Jde::Web::Client{
	α IClientSocketSession::Shutdown( bool terminate, SL sl )ι->void{
		if( _ioContext ){
			TRACET( _connectTag, "[{}]Client::Shutdown: {}", hex(Id()), Host() );
			BlockAwait( Close(terminate, sl) );
		}
	}

	α IClientSocketSession::Send( sp<IClientSocketSession> session, string frame, RequestId requestId, PendingTask task, SL sl )ι->void{
		session->_tasks.emplace( requestId, move(task) );
		session->AddTimeout( requestId, sl );
		session->Write( move(frame) );
	}

	α IClientSocketSession::PopTask( RequestId requestId )ι->PendingTask{
		PendingTask y;
		_tasks.erase_if( requestId, [&y](auto&& kv){ y = move(kv.second); return true; } );//Subscriptions aren't in tasks.
		CancelTimeout( requestId );//answered - stop its deadline from holding the io_context for the rest of the timeout.
		return y;
	}
	α IClientSocketSession::CancelTimeout( RequestId requestId )ι->void{
		_timeouts.visit( requestId, [](auto&& kv){ kv.second.Cancel(); } );//AddTimeout's own resumption erases the entry.
	}
	α IClientSocketSession::CancelTimeouts()ι->void{
		_timeouts.visit_all( [](auto&& kv){ kv.second.Cancel(); } );
	}
	//60s: long enough that a slow query is not mistaken for a dead peer, short enough that a stranded caller does not wait out the
	//process.  Whether it is right depends on the workload, hence the setting - a legitimate query that outlives it takes the
	//session down and reconnects, which is worse than waiting.
	Duration _socketRequestTimeout{};
	Ω requestTimeout()ι->Duration{
		auto value = _socketRequestTimeout;
		if( value==Duration::zero() )
			_socketRequestTimeout = value = Settings::FindDuration( "/web/client/socketRequestTimeout" ).value_or( std::chrono::seconds(60) );
		return value;
	}

	α IClientSocketSession::CloseOnError( string reason, SL sl )ι->void{
		Exception{ sl, ELogLevel::Error, "[{}]Closing socket: {}", Ƒ("{:x}", Id()), reason };
		if( auto stream = StreamPtr(); stream )
			stream->Close( shared_from_this(), false, sl );//OnClose drains _tasks with the close reason.
		else
			//#15: no stream, so nothing was going to drain _tasks.  This is the *recovery* path - AddTimeout calls it precisely
			//because a request went unanswered
			CloseTasks( net::error::not_connected );
	}

	α IClientSocketSession::AddTimeout( RequestId requestId, SL sl )ι->SessionTask{
		const auto timeout = requestTimeout();
		DurationTimer timer{ timeout, sl };
		//Registered before the first suspend, which is before Send writes the request, so no reply can
		//arrive ahead of the entry PopTask cancels through.  Waiting the timer out instead is not free: a pending asio timer is
		//work, and io_context::run - hence Process::Shutdown - blocks on it.  A process that exited within the timeout of its
		//last request therefore sat out the remainder and was killed by the shutdown watchdog (emulator-review #11).
		//By its own canceller:  a request reusing the id - a probe under a live subscription's - may arrive before this one's
		//cancelled wait resumes, and neither its entry nor its task is this one's.
		const auto canceller = timer.Canceller();
		const auto mine = [&]( const auto& kv ){ return kv.second==canceller; };
		_timeouts.insert_or_assign( requestId, canceller );
		if( !HasTask(requestId) ){//CloseTasks ran between Send's emplace and the one above:  it failed the request and found no timer to cancel.
			_timeouts.erase_if( requestId, mine );
			co_return;
		}
		const auto waited = co_await timer;
		_timeouts.erase_if( requestId, mine );
		if( !waited || !HasTask(requestId) )
			co_return;//answered, or already failed with the session.
		CloseOnError( Ƒ("request {} unanswered after {}", hex(requestId), Chrono::ToString(timeout)), sl );
	}

	α IClientSocketSession::CloseTasks( beast::error_code ec )ι->void{
		CancelTimeouts();//the socket is gone; nothing these guard can still be answered, and each one is live io_context work.
		vector<PendingTask> tasks;
		_tasks.erase_if( [&tasks]( auto&& kv ){ tasks.push_back( move(kv.second) ); return true; } );
		for( auto& task : tasks ){//failed outside the map:  a resumed caller may issue its next request, and the map cannot be entered from its own visitor.
			auto e = ec ? up<Exception>{ mu<CodeException>(static_cast<std::error_code>(ec), ELogTags::SocketClientWrite, ELogLevel::NoLog) } : mu<Exception>( "Session closed.", ELogLevel::NoLog );
			e->SetHttpStatus( EHttpStatus::ServiceUnavailable );//unanswered, which is no answer:  Server::CredentialStatus tells a login's by it.
			task.Fail( move(*e) );
		}
	}

	CreateClientSocketSessionAwait::CreateClientSocketSessionAwait( sp<IClientSocketSession> session, string host, PortType port, string target, SL sl )ι:
		base{ sl },
		_session{ session },
		_host{ host },
		_port{ port },
		_target{ move(target) }
	{}

	α CreateClientSocketSessionAwait::Suspend()ι->void{
		const auto session = move( _session );//Run hands _h to the strand, which may end us before it returns.
		session->Run( move(_host), _port, move(_target), _h );
	}

	α IClientSocketSession::Strand()Ι->optional<net::strand<net::io_context::executor_type>>{
		const auto stream = StreamPtr();
		return stream ? stream->Strand() : optional<net::strand<net::io_context::executor_type>>{};
	}
	atomic<RequestId> _requestId{ 1 };
	α IClientSocketSession::NextRequestId()ι->RequestId{ return _requestId++; }

	IClientSocketSession::IClientSocketSession( sp<net::io_context> ioc, optional<ssl::context>& ctx )ι:
		_stream{ IClientSocketStream::Create(*ioc, ctx) },
		_ioContext{ ioc }
	{}

	α IClientSocketSession::Run( string host, PortType port, string target, CreateClientSocketSessionAwait::Handle h )ι->void{ // Start the asynchronous operation
		_host = host;
		_target = target.empty() ? "/" : move(target);
		TRACET( _connectPedanticTag, "[{}:{}]resolve socket.", _host, port );
		auto resolve = [this, self=shared_from_this(), port=std::to_string(port), h]{
			_connectHandle = h;
			if( auto stream = StreamPtr(); stream && !stream->IsClosing() )
				stream->Resolve( _host, port, self );
			else
				FailConnect( net::error::operation_aborted, _connectTag );
		};
		if( auto stream = StreamPtr(); stream )
			stream->Post( move(resolve) );
		else//closed already, so no strand;  posted, as we're in the caller's await_suspend.
			Post( move(resolve) );
	}

	α IClientSocketSession::FailConnect( beast::error_code ec, ELogTags tags, SL sl )ι->void{
		CodeException e{ static_cast<std::error_code>(ec), tags, ErrorSeverity(ec, EErrorRole::SocketClient), sl };
		if( auto h = std::exchange(_connectHandle, nullptr); h ){
			h.promise().SetExp( move(e) );
			h.resume();
		}
	}

	α IClientSocketSession::OnResolve( beast::error_code ec, tcp::resolver::results_type results )ι->void{
		if( ec )
			return FailConnect( ec, _writeTag );
		TRACET( _connectPedanticTag, "[{}]resolve succeeded.", _host );
		if( auto stream = StreamPtr(); stream )
			stream->OnResolve( results, shared_from_this() );
	}

	α IClientSocketSession::OnConnect( beast::error_code ec, tcp::resolver::results_type::endpoint_type ep )ι->void{
		if( ec )
			return FailConnect( ec, _readTag );
		TRACET( _connectPedanticTag, "[{}]connect succeeded.", _host );
		if( auto stream = StreamPtr(); stream )
			stream->OnConnect( ep, _host, shared_from_this() );
	}

	α IClientSocketSession::OnSslHandshake( beast::error_code ec )ι->void{
		if( ec )
			return FailConnect( ec, _readTag );
		TRACET( _connectPedanticTag, "[{}]SslHandshake succeeded.", _host );
		if( auto stream = StreamPtr(); stream )
			stream->AfterHandshake( _host, shared_from_this() );
	}

	α IClientSocketSession::OnHandshake( beast::error_code ec )ι->void{
		if( ec )
			return FailConnect( ec, _readTag );
		DBGT( _connectTag, "[{}]OnHandshake succeeded. Calling read.", _host );
		if( auto h = std::exchange(_connectHandle, nullptr); h )
			h.resume();
		if( auto stream = StreamPtr(); stream )
			stream->Read( shared_from_this() );
	}
	α IClientSocketSession::Write( string&& m )ι->void{
		//the hot cross-thread case: a caller writing while a close is running on the strand used to dereference a nulled _stream.
		if( auto stream = StreamPtr(); stream ){
			stream->AsyncWrite( move(m), shared_from_this() );
			return;
		}
		//#15: the frame used to be dropped here in silence, while Send had already registered the request in _tasks - so
		//nothing could ever answer it.  Everything pending is equally undeliverable once the stream is gone; fail it now rather
		//than leave the caller to the request timeout (and, before the fix above, to nothing at all).
		//Posted, not inline: Write is reached from ClientSocketAwait::Suspend, i.e. from inside await_suspend, and resuming the
		//caller there re-enters a coroutine that has not finished suspending - the trap CloseClientSocketSessionAwait::await_ready
		//documents.  The post lets await_suspend return first.
		DBGT( _writeTag, "[{}]Write on a closed session - failing the pending request(s).", hex(Id()) );
		Post( [self=shared_from_this()]{ self->CloseTasks( net::error::not_connected ); } );
	}

	//Nothing to wait on: no stream, or a close already running.  OnClose resumes the *first* waiter alone, and
	//ClientSocketStream::Close early-returns on _closing without completing anyone's await, so a second caller would wait out the
	//process.
	//Answered here rather than resuming from Suspend: calling Resume() inside await_suspend re-enters a coroutine that has not
	//finished suspending.
	α CloseClientSocketSessionAwait::await_ready()ι->bool{
		auto stream = _session->StreamPtr();
		return !stream || stream->IsClosing();
	}
	//Decided on the stream's strand, where OnClose runs:  a stream still the session's and not closing is closed, and its OnClose
	//resumes us;  otherwise a close ran or is running, as await_ready would now answer, and we resume from the strand.  Decided
	//here instead, a server's close could reach OnClose between await_ready and this, and the handle was left where nothing
	//resumes it - SessionMapTests.RemoveExistingEvicts' TearDown waited out the run.
	α CloseClientSocketSessionAwait::Suspend()ι->void{
		auto stream = _session->StreamPtr();
		if( !stream ){//OnClose ran since await_ready.
			Post( move(_h) );
			return;
		}
		stream->Post( [session=_session, stream, terminate=_terminate, h=_h]{
			if( session->StreamPtr()==stream && !stream->IsClosing() ){
				session->_closeHandle = h;
				stream->Close( session, terminate );
			}
			else
				h.resume();
		} );
	}
	α IClientSocketSession::OnClose( beast::error_code ec )ι->void{
		if( ec )
			CodeException{ static_cast<std::error_code>(ec), _readTag, Ƒ("[{}]Client::OnClose: {}", hex(Id()), _host), ErrorSeverity(ec, EErrorRole::SocketClient) };
		else
			DBGT( _connectTag, "[{}]Client::OnClose: {}", hex(Id()), _host );
		if( _connectHandle )//closed before the handshake was done.
			FailConnect( ec ? ec : net::error::operation_aborted, _connectTag );
		{//ahead of CloseTasks, so a request registered after it is failed by its Write.
			lg _{ _streamMutex };
			_stream = nullptr;
		}
		CloseTasks( ec );
		if( _closeHandle )
			_closeHandle.resume();
		_closeHandle = nullptr;
		_ioContext = nullptr;
	}
}