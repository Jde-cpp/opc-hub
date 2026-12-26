#include <jde/web/Tls.h>
#include <openssl/ssl.h>

namespace Jde{
	α Web::TlsContext( ssl::context::method method )ι->ssl::context{
		ssl::context y{ method };
		::SSL_CTX_set_min_proto_version( y.native_handle(), TLS1_2_VERSION );//asio's own floor is 1.0.
		return y;
	}
}