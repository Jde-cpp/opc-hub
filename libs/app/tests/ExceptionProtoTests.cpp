#include <gtest/gtest.h>
#include <jde/db/DBException.h>
#include <jde/access/AccessException.h>
#include <jde/app/proto/App.FromServer.pb.h>
#include <jde/app/proto/app.FromServer.h>
#include <jde/app/proto/common.h>

#define let const auto

namespace Jde::App::Tests{
	//the DB classification and http status have to survive the AppServer round trip - the type itself cannot; Web::Server::Answer reads the reconstructed exception's.
	TEST( AppExceptionProtoTests, DbErrorSurvivesRoundTrip ){
		DB::DBException source{ DB::EDbError::App, DB::Sql{}, "Slug 'x' already exists.", {ELogLevel::NoLog, {}, 0}, SRCE_CUR };
		let t = FromServer::Exception( source, RequestId{1} );
		auto e = ProtoUtils::ToException( Jde::Proto::Exception{t.messages(0).exception()} );

		let p = dynamic_cast<DB::DBException*>( e.get() );
		ASSERT_NE( nullptr, p ) << "flattened to a plain Exception - the ClientDetail policy would miss it";
		EXPECT_EQ( DB::EDbError::App, p->Error );
		EXPECT_EQ( 400u, p->HttpStatus() ); //App: a proc rejected the request - the client's fault.
		EXPECT_TRUE( string{p->what()}.contains("already exists") ) << p->what();
	}

	TEST( AppExceptionProtoTests, NonDbStaysPlain ){
		Exception source{ "not a db error", {ELogLevel::NoLog} };
		let t = FromServer::Exception( source, RequestId{1} );
		auto e = ProtoUtils::ToException( Jde::Proto::Exception{t.messages(0).exception()} );
		EXPECT_EQ( nullptr, dynamic_cast<DB::DBException*>(e.get()) );
		EXPECT_EQ( 500u, e->HttpStatus() );
	}

	//the concrete type (AccessException) has no counterpart in the reconstruction - the stored status is all that keeps a 403 a 403.
	//access-review3 #17:  a denial is Forbidden, not Unauthorized - the client's 401 policy is "the credential is stale" and logged
	//a merely-unprivileged user out.  Only the unknown-executer case still says 401, and says so explicitly.
	TEST( AppExceptionProtoTests, StatusSurvivesRoundTrip ){
		Access::AccessException source{ SRCE_CUR, UserPK{1}, ELogLevel::Trace, "denied" };
		source.SetLevel( ELogLevel::NoLog );
		EXPECT_EQ( EHttpStatus::Forbidden, source.HttpStatus() );
		let t = FromServer::Exception( source, RequestId{1} );
		EXPECT_EQ( 403u, t.messages(0).exception().status_code() );

		auto e = ProtoUtils::ToException( Jde::Proto::Exception{t.messages(0).exception()} );
		EXPECT_EQ( nullptr, dynamic_cast<Access::AccessException*>(e.get()) );
		EXPECT_EQ( 403u, e->HttpStatus() );

		Access::AccessException unknown{ SRCE_CUR, UserPK{0}, ELogLevel::NoLog, EHttpStatus::Unauthorized, "User not found." };
		EXPECT_EQ( 401u, FromServer::Exception( unknown, RequestId{2} ).messages(0).exception().status_code() );
	}
}