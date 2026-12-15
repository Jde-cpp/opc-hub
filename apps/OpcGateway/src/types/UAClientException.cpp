#include "UAClientException.h"
#include "../UAClient.h"
#include "jde/opc/uatypes/Logger.h"

namespace Jde::Opc::Gateway{
	Ω httpStatus( StatusCode sc )ι->Jde::EHttpStatus{
		switch( sc ){
			case UA_STATUSCODE_BADIDENTITYTOKENREJECTED: return EHttpStatus::Forbidden;//the OPC server's refusal, not the hub's 401 - which signs the web user out (install-issues #24).
			case UA_STATUSCODE_BADCONNECTIONREJECTED:
			case UA_STATUSCODE_BADCONNECTIONCLOSED: return EHttpStatus::BadGateway;//closed too:  open62541 1.5.11's answer for a server, or a proxy with none behind it, that takes the connection and closes it before the channel opens.
			default: return EHttpStatus::InternalServerError;
		}
	}
	UAClientException::UAClientException( StatusCode sc, Handle uaHandle, RequestId requestId, SL sl, ELogLevel level )ι:
		UAException{ sc, {}, {.Level=level, .HttpStatus=httpStatus(sc)}, sl },
		_handle{ uaHandle },
		_requestId{ requestId }
	{}

	UAClientException::UAClientException( StatusCode sc, Handle uaHandle, string description, SL sl )ι:
		UAException{ sc, description, {.HttpStatus=httpStatus(sc)}, sl },
		_handle{ uaHandle },
		_requestId{ 0 }{
		_userMessage = description.size() ? Ƒ( "{} - {}", UAException::ClientDetail(), move(description) ) : string{};
	}

	UAClientException::UAClientException( UAException&& e, Handle uaHandle )ι:
		UAException{ move(e) },
		_handle{ uaHandle }{
		SetHttpStatus( httpStatus((StatusCode)Code()) );
		_what.clear();//what() rebuilds it with the handle.
	}

	α UAClientException::what()const noexcept->const char*{
		if( _what.empty() ){
			if( _requestId )
				_what = Ƒ( "[{:x}.{:x}]{}", _handle, _requestId, Exception::what() );
			else
				_what = Ƒ( "[{:x}]{}", _handle, Exception::what() );
		}
		return _what.c_str();
	}
	α UAClientException::UserMessage()Ι->const string&{
		if( _userMessage.empty() )
			_userMessage = UAException::ClientDetail();
		return _userMessage;
	}
	α UAClientException::Throw()->void{ throw move(*this); }
}