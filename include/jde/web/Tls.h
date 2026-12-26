#pragma once
#include <boost/asio/ssl/context.hpp>
#include "usings.h"

namespace Jde::Web{
	//tls_server or tls_client:  the highest version both ends have, and none below 1.2.
	α TlsContext( ssl::context::method method )ι->ssl::context;
}