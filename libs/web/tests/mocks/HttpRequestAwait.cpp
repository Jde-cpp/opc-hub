#include "HttpRequestAwait.h"
#include "ServerMock.h"//Mock::Port, for the redirect Location.
#include <zlib.h>
#include <jde/web/Jwt.h>
#include <jde/fwk/crypto/PublicKey.h>
#include <jde/fwk/chrono.h>
#include <jde/fwk/str.h>
#include <jde/fwk/process/execution.h>
#include <jde/fwk/process/thread.h>

#define let const auto

namespace Jde::Web{
	Ω certificateLogin( const Mock::HttpRequest& req )ε->jobject{
		req.LogRead();
		Web::Jwt jwt{ Json::AsString(req.Body(), "jwt") };
		if( std::abs(time(nullptr)-jwt.Iat)>60*10 )
			THROW( "Invalid iat.  Expected ~'{}', found '{}'.", time(nullptr), jwt.Iat );

		Crypto::Verify( jwt.PublicKey, jwt.HeaderBodyEncoded, jwt.Signature );
		req.SessionInfo->UserPK = {42};
		jobject j{ {"expiration", ToIsoString(req.SessionInfo->Expiration.load())} };
		req.SessionInfo->IsInitialRequest = true;  //expecting sessionId to be set.
		return j;
	}

	Ω echoResult( const flat_map<string,string>& params )ι->jobject{
		jarray echo;
		for( let& [key,value] : params ){
			if( value.empty() )
				echo.emplace_back( key );
			else{
				jobject j;
				j[key] = value;
				echo.emplace_back(j);
			}
		}
		return jobject{ {"params", echo} };
	}

	α Mock::Gzip( sv text )ι->string{
		z_stream zs{};
		auto hr = deflateInit2( &zs, Z_BEST_COMPRESSION, Z_DEFLATED, MAX_WBITS | 16, 8, Z_DEFAULT_STRATEGY ); ASSERT( hr==Z_OK );
		string y( deflateBound(&zs, text.size()), '\0' );//after init, so the bound covers the gzip wrapper.
		zs.next_in = (Bytef*)text.data(); zs.avail_in = (uInt)text.size();
		zs.next_out = (Bytef*)y.data(); zs.avail_out = (uInt)y.size();
		hr = deflate( &zs, Z_FINISH ); ASSERT( hr==Z_STREAM_END );
		y.resize( zs.total_out );
		deflateEnd( &zs );
		return y;
	}
}
namespace Jde::Web::Mock{
	HttpRequestAwait::HttpRequestAwait( HttpRequest&& req, SL sl )ι:
		base{ move(req), sl }
	{}

