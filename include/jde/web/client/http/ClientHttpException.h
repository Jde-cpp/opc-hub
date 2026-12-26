#pragma once
#include "../usings.h"

namespace Jde::Web::Client{
	struct ClientHttpException : CodeException{
		ClientHttpException( beast::error_code ec, ELogLevel level=ELogLevel::Debug, SRCE )ι;
		ClientHttpException( beast::error_code ec, str host, PortType port={}, ELogLevel level=ELogLevel::Debug, SRCE )ι;
		ClientHttpException( beast::error_code ec, str host, str target, PortType port, ELogLevel level=ELogLevel::Debug, SRCE )ι;
		ClientHttpException( ClientHttpException&& e )ι:CodeException{ move(e) }, Host{ e.Host }, Target{ e.Target }, Port{ e.Port }{}
		ClientHttpException( const ClientHttpException& e )ι=default;

		α SslStreamTruncated()ι{ return _errorCode.category()==ssl::error::get_stream_category() && _errorCode.value()==ssl::error::stream_truncated; }
		α BodyTooLarge()Ι{ return _errorCode.value()==(int)http::error::body_limit && sv{_errorCode.category().name()}=="beast.http"; }//the answer is past HttpAwaitArgs' MaxBody or MaxInflated:  the same again, however often it is asked for.  The category by its name:  a DLL boundary gives beast's two std::error_category objects, unequal by address.
		α Move()ι->up<Exception> override{ return mu<ClientHttpException>(move(*this)); }
		[[noreturn]] α Throw()->void override;//out of line, as Exception::Throw is.
		const string Host;
		const string Target;
		const PortType Port{};
	};
}