#include <jde/web/client/socket/ClientSocketStream.h>
#include <jde/web/SocketCore.h>
#include <jde/web/client/ClientSsl.h>
#include <jde/web/client/socket/IClientSocketSession.h>
#include "webClientUtils.h"

#define let const auto
namespace Jde::Web{
	static const string _userAgent{ Ƒ("({})Jde.Web.Client - {}", Process::ProductVersion, BOOST_BEAST_VERSION) };
	static const string _sslUserAgent{ Ƒ("({})Jde.Web.Client SSL - {}", Process::ProductVersion, BOOST_BEAST_VERSION) };
	α Client::UserAgent( bool ssl )ι->str{ return ssl ? _sslUserAgent : _userAgent; }

namespace Client{
	constexpr ELogTags _connectTag{ ELogTags::Socket | ELogTags::Client };

	//TWs: websocket::stream<beast::tcp_stream> | SslSocketStream, explicitly instantiated for both below.
	//The read loop, write queue & close state machine are SocketCore's, shared with the server; this adds connect/handshake.
	template<class TWs>
	struct ClientSocketStream final: IClientSocketStream, SocketCore<TWs,IClientSocketSession>{
		using Core = SocketCore<TWs,IClientSocketSession>;
		//_ws and _resolver live on the strand, so the resolve/connect/handshake completions run there unbound.
		ClientSocketStream( typename Core::StrandType strand, auto&... ctx )ι:Core{ strand, typename Core::StrandType{strand}, ctx... }, _resolver{ strand }{ _ws.binary( true ); }

		α Resolve( str host, str port, sp<IClientSocketSession> session )ι->void override{ _resolver.async_resolve( host, port, beast::bind_front_handler(&IClientSocketSession::OnResolve, move(session)) ); }
		α OnResolve( tcp::resolver::results_type results, sp<IClientSocketSession> session )ι->void override;
		α OnConnect( tcp::resolver::results_type::endpoint_type ep, string& host, sp<IClientSocketSession> session )ι->void override;
		α AfterHandshake( const string& host, sp<IClientSocketSession> session )ι->void override;
		α Read( sp<IClientSocketSession> session )ι->void override{ Core::Read( move(session) ); }
		α AsyncWrite( string buffer, sp<IClientSocketSession> session )ι->void override{ Core::Write( move(buffer), move(session) ); }
		α Close( sp<IClientSocketSession> session, bool terminate, SL sl )ι->void override;
		α IsSsl()Ι->bool override{ return _isSsl; }
		α IsClosing()Ι->bool override{ return Core::IsClosing(); }
		α Strand()Ι->const typename Core::StrandType& override{ return Core::_strand; }
		α Post( function<void()>&& f )ι->void override{ net::post( Core::_strand, [self=this->shared_from_this(), f=move(f)]{ f(); } ); }
	private:
		static constexpr bool _isSsl = std::is_same_v<TWs,SslSocketStream>;
		α OnRead( const sp<IClientSocketSession>& session, std::span<uint8_t> message )ι->void override;
		α OnClosed( sp<IClientSocketSession> session, beast::error_code reason )ι->void override;
		using Core::_ws;
		tcp::resolver _resolver;
	};

	α IClientSocketStream::Create( net::io_context& ioc, optional<ssl::context>& ctx )ι->sp<IClientSocketStream>{
		auto strand = net::make_strand( ioc );
		if( ctx )
			return ms<ClientSocketStream<SslSocketStream>>( move(strand), *ctx );
		return ms<ClientSocketStream<websocket::stream<beast::tcp_stream>>>( move(strand) );
	}

#define $ template<class TWs> auto ClientSocketStream<TWs>
	$::OnResolve( tcp::resolver::results_type results, sp<IClientSocketSession> session )ι->void{
		auto endpoints = PreferV4( results );// async_connect walks endpoints serially; try IPv4 first to avoid dead-IPv6 connect stalls (see PreferV4).
		beast::get_lowest_layer( _ws ).expires_after( std::chrono::seconds(30) );
		beast::get_lowest_layer( _ws ).async_connect( endpoints, beast::bind_front_handler(&IClientSocketSession::OnConnect, session) );// Make the connection on the IP address we get from a lookup
	}

	$::OnConnect( tcp::resolver::results_type::endpoint_type ep, string& host, sp<IClientSocketSession> session )ι->void{
		if constexpr( _isSsl ){
			beast::get_lowest_layer( _ws ).expires_after( std::chrono::seconds(30) );// Set a timeout on the operation
			if( !SSL_set_tlsext_host_name(_ws.next_layer().native_handle(), host.c_str()) ){// Set SNI Hostname (many hosts need this to handshake successfully)
				session->OnSslHandshake( beast::error_code(static_cast<int>(::ERR_get_error()), net::error::get_ssl_category()) );
				return;
			}
			Ssl::SetVerifyHost( _ws.next_layer(), host );//C1: bind the peer's certificate to the host we dialled, not just to a trusted anchor.
			host += ':' + std::to_string( ep.port() ); // Update the _host string. This will provide the value of the Host HTTP header during the WebSocket handshake. See https://tools.ietf.org/html/rfc7230#section-5.4
			_ws.next_layer().async_handshake( ssl::stream_base::client, beast::bind_front_handler( &IClientSocketSession::OnSslHandshake, session) );
		}
		else{
			host += ':' + std::to_string( ep.port() );// Update the host string. This will provide the value of the Host HTTP header during the WebSocket handshake.  See https://tools.ietf.org/html/rfc7230#section-5.4
			AfterHandshake( host, session );
		}
	}
	$::AfterHandshake( const string& host, sp<IClientSocketSession> session )ι->void{
		beast::get_lowest_layer( _ws ).expires_never();// Turn off the timeout on the tcp_stream, because the websocket stream has its own timeout system.
		_ws.set_option( websocket::stream_base::timeout::suggested(beast::role_type::client) );// Set suggested timeout settings for the websocket
		string userAgent = UserAgent( _isSsl );
		_ws.set_option(websocket::stream_base::decorator( [userAgent](websocket::request_type& req){// Set a decorator to change the User-Agent of the handshake
			req.set( http::field::user_agent, userAgent );
		}));
		_ws.async_handshake( host, session->_target, [this, self=this->shared_from_this(), session]( beast::error_code ec ){// Perform the websocket handshake - the session's target, "/" unless it asked for a path.
			if( this->Opened(ec) )
				session->OnHandshake( ec );
		} );
	}

	//Drained, terminate or not:  what was written before the close is the caller's last, as RemoteLog's lines of a shutdown.
	$::Close( sp<IClientSocketSession> session, bool terminate, SL )ι->void{
		if( !IsClosing() )
			DBGT( _connectTag, "[{}]Client::Close: {}", hex(session->Id()), session->Host() );
		Core::Close( move(session), terminate ? websocket::close_code::going_away : websocket::close_code::normal, true );
	}

	$::OnRead( const sp<IClientSocketSession>& session, std::span<uint8_t> message )ι->void{
		session->OnReadData( message );
	}

	//The session's OnClose is what completes CloseClientSocketSessionAwait.
	$::OnClosed( sp<IClientSocketSession> session, beast::error_code reason )ι->void{
		session->OnClose( reason );
	}
#undef $
	template struct ClientSocketStream<websocket::stream<beast::tcp_stream>>;
	template struct ClientSocketStream<SslSocketStream>;
}}