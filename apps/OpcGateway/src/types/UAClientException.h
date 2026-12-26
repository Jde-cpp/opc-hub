#pragma once
#include <jde/opc/UAException.h>
#include "../usings.h"

#define UACε(f) if( let sc = f; sc ){ UAClient::RemoveIfDisconnected( sc, _client ); throw UAClientException{ sc, _client ? _client->Handle() : 0, _requestId, _sl, ELogLevel::Debug }; }
namespace Jde::Opc::Gateway{
	struct UAClient;
	struct UAClientException : UAException{
		UAClientException( StatusCode sc, Handle uaHandle, RequestId requestId=0, SRCE, ELogLevel level=ELogLevel::Debug )ι;
		UAClientException( StatusCode sc, Handle uaHandle, string description, SRCE )ι;
		UAClientException( UAException&& e, Handle uaHandle )ι;//libs/opc's (ClientSecurity), which cannot name this type.
		UAClientException( UAClientException&& from )ι:UAException{ move(from) }, _handle{ from._handle }, _requestId{ from._requestId }, _userMessage{ move(from._userMessage) }{}
		UAClientException( const UAClientException& from )ι:UAException{ from }, _handle{ from._handle }, _requestId{ from._requestId }, _userMessage{ from._userMessage }{}

		α Move()ι->up<Exception> override{ return mu<UAClientException>(move(*this)); }
		[[noreturn]] α Throw()->void override;//out of line, as Exception::Throw is.
		α IsBadSession()Ι->bool{ return Code()==UA_STATUSCODE_BADSESSIONIDINVALID; }
		//status plus the throw-site reason; the description names an operation or a configuration mismatch, never internals.
		α UserMessage()Ι->const string& override;
		α ClientDetail()Ι->string override{ return UserMessage(); }//a 500 body otherwise carries the status alone, and a failed connect's reason is the fix.
		α what()const noexcept->const char* override;
	private:
		Handle _handle{};
		RequestId _requestId{};
		mutable string _userMessage;
	};
}