	α HttpRequestAwait::await_ready()ι->bool{
		optional<jobject> result;
		if( _request.IsGet("/echo") )
			result = echoResult( _request.Params() );
		else if( _request.IsGet("/Authorization") ){
			_request.ResponseHeaders.emplace( "Authorization", Jde::format("{:x}", _request.SessionInfo->SessionId) );
			result = jobject{};
		}
		else if( _request.IsGet("/authHeader") )//echoes the credential as received, so a test can see whether a redirect carried it.
			result = jobject{ {"authorization", _request.Header("authorization")} };
		else if( _request.IsGet("/userAgent") )
			result = jobject{ {"userAgent", _request.Header("user-agent")} };
		else if( _request.IsGet("/timeout") ){
			jobject j;
			let expiration = Chrono::ToClock<Clock,steady_clock>( _request.SessionInfo->Expiration.load() );
			j["value"] = ToIsoString( expiration );
			result = j;
		}
		if( result ){
			_result = HttpTaskResult{ move(*result), move(_request) };
		}
		else if( _request.IsGet("/gzip") ){//#247: compressed only when the client asks, as a real server would.
			string body( Str::TryTo<uint>(_request["size"]).value_or(0), 'x' );
			if( _request.Header("accept-encoding").contains("gzip") ){
				_request.ResponseHeaders.emplace( "Content-Encoding", _request.Contains("coding") ? _request["coding"] : string{"gzip"} );//#248: ?coding= spells it another valid way.
				body = Gzip( body );
			}
			_result = HttpTaskResult{ move(body), "text/plain", move(_request) };
		}
		else if( _request.IsGet("/NoResult") )//#3: a result with no request drops ServerImpl into catch( const runtime_error& ).  leave _request with the await - that is what the error response has to be built from.
			_result = HttpTaskResult{};
		return _result.has_value();
	}
	α HttpRequestAwait::Suspend()ι->void{
		if( _request.IsPost("/login") ){
			optional<jobject> session;
			try{
				session = certificateLogin( _request );
			}
			catch( const runtime_error& e ){
				ResumeExp( RestException{EHttpStatus::Unauthorized, SRCE_CUR, move(_request), "Login refused:  {}", e.what()} );
			}
			if( session )
				Resume( HttpTaskResult{move(*session), move(_request)} );
		}
		else if( _request.IsPost("/echoBody") ){//#248: the body as the handler receives it - after the server's DecodeBody.  here, not in the noexcept await_ready, so a body that won't parse is a 400 rather than std::terminate.
			optional<jobject> echo;
			try{
				echo = jobject{ {"body", _request.Body()}, {"contentEncoding", _request.Header("content-encoding")} };
			}
			catch( Exception& e ){
				ResumeExp( RestException{EHttpStatus::BadRequest, move(e), move(_request), "Body is not json."} );
			}
			if( echo )
				Resume( HttpTaskResult{move(*echo), move(_request)} );
		}
		else if( _request.Target()=="/delay" ){
			_thread = std::jthread( [this,h=_h]()mutable->void {
				Thread::SetName( "DelayHandler" );
				uint seconds = Str::TryTo<uint>( _request["seconds"] ).value_or( 0 );
				DBGT( ELogTags::HttpServerWrite, "server sleeping for {}", seconds );
				std::this_thread::sleep_for( std::chrono::seconds{seconds} );
				Promise()->SetValue( {jobject{}, move(_request)} );
				net::post( *Executor(), [h](){ h.resume(); } );
				DBGT( ELogTags::HttpServerWrite, "~/delay handler" );
			});
		}
		else if( _request.Target()=="/BadAwaitable" ){
			_thread = std::jthread( [this,h=_h]()mutable->void {
				Thread::SetName( "BadAwaitable" );
				h.promise().SetExp( RestException{ EHttpStatus::InternalServerError, SRCE_CUR, move(_request), "BadAwaitable"} );//a handler that just fails is a server fault - the status RestException carried before it took one explicitly.
				net::post( *Executor(), [h](){ h.resume(); } );
				DBGT( ELogTags::HttpServerWrite, "~/BadAwaitable handler" );
			});
		}
		else if( _request.Target()=="/redirectLoop" || _request.Target()=="/redirectHost" || _request.Target()=="/redirectBadPort" || _request.Target()=="/redirectPlain" || _request.Target()=="/redirectUserAgent" ){
			//302 straight back at the client: /redirectLoop points at itself so the hop budget is the only thing that stops it,
			///redirectHost sends it to the same server under a different host name so the Authorization drop can be observed.
			//L3: /redirectBadPort's port is all digits but far past unsigned long, so RedirectVariables' parse fails - the client
			//must fail the request rather than strand it.
			//L4: /redirectPlain names http:// on the same server (it answers both schemes on one port), so the scheme is the only
			//thing that changes - the client must follow it rather than retry over its original transport.
			///redirectUserAgent sends it to /userAgent, which says what User-Agent the second hop carried.
			let location = _request.Target()=="/redirectLoop" ? string{"/redirectLoop"}
				: _request.Target()=="/redirectBadPort" ? string{"https://127.0.0.1:99999999999999999999/authHeader"}
				: _request.Target()=="/redirectPlain" ? Ƒ( "http://127.0.0.1:{}/authHeader", Port )
				: _request.Target()=="/redirectUserAgent" ? string{"/userAgent"}
				: Ƒ( "https://localhost:{}/authHeader", Port );
			_request.ResponseHeaders.emplace( "Location", location );//set before the move - RestException::Response() emits these.
			ResumeExp( RestException(EHttpStatus::Found, SRCE_CUR, move(_request), "redirecting") );
		}
		else{
			let target = _request.Target();//read before the move: argument evaluation is indeterminately sequenced, so Target() could otherwise run against a moved-from request.
			ResumeExp( RestException(EHttpStatus::NotFound, SRCE_CUR, move(_request), "Unknown target '{}'", target) );
		}
	}
	α HttpRequestAwait::await_resume()ε->HttpTaskResult{
		ASSERT( Promise() || _result );
		base::CheckException();
		return Promise() ? move(*Promise()->Value()) : move(*_result);
	}
}