#pragma once
#include <deque>
#include <boost/asio/bind_executor.hpp>
#include <boost/asio/dispatch.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>
#include "usings.h"

namespace Jde::Web{
	constexpr auto CloseTimeout{ 5s };//how long an ending waits for what is outstanding - a write, the close handshake - before tearing down the transport.
	constexpr uint MaxWaiting{ 16*1024*1024 };//bytes queued behind the write in flight, past which the peer isn't reading and the stream is ended.

	//The half of a websocket stream that is the same on both sides:  the read loop, the write queue and the close state machine, all on
	//one strand.  The server's SocketStream<> and the client's ClientSocketStream<> are accept vs. connect/handshake adapters over it.
	//However a stream ends - Close, a read's error, a write's, the deadline, a peer that won't read - it ends in one OnClosed.
	//TWs: websocket::stream<>.  TSession: what a read, a queued frame and a close keep alive; handed back through the two hooks.
	template<class TWs, class TSession>
	struct SocketCore: std::enable_shared_from_this<SocketCore<TWs,TSession>>{
		using StrandType = net::strand<net::io_context::executor_type>;
		virtual ~SocketCore()=default;
		//Close early-returns on an already-closing stream without calling anyone's OnClosed, so callers that wait on it have to ask first.
		α IsClosing()Ι->bool{ return _closing.test(); }
	protected:
		//Every completion below is bound to strand, so wsArgs may put the stream on it (client) or on some other executor (server: moved from an http stream built on the accept executor).
		template<class... TArgs> SocketCore( StrandType strand, TArgs&&... wsArgs )ι:_strand{ move(strand) }, _ws{ FWD(wsArgs)... }{}
		α Opened( beast::error_code ec )ι->bool;//strand.  The websocket handshake's result;  false: closed meanwhile, which OnClosed tells the session.
		α Read( sp<TSession> session )ι->void;//any thread; once, after Opened.  Reads until the stream ends.
		α Write( string&& buffer, sp<TSession> session )ι->void;//any thread.
		//any thread; idempotent.  drain:  what is queued goes ahead of the close frame, within CloseTimeout, where otherwise it is dropped.
		α Close( sp<TSession> session, websocket::close_code code=websocket::close_code::normal, bool drain=false )ι->void;
		//strand.  One message, valid until the return.
		β OnRead( const sp<TSession>& session, std::span<uint8_t> message )ι->void=0;
		//strand.  The end of every stream that opened or was closed, exactly once, with no read or write of it outstanding.  reason:  the
		//read's or write's error, websocket::error::closed where the peer closed it;  after our own Close async_close's result, empty when
		//the stream never opened;  beast::error::timeout past the deadline;  no_buffer_space past MaxWaiting.
		β OnClosed( sp<TSession> session, beast::error_code reason )ι->void=0;

		StrandType _strand;//serializes every op on _ws: the ioc is multithreaded and beast streams aren't thread-safe, so Close (shutdown thread) would otherwise race read/write handlers.
		TWs _ws;
		beast::flat_buffer _buffer;//strand-confined.  The message being read.
	private:
		//All strand.
		α DoRead( sp<TSession> session )ι->void;
		α DoWrite()ι->void;//Starts the queue head; its completion starts the next.
		α DoNextWrite()ι->void{ _waiting -= _writeQueue.front().Size(); DoWrite(); }//of a frame that waited.
		α Fail( sp<TSession> session, beast::error_code ec )ι->void;//ends the stream without a close handshake.
		α DoClose()ι->void;//The next step of an ending, if what is outstanding allows one:  run when one starts and by every completion after that.
		α StartDeadline()ι->void;
		α CloseTransport()ι->void{ _transportClosed = true; beast::get_lowest_layer( _ws ).close(); }//what is outstanding completes with an error.
		α SetReason( beast::error_code ec )ι->void{ if( !_reason || _reason==net::error::operation_aborted ) _reason = ec; }//beast gives the error to one of a read and a write, and operation_aborted to the other.

		//#9: a strand-confined write queue, where a CoLock used to be.  The lock was held from before async_write until its
		//completion handler, and a *contended* Lock() resumes its waiter through CoLock::Clear's Post() - the raw io_context -
		//so the next beast op was initiated off-strand, possibly while the strand ran a read's completion.  beast streams are not
		//thread-safe.  The queue expresses the same rule (beast allows one outstanding write-type op) without ever leaving the
		//strand: everything below is touched only from a handler on _strand, so there is no lock to contend and no hop back.
		struct WriteItem{
			WriteItem( string&& buffer, sp<TSession>&& session )ι:Buffer{ move(buffer) }, Session{ move(session) }{}
			α Size()Ι->uint{ return sizeof(WriteItem)+Buffer.size(); }
			string Buffer;
			sp<TSession> Session;//keeps a queued frame's session alive, as the old completion-handler capture did.
		};
		std::deque<WriteItem> _writeQueue;//strand-confined.  deque, not vector: async_write holds a reference into front() while later frames are appended behind it.
		uint _waiting{};//strand-confined.  Size of the queue behind its head:  a frame of any size goes when none waits.
		bool _open{};//strand-confined. Handshake completed - async_close is only valid on an open stream.
		bool _reading{};//strand-confined. An async_read is outstanding.
		bool _writing{};//strand-confined. An async_write is outstanding - beast forbids a second write-type op (async_close included) until it completes.  This is what the CoLock expressed.
		bool _shaking{};//strand-confined. An async_close is outstanding.
		bool _transportClosed{};//strand-confined. No close handshake is possible, and what is outstanding is about to complete.
		bool _closed{};//strand-confined. OnClosed has run.
		sp<TSession> _closeSession;//strand-confined. Held from the start of an ending until OnClosed, which may have to wait out a write.
		websocket::close_code _closeCode{ websocket::close_code::normal };//strand-confined. Parked until the close actually starts.
		bool _drain{};//strand-confined. Close's.
		beast::error_code _reason;//strand-confined. OnClosed's.
		optional<net::steady_timer> _closeDeadline;//strand-confined.
		std::atomic_flag _closing;//An ending has started - makes Close idempotent & drops later reads/writes.  Atomic, not strand-confined: set by Close on the caller's thread and read off-strand through IsClosing().
	};

#define $ template<class TWs, class TSession> auto SocketCore<TWs,TSession>
	$::Opened( beast::error_code ec )ι->bool{
		_open = !ec;
		return !IsClosing();
	}

