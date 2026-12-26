#pragma once
#include <boost/asio/post.hpp>
#include <boost/beast/ssl/ssl_stream.hpp>
#include <jde/web/SocketCore.h>
#include <jde/web/server/usings.h>

namespace Jde::Web::Server{
	struct IWebsocketSession;
	//Non-template handle held by IWebsocketSession; SocketStream<TStream> supplies the beast ops.
	struct ISocketStream{
		virtual ~ISocketStream()=default;
		β Write( string&& buffer, sp<IWebsocketSession> session )ι->void=0;
		β DoAccept( TRequestType request, sp<IWebsocketSession> session )ι->void=0;
		β Read( sp<IWebsocketSession> session )ι->void=0;//starts the read loop.
		β Close( sp<IWebsocketSession> session )ι->void=0;
		β Strand()ι->const net::strand<io_executor>& =0;
	};

	//TStream: websocket::stream<StreamType> | websocket::stream<beast::ssl_stream<StreamType>>.  Bodies live in Streams.cpp, explicitly instantiated for both.
	//The read loop, write queue & close state machine are SocketCore's, shared with the client; this adds the accept.
	template<class TStream>
	struct SocketStream final: ISocketStream, SocketCore<TStream,IWebsocketSession>{
		using Core = SocketCore<TStream,IWebsocketSession>;
		static constexpr bool IsSsl = std::is_same_v<TStream, websocket::stream<beast::ssl_stream<StreamType>>>;
		SocketStream( typename TStream::next_layer_type&& next, beast::flat_buffer&& buffer )ι;//next, buffer: the connection's (ServerImpl.cpp), whose request asked for the upgrade.
		α Write( string&& buffer, sp<IWebsocketSession> session )ι->void override{ Core::Write( move(buffer), move(session) ); }
		α DoAccept( TRequestType request, sp<IWebsocketSession> session )ι->void override;
		α Read( sp<IWebsocketSession> session )ι->void override{ Core::Read( move(session) ); }
		α Close( sp<IWebsocketSession> session )ι->void override{ Core::Close( move(session) ); }
		α Strand()ι->const net::strand<io_executor>& override{ return _strand; }
	private:
		α OnRead( const sp<IWebsocketSession>& session, std::span<uint8_t> message )ι->void override;
		α OnClosed( sp<IWebsocketSession> session, beast::error_code reason )ι->void override;
		using Core::_strand; using Core::_ws;
	};
}