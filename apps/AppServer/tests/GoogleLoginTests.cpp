#include <absl/cleanup/cleanup.h>
#include <jde/fwk/crypto/PrivateKey.h>
#include <jde/app/server/LocalClient.h>
#include <jde/tests/HttpTest.h>
#include "helpers.h"
#include "../src/auth/GoogleLoginAwait.h"
#define let const auto

//A Google id token at /login.  The suite is Google here:  its tokens are signed with this process's own key, given to the server as Google's.
namespace Jde::App::Server::Tests{
	struct GoogleLoginTests : HttpTest{
		constexpr static sv Kid{ "google-login-tests" };
		constexpr static sv Email{ "google-login-tests@example.com" };
		α SetUp()->void override{
			let& key = AppClient()->PublicKey();
			SetGoogleKeys( ms<const jobject>(jobject{{"keys", jarray{jobject{{"kid", Kid}, {"n", Str::Encode64(key.Modulus, true)}, {"e", Str::Encode64(key.Exponent, true)}}}}}) );
			Purge();
		}
		α TearDown()->void override{
			SetGoogleKeys( {} );
			Purge();
		}
		Ω Users( sv loginName )->jarray{ return Json::AsArray( RunQL(Ƒ("users( loginName:\"{}\" ){{ id }}", loginName)) ); }
		Ω Purge()->void{
			for( let& user : Users(Email) )
				RunQL( Ƒ("purgeUser( id:{} )", Id(user)) );
		}
		//Google's claims, and `claims` over them:  a null one is left out.
		Ω Token( const jobject& claims={} )->string{
			let now = time( nullptr );
			jobject body{ {"iss", "https://accounts.google.com"}, {"aud", Settings::FindString("/http/clientSettings/googleAuthClientId").value_or("")}, {"sub", "110169484474386276334"}, {"email", Email}, {"email_verified", true}, {"iat", now}, {"exp", now+3600} };
			for( let& [name,value] : claims ){
				if( value.is_null() )
					body.erase( name );
				else
					body[name] = value;
			}
			let content = Str::Encode64( serialize(jobject{{"alg", "RS256"}, {"kid", Kid}, {"typ", "JWT"}}), true )+"."+Str::Encode64( serialize(body), true );
			Crypto::CryptoSettings ssl{ Json::FindDefaultObject(Settings::AsObject("/http/app"), "ssl") };
			return content+"."+Str::Encode64( Crypto::PrivateKey{ssl.PrivateKey.Path, ssl.PrivateKey.Passcode}.Sign(content), true );
		}
		Ω Login( const jobject& claims={} )->Web::Client::ClientHttpRes{ return Post( Port(), "/login", "{}", "Bearer "+Token(claims) ); }
	};

	TEST_F( GoogleLoginTests, AVerifiedEmailSignsIn ){
		let id = Minted( Login() );
		ASSERT_TRUE( id ) << "the login named no session";
		absl::Cleanup remove{ [&]{ App::Server::WebSessions()->Remove( *id ); } };
		let session = App::Server::WebSessions()->Find( *id );
		ASSERT_TRUE( session );
		let users = Users( Email );
		ASSERT_EQ( users.size(), 1u );
		EXPECT_EQ( session->UserPK.Value, Id(users[0]) );
	}

	//web-review4 #27:  an account can carry an address its holder never proved is theirs, and the login went by the address alone.
	TEST_F( GoogleLoginTests, AnUnverifiedEmailIsRefused ){
		for( let& claims : {jobject{{"email_verified", false}}, jobject{{"email_verified", nullptr}}} )
			EXPECT_EQ( FailureStatus([&]{ Login(claims); }), http::status::unauthorized ) << serialize( claims );
		EXPECT_TRUE( Users(Email).empty() ) << "a user was made for it";
	}

	//It was the user with no login name, whoever's token it was.
	TEST_F( GoogleLoginTests, ATokenWithNoEmailIsRefused ){
		let before = Users( "" ).size();
		for( let& claims : {jobject{{"email", nullptr}}, jobject{{"email", nullptr}, {"email_verified", nullptr}}} )
			EXPECT_EQ( FailureStatus([&]{ Login(claims); }), http::status::unauthorized ) << serialize( claims );
		EXPECT_EQ( Users("").size(), before );
	}
}