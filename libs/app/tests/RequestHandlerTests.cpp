#include <gtest/gtest.h>
#include <jde/access/AccessException.h>
#include <jde/app/web/IAppRequestHandler.h>
#include <jde/web/server/IHttpRequestAwait.h>
#include <jde/web/server/RestException.h>

#define let const auto

namespace Jde::App::Tests{
	using namespace Web::Server;
	//no schema, so no authorizer to know a user's name.
	struct Handler final : IAppRequestHandler{
		Handler()ι:IAppRequestHandler{ {}, nullptr, nullptr }{}
		α HandleRequest( HttpRequest&&, SL )ι->up<IHttpRequestAwait> override{ return {}; }
		α QLServer()ι->sp<QL::IQL> override{ return {}; }
		α Schemas()ι->const vector<sp<DB::AppSchema>>& override{ return _schemas; }
	private:
		vector<sp<DB::AppSchema>> _schemas;
	};
	Ω answer( runtime_error&& e )ι->http::response<http::string_body>{
		Handler handler;
		return Answer( move(e), HttpRequest{TRequestType{}, tcp::endpoint{}, false, 0}, "Query failed.", handler ).Response();
	}
	//web-review4 #23:  the words were read once the exception had been moved from, and those that fit in the string itself were gone.
	TEST( RequestHandlerTests, ADenialSaysWhoseItIs ){
		let res = answer( Access::AccessException{SRCE_CUR, UserPK{4242}, ELogLevel::NoLog, EHttpStatus::Unauthorized, "User not found."} );
		EXPECT_EQ( http::status::unauthorized, res.result() );
		EXPECT_EQ( "[4242]User not found.", res.body() );
	}
	TEST( RequestHandlerTests, AnotherExceptionIsNoDenial ){
		EXPECT_EQ( "Query failed.", answer(Exception{SRCE_CUR, ELogLevel::NoLog, "/etc/key.pem not readable"}).body() );
	}
}