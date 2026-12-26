#include <jde/web/usings.h>
#include <boost/beast/ssl.hpp>
#include <jde/fwk/settings.h>

namespace Jde{
	static optional<uint16> _maxLogLength;
	α Web::MaxLogLength()ι->uint16{
		if( !_maxLogLength )
			_maxLogLength = Settings::FindNumber<uint16>( "/http/maxLogLength" ).value_or( 255 );
		return *_maxLogLength;
	}

	//compare codes, not ec.value(): values are only unique within a category, and beast's end_of_stream, asio's stream_truncated
	//and errno's EPERM are all 1.  switching on the value quieted normal keep-alive closes only by that collision, and equally
	//dropped a genuine category-1 error to Trace.
	α Web::ErrorSeverity( beast::error_code ec, EErrorRole role )ι->ELogLevel{
		using enum ELogLevel;
		switch( role ){
		case EErrorRole::HttpServerRead:
			if( ec==net::error::operation_aborted || ec==beast::error::timeout || ec==net::error::connection_reset )//a browser's spare connection, opened ahead and never used, ends in the timeout, or in a reset where TLS 1.3's session tickets are left unread.
				return Debug;
			if( ec==http::error::end_of_stream )//peer closed a keep-alive connection - how a session normally ends.
				return Trace;
			if( ec==ssl::error::stream_truncated )//an SSL "short read": peer closed without performing the required closing handshake.
				return Trace;
			//ERR_SSL_SSLV3_ALERT_CERTIFICATE_UNKNOWN: the client doesn't trust the certificate.  openssl packs its own codes and asio
			//has no enumerator to name them, so this one is matched on category+value.
			if( ec.category()==net::error::get_ssl_category() && ec.value()==0xA000416 )
				return Trace;
			return Error;
		case EErrorRole::HttpServerWrite:
			return ec==beast::error::timeout ? Debug : Error;
		case EErrorRole::SocketServer:
			return ec==net::error::no_buffer_space ? Warning : Debug;//how a peer's socket ends - closed, timeout, reset - is routine here, but for one we ended since its peer didn't read (SocketCore's MaxWaiting).
		case EErrorRole::SocketClient:
			if( ec==net::error::operation_aborted || ec==websocket::error::closed )
				return Debug;
			if( ec==net::error::eof || ec==net::error::connection_reset )//server down.
				return Information;
			return Error;
		case EErrorRole::HttpClientShutdown:
			return ec==net::error::eof || ec==beast::errc::not_connected ? NoLog : Trace;//the peer closed first, or the connection never came up.
		}
		return Error;
	}
}