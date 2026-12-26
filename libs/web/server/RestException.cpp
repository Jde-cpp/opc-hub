#include <jde/web/server/RestException.h>
#include <jde/ql/Batch.h>
#include <jde/web/server/IRequestHandler.h>

#define let const auto
namespace Jde::Web{
	α Server::RestException::Throw()->void{ throw move(*this); }

	α Server::Answer( runtime_error&& e, HttpRequest&& req, sv failed, IRequestHandler& handler, optional<EHttpStatus> as )ι->RestException{
		auto p = Exception::From( move(e) );
		if( auto answer = dynamic_cast<RestException*>(p.get()); answer )
			return move( *answer );
		let status = p->HttpStatus();
		let detail = p->ClientDetail();
		string words{ failed };
		if( detail.size() )
			words += "  "+detail;
		else if( auto denial = handler.Denial(*p); denial.size() )
			words = move( denial );
		else if( status!=EHttpStatus::InternalServerError && p->Category()!=Exception::ECategory::DB )
			words = p->what();
		if( dynamic_cast<const QL::CommitException*>(p.get()) )
			req.ResponseHeaders.emplace( ErrorHeader, "commit" );
		RestException y{ as.value_or(status), move(*p), move(req), "{}", words };
		y.SetLevel( ELogLevel::NoLog );//`p` logs itself, and Response what the client was told.
		return y;
	}
	α Server::CredentialStatus( const runtime_error& e )ι->EHttpStatus{
		let p = dynamic_cast<const Exception*>( &e );
		let status = p ? p->HttpStatus() : EHttpStatus::InternalServerError;
		return status>EHttpStatus::InternalServerError ? status : EHttpStatus::Unauthorized;
	}
}