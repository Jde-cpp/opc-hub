//opcserver-review3 #16:  an app client's acl, listener and configure context were process-wide statics, so every IAppClient
//in one process (Jde.Opc.Tests hosts three) shared the first caller's acl and the last caller's context.  Members now.
#include <gtest/gtest.h>
#include <absl/cleanup/cleanup.h>
#include <thread>
#include <jde/fwk/co/BlockAwait.h>
#include <jde/fwk/crypto/Certificate.h>
#include <jde/fwk/crypto/issue.h>
#include <jde/fwk/settings.h>
#include <jde/access/Authorize.h>
#include <jde/app/client/appClient.h>
#include <jde/app/client/IAppClient.h>

#define let const auto

namespace Jde::App::Tests{
	struct BareAppClient final : Client::IAppClient{
		α ClientQuery( QL::RequestQL&&, Jde::UserPK, SL )ε->up<TAwait<jvalue>> override{ return nullptr; }
	};
	struct SubclassAuthorize final : Access::Authorize{ using Access::Authorize::Authorize; };//stands in for the OpcServer's OpcAuthorize.

	TEST( IAppClientTests, AclIsPerClient ){
		auto a = ms<BareAppClient>(); auto b = ms<BareAppClient>();
		ASSERT_FALSE( a->Acl() );//null until asked for - clients that never authorize (emulator, soak) keep none.
		auto acl = a->Acl( "a" );
		ASSERT_TRUE( acl );
		ASSERT_EQ( acl, a->Acl() );
		ASSERT_EQ( acl, a->Acl("ignored") );//the first name sticks.
		ASSERT_FALSE( b->Acl() );//a's acl is not b's.
		ASSERT_NE( acl, b->Acl("b") );
	}
	TEST( IAppClientTests, SetAclReplacesOnlyItsOwn ){
		auto a = ms<BareAppClient>(); auto b = ms<BareAppClient>();
		auto base = b->Acl( "b" );
		auto sub = ms<SubclassAuthorize>( "a" );
		a->SetAcl( sub );
		ASSERT_EQ( a->Acl(), sub );
		ASSERT_EQ( b->Acl(), base );//the OpcServer's SetAcl(OpcAuthorize) no longer hands its subclass to the gateway.
	}
	TEST( IAppClientTests, ReloadBeforeConfigureThrows ){
		auto a = ms<BareAppClient>();
		ASSERT_FALSE( a->IsAccessConfigured() );//was a static optional:  configured by any client meant configured for all.
		ASSERT_THROW( a->ReloadAccess(), std::exception );
	}
	//app-review4 #16:  the key was handed out by reference, and a reconnect freed it under the thread verifying a token with it.
	TEST( IAppClientTests, TheKeyIsReadAsAReconnectSetsIt ){
		auto client = ms<BareAppClient>();
		const Crypto::PublicKey keys[]{ {Crypto::Modulus(256, byte{1}), {byte{1}}}, {Crypto::Modulus(512, byte{2}), {byte{2}}} };
		client->SetPublicKey( keys[0] );
		atomic<bool> done{};
		uint other{};
		{
			std::jthread reader{ [&]{
				while( !done ){
					let key = client->PublicKey();
					other += key!=keys[0] && key!=keys[1];
				}
			}};
			for( uint i=0; i<20'000; ++i )
				client->SetPublicKey( keys[i%2] );
			done = true;
		}
		EXPECT_EQ( other, 0u ) << "half of one key, half of another";
	}
	//web-review4 #13:  with no socket to it the AppServer refuses nothing, which a gateway answering a page's request tells by the status.
	TEST( IAppClientTests, NoConnectionIsUnavailable ){
		using Web::FromServer::SessionInfo;
		auto client = ms<BareAppClient>();
		let status = []( up<TAwait<SessionInfo>> ask ){
			try{
				BlockAwait( *ask );
				return EHttpStatus::None;
			}
			catch( const Exception& e ){
				return e.HttpStatus();
			}
		};
		EXPECT_EQ( EHttpStatus::ServiceUnavailable, status(client->SessionInfoAwait(7)) );
		EXPECT_EQ( EHttpStatus::ServiceUnavailable, status(client->Login(Web::Jwt{{}, {0}, "x", "x"})) );
	}
	//access-review4 #30:  the certificate was re-issued at a start alone, so a process up for its year would log in with an expired
	//one, which the AppServer refuses.  Nothing listens on the port:  what is asked is what the attempt leaves on disk.
	TEST( IAppClientTests, ALoginReissuesAnExpiredCertificate ){
		let dir = fs::temp_directory_path()/Ƒ( "appTests-reissue-{}", Process::ProcessId() );
		absl::Cleanup restore = [dir, port=Settings::FindNumber<PortType>("/server/port")]{
			std::error_code ec;
			fs::remove_all( dir, ec );
			try{ Settings::Set( "/server/port", port ? jvalue{*port} : jvalue{} ); }catch( const std::exception& ){}//null reads as unset.
		};
		auto client = ms<BareAppClient>();
		client->Enroll( { {"ssl", jobject{
			{"certificate", jobject{{"path", (dir/"cert.pem").string()}, {"commonName", "appTests-reissue"}}},
			{"privateKey", jobject{{"path", (dir/"private.pem").string()}}},
			{"publicKey", jobject{{"path", (dir/"public.pem").string()}}} }} } );
		let& path = client->SslSettings->Certificate.Path;
		Crypto::IssueCertificate( *client->SslSettings, -24h );
		ASSERT_LT( Crypto::Certificate{Crypto::ReadCertificate(path)}.Expiration, Clock::now() );
		Settings::Set( "/server/port", 5010 );
		EXPECT_ANY_THROW( BlockAwait(Client::ConnectAwait{client, false}) );
		EXPECT_GT( Crypto::Certificate{Crypto::ReadCertificate(path)}.Expiration, Clock::now()+std::chrono::days{364} );
	}
}