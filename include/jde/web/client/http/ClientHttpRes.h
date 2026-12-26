#pragma once
#include "../usings.h"
#include <jde/fwk/io/json.h>

namespace Jde::Web::Client{
	struct ClientHttpRes final{
		ClientHttpRes()ι=default;//for await_resume default
		ClientHttpRes( http::response<http::string_body>&& res )ι: _body{ move(res.body()) }, _status{ res.result() }, _headers{ move(res.base()) }{}

		α operator[]( http::field field )Ι->string{ return _headers[field]; }

		α Body()Ι->str{ return _body; }//inflated, where it came as gzip.
		α Headers()Ι->const http::header<true, http::fields>&{ return _headers; }
		α Json()Ε->jobject{ return Json::Parse(_body); }
		α IsError()Ι->bool{ return http::to_status_class(_status)!=http::status_class::successful && !IsRedirect(); }
		α IsRedirect()Ι->bool{ return _status==http::status::moved_permanently || _status==http::status::found || _status==http::status::see_other || _status==http::status::temporary_redirect || _status==http::status::permanent_redirect; }
		α Status()Ι->http::status{ return _status; }
	private:
		string _body;
		http::status _status;
		http::header<true, http::fields> _headers;
	};
}