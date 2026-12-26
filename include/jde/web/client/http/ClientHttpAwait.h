#pragma once
#include "ClientHttpRes.h"
#include "Url.h"
#include <jde/fwk/co/Await.h>
#include "../usings.h"

namespace Jde::Web::Client{
	struct HttpAwaitArgs {
		string Authorization;
		string Origin;//browsers set this themselves; here it is what lets a test exercise the server's cross-origin policy.
		string ContentType{ "application/x-www-form-urlencoded" };
		optional<http::verb> Verb{ http::verb::unknown };
		bool IsSsl{ true };
		bool AllowRedirects{ true };
		uint8 Redirects{ 5 };//hop budget: each redirect forwards a copy with one fewer, and running out is an error.
		string UserAgent;//the caller's own, for a server that asks who reads it, as the SEC's do:  the client's where empty.
		uint MaxBody{ 8<<20 };//the answer's body as it is sent,
		uint MaxInflated{ 128<<20 };//and as its gzip inflates:  past either is a ClientHttpException, BodyTooLarge.
		Duration Timeout{};//for a request and its answer once connected, /web/client/timeout where zero;
		Duration HandshakeTimeout{};//for the connect, and again for the TLS handshake, /web/client/timeoutHandshake where zero.
		function<void( const ClientHttpRes& res, const Url& to )> OnRedirect;//before each redirect is followed:  what it throws refuses it.
	};
	//One http request and the redirects that follow it, each hop on a connection of its own.  An error status throws ClientHttpResException.
	//A 301, 302 or 303 is followed with a GET, and the Authorization goes to no other origin.  Peers that drop a TLS connection are
	//asked once more, but not for what may have reached one and would do more done twice.  Throws for what can't be sent as it is
	//asked:  no Url, a header with a control character, a TRACE with a body.
	struct ClientHttpAwait : TAwait<ClientHttpRes>{
		using base = TAwait<ClientHttpRes>;
		ClientHttpAwait( string host, string target, string body, PortType port=443, HttpAwaitArgs args={}, SRCE )ε;
		ClientHttpAwait( string host, string target, PortType port=443, HttpAwaitArgs args={}, SRCE )ε;
		α await_ready()ι->bool override{ return _ioContext->stopped(); }//executor down - await_resume says so.
		α Suspend()ι->void override;
		α await_resume()ε->ClientHttpRes override;
	private:
		ClientHttpAwait( Url url, string&& body, http::verb verb, HttpAwaitArgs&& args, SL sl )ε;
		HttpAwaitArgs _args;
		Url _url;
		http::request<http::string_body> _request;
		sp<net::io_context> _ioContext;
	};
}