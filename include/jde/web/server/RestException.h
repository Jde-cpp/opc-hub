#pragma once
#include "HttpRequest.h"
#include "jde/fwk.h"
#include "jde/fwk/exceptions/Exception.h"
#include "jde/web/server/Server.h"

namespace Jde::Web::Server{
	struct IRequestHandler;
	//On each error this server answers, so a client can tell it from the page a proxy puts in its place:  "answered", or "commit"
	//where the commit of a request's mutations failed (QL::CommitException) and what they wrote may stand.
	constexpr sv ErrorHeader{ "Jde-Error" };
	//An answer to a request, its status and its words.  Answer makes one of any other exception.
	struct RestException : Exception{
		RestException( const RestException& rhs );
		RestException( RestException&& ) = default;

		template<class... Args> RestException( EHttpStatus status, SL sl, HttpRequest&& req, Logging::Format<Args...> fmt, Args&&... args )ι:
			Exception( sl, {status}, fmt, FWD(args)... ),
			_request{ move(req) }
		{}
		//`inner` is the log's:  the client is told `fmt` alone.
		template<class... Args> RestException( EHttpStatus status, Exception&& inner, HttpRequest&& req, Logging::Format<Args...> fmt, Args&&... args )ι:
			Exception{
				inner.Source(),
				{inner.Level(), inner.Tags, inner.Code(), status},
				move(inner),
				fmt,
				FWD(args)...
			},
			_request{ move(req) }
		{}
		α Response()Ι->http::response<http::string_body>;
		α Request()ι->HttpRequest&{ return _request; }
		α Move()ι->up<Exception> override{ return mu<RestException>(move(*this)); }
		[[noreturn]] α Throw()->void override;//out of line, as Exception::Throw is.
	private:
		HttpRequest _request;
	};
	//The answer to the request `e` ended:  the one place that says what of an exception a client is told.  One that is an answer
	//already is itself.  Any other's status is `as`, or else the exception's own, and it says:
	//- `failed` and its ClientDetail, where its type has one;
	//- its what(), where it was thrown with a status, so at whoever asked, and isn't a database's, which names the statement;
	//- `failed` alone, where it wasn't:  its what() may say anything, and is the log's.
	α Answer( runtime_error&& e, HttpRequest&& req, sv failed, IRequestHandler& handler, optional<EHttpStatus> as={} )ι->RestException;
	//For the exception a credential ended in:  401, on which a page drops its session, unless what would have checked the
	//credential did not answer, a 502, 503 or 504, which stands.
	α CredentialStatus( const runtime_error& e )ι->EHttpStatus;

	inline RestException::RestException( const RestException& rhs ):
		Exception{rhs},
		_request{TRequestType{rhs._request._request}, rhs._request.UserEndpoint, rhs._request._isSsl, rhs._request._connectionId }{
		ASSERT(false);
	}
	Ξ RestException::Response()Ι->http::response<http::string_body>{
		auto res = _request.Response<http::string_body>( (http::status)HttpStatus() );
		res.body() = what();
		if( HttpStatus()>=400 ){
			if( !res.count(ErrorHeader) )//else the request's ResponseHeaders say.
				res.set( ErrorHeader, "answered" );
			const string exposed{ res[http::field::access_control_expose_headers] };//a page of another origin reads only what is named here.
			res.set( http::field::access_control_expose_headers, exposed.empty() ? string{ErrorHeader} : Ƒ("{}, {}", exposed, ErrorHeader) );
		}
		res.prepare_payload();
		LOGSL( ELogLevel::Debug, _sl, ELogTags::HttpServerWrite, "[{}.{}.{}]HttpResponse:  {}({}){}",
			hex(_request.SessionInfo ? _request.SessionInfo->SessionId : 0),
			hex(_request._connectionId),
			hex(_request._index),
			_request.Target(),
			(uint16)HttpStatus(),
			res.body().substr(0, MaxLogLength())
		);
		return res;
	}
}