	$::Read( sp<TSession> session )ι->void{
		net::dispatch( _strand, [this, self=this->shared_from_this(), session=move(session)]()mutable{//self keeps the stream alive across the hop - OnClose can drop the session's ref while we're queued.
			if( !IsClosing() )
				DoRead( move(session) );
		});
	}

	$::DoRead( sp<TSession> session )ι->void{
		_reading = true;
		_ws.async_read( _buffer, net::bind_executor(_strand, [this, self=this->shared_from_this(), session=move(session)]( beast::error_code ec, uint )mutable{
			_reading = false;
			if( ec && !_shaking && !_transportClosed )//else we ended the read, and the reason is known or async_close's result.
				Fail( move(session), ec );
			else if( IsClosing() )
				DoClose();//the message, if there is one, is dropped.
			else{
				OnRead( session, {(uint8_t*)_buffer.data().data(), _buffer.size()} );
				_buffer.clear();
				if( !IsClosing() )
					DoRead( move(session) );
			}
		}) );
	}

	$::Write( string&& buffer, sp<TSession> session )ι->void{
		net::dispatch( _strand, [this, self=this->shared_from_this(), item=WriteItem{move(buffer), move(session)}]()mutable{
			if( IsClosing() )
				return;//a close frame is itself a write-type op, so nothing may be initiated once Close has started.
			if( !_writing ){
				_writeQueue.push_back( move(item) );
				DoWrite();
			}
			else if( _waiting && _waiting+item.Size()>MaxWaiting )//no close frame:  it would wait behind the same peer.
				Fail( move(item.Session), net::error::no_buffer_space );
			else{//the in-flight write's completion picks this up.
				_waiting += item.Size();
				_writeQueue.push_back( move(item) );
			}
		});
	}

	//One outstanding async_write at a time - the queue is what serializes them, and its completion drives the next.
	$::DoWrite()ι->void{
		_writing = true;
		_ws.async_write( net::buffer(_writeQueue.front().Buffer), net::bind_executor(_strand, [this, self=this->shared_from_this()]( beast::error_code ec, uint )mutable{
			auto session = move( _writeQueue.front().Session );
			_writeQueue.pop_front();
			_writing = false;
			if( ec )
				Fail( move(session), ec );
			else if( IsClosing() )
				DoClose();
			else if( !_writeQueue.empty() )
				DoNextWrite();
		}) );
	}

	$::Close( sp<TSession> session, websocket::close_code code, bool drain )ι->void{
		if( _closing.test_and_set() )
			return;//already closing - a second async_close would overlap the first (write-type op).
		net::dispatch( _strand, [this, self=this->shared_from_this(), session=move(session), code, drain]()mutable{
			if( _closed )
				return;//a read or a write failed ahead of this hop.
			_closeCode = code;
			_drain = drain;
			if( !_closeSession )
				_closeSession = move( session );
			DoClose();
		});
	}

	$::Fail( sp<TSession> session, beast::error_code ec )ι->void{
		_closing.test_and_set();
		SetReason( ec );
		if( !_closeSession )
			_closeSession = move( session );
		if( ec==net::error::operation_aborted && _reading )
			StartDeadline();//the read has the reason, and may still be answering the peer's close frame.
		else
			CloseTransport();
		DoClose();
	}

	$::DoClose()ι->void{
		if( !_closeSession )
			return;//Close's hop is queued behind us, or OnClosed has run.
		//A close frame is a write: a peer that stopped reading (TCP backpressure) would stall it - or the write it is queued
		//behind - indefinitely, so OnClosed never fires: the server wedges shutdown at the executor drain and the client
		//(#13) hangs IClientSocketSession::Shutdown's BlockAwait.
		if( _open && !_transportClosed )
			StartDeadline();
		if( _writing || _shaking )
			return;
		if( _drain && !_writeQueue.empty() && !_transportClosed && !_reason )
			return DoNextWrite();
		_writeQueue.clear();//nothing queued can go out now - drop the frames, and the session refs they hold, here rather than at destruction.
		if( _open && !_transportClosed && !_reason ){
			_shaking = true;
			_ws.async_close( _closeCode, net::bind_executor(_strand, [this, self=this->shared_from_this()]( beast::error_code ec )mutable{
				_shaking = false;
				SetReason( ec );
				CloseTransport();
				DoClose();
			}) );
			return;
		}
		if( !_open )
			CloseTransport();//aborts the pending accept/connect;  Opened answers its completion.
		if( _reading )
			return;
		if( _closeDeadline )
			_closeDeadline->cancel();
		_closed = true;
		OnClosed( move(_closeSession), _reason );
	}

	$::StartDeadline()ι->void{
		if( _closeDeadline )
			return;
		_closeDeadline.emplace( _strand, CloseTimeout );
		_closeDeadline->async_wait( net::bind_executor(_strand, [this, self=this->shared_from_this()]( beast::error_code ec ){
			if( ec || _closed )
				return;//ended in time.
			SetReason( beast::error::timeout );
			CloseTransport();//DoClose finishes when the aborted op completes.
		}) );
	}
#undef $
}