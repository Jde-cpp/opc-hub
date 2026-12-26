#include "Streams.h"
#include <jde/web/server/IWebsocketSession.h>
#include <jde/web/server/HttpRequest.h>
#include <jde/web/server/Server.h>

namespace Jde::Web::Server{
	template<class TStream>
	SocketStream<TStream>::SocketStream( typename TStream::next_layer_type&& next, beast::flat_buffer&& buffer )ι:
		Core{ net::make_strand(next.get_executor().get_inner_executor()), move(next) }
	{
		this->_buffer = move( buffer );
		_ws.binary( true );
	}

#define $ template<class TStream> auto SocketStream<TStream>
	$::DoAccept( TRequestType req, sp<IWebsocketSession> session )ι->void{
		net::dispatch( _strand, [this, self=this->shared_from_this(), req=move(req), session=move(session)]()mutable{
			if( this->IsClosing() )
				return;
			_ws.set_option( websocket::stream_base::timeout::suggested(beast::role_type::server) );
			//#16: Beast defaults this to 16 MB, so the socket accepted a query three orders of magnitude past what the http
			//path allows - and the parser recursed through all of it on an 8 MB io thread stack.
			//web-review3 #14: its own limit now, not /graphql's.  A socket message is not an http body - sharing the body cap
			//made any RemoteLog backlog past 10 KB permanently undeliverable.
			_ws.read_message_max( Server::SocketMessageMax() );
			_ws.set_option( websocket::stream_base::decorator( []( websocket::response_type& res ){
				res.set( http::field::server, ServerVersion(IsSsl) );
			}) );
			_ws.async_accept( req, net::bind_executor(_strand, [this, self, session]( beast::error_code ec ){
				if( this->Opened(ec) )
					session->OnAccept( ec );
			}) );
		});
	}

	$::OnRead( const sp<IWebsocketSession>& session, std::span<uint8_t> message )ι->void{
		session->OnRead( (const char*)message.data(), message.size() );
	}

	$::OnClosed( sp<IWebsocketSession> session, beast::error_code reason )ι->void{
		if( reason )
			CodeException{ static_cast<std::error_code>(reason), ELogTags::SocketServerRead, Ƒ("[{:x}]Server::OnClosed", session->Id()), ErrorSeverity(reason, EErrorRole::SocketServer) };
		session->OnClose();
	}
#undef $
	template struct SocketStream<websocket::stream<StreamType>>;
	template struct SocketStream<websocket::stream<beast::ssl_stream<StreamType>>>;
}