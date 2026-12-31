#include "globals.h"
#include <openssl/x509_vfy.h>
#include <jde/access/server/accessServer.h>
#include <jde/access/server/awaits/LoginAwait.h>
#include <jde/fwk/co/BlockAwait.h>
#include <jde/fwk/crypto/issue.h>
#include <jde/fwk/crypto/TrustStore.h>
#include <jde/tests/Capture.h>
#include <jde/fwk/process/process.h>
#include <jde/fwk/settings.h>

#define let const auto
namespace Jde::Access::Tests{
	struct LoginTests : public ::testing::Test{
	protected:
		Ω SetUpTestCase()->void;

		struct KeyCert{
			Crypto::PublicKey Key;
			vector<byte> Der;
		};
		Ω Generate( sv name, sv commonName, sv altName = "URI:urn:my.server.application" )ε->KeyCert;
		Ω Reissue( sv name, sv commonName, std::chrono::seconds validity )ε->vector<byte>;//another certificate on Generate's key.
		static KeyCert Untrusted;//never anchored - enrollment must reject it.
		static KeyCert Trusted;//AddCertificate'd into Server::Trust().
	};
	LoginTests::KeyCert LoginTests::Untrusted;
	LoginTests::KeyCert LoginTests::Trusted;

	//The run's own, not one every tree shares:  the CI runner's service leaves its keys there owned by Administrators, which a user's run can't overwrite.
	Ω testsDir()ε->fs::path{ return fs::current_path()/"loginTests"; }

	Ω cryptoSettings( sv name, sv commonName, sv altName )ε->Crypto::CryptoSettings{
		let dir = testsDir();
		if( !fs::exists(dir) )
			fs::create_directories( dir );
		const jobject ssl{
			{ "certificate", jobject{{"path", (dir/Ƒ("loginTests-{}-cert.pem", name)).string()}, {"subjectAltName", altName}, {"company", "jde-cpp"}, {"country", "US"}, {"commonName", commonName}} },
			{ "privateKey", jobject{{"path", (dir/Ƒ("loginTests-{}-private.pem", name)).string()}, {"passcode", "123456789"}} },
			{ "publicKey", jobject{{"path", (dir/Ƒ("loginTests-{}-public.pem", name)).string()}} }
		};
		return { ssl, {} };
	}
	α LoginTests::Generate( sv name, sv commonName, sv altName )ε->KeyCert{
		let settings = cryptoSettings( name, commonName, altName );
		Crypto::CreateKeyCertificate( settings );
		auto der = Crypto::ReadCertificate( settings.Certificate.Path );
		auto key = Crypto::ExtractPublicKey( der, SRCE_CUR );
		return { move(key), move(der) };
	}
	α LoginTests::Reissue( sv name, sv commonName, std::chrono::seconds validity )ε->vector<byte>{
		let settings = cryptoSettings( name, commonName, "URI:urn:my.server.renewed" );
		Crypto::IssueCertificate( settings, validity );
		return Crypto::ReadCertificate( settings.Certificate.Path );
	}
	α LoginTests::SetUpTestCase()ε->void{//fresh keys each run - never pre-enrolled. distinct CNs - the CN is the unique identity slug.
		Untrusted = Generate( "a", "loginTests-untrusted" );
		Trusted = Generate( "b", "loginTests-trusted", "email:trusted@jde-cpp.com,otherName:1.3.6.1.4.1.311.20.2.3;UTF8:trusted-upn@jde-cpp.com,URI:urn:my.server.application" );
	}

	α keyLogin( Crypto::PublicKey key, vector<byte> certificate )ε->UserPK{
		return BlockAwait( Server::LoginAwait{move(key), move(certificate), "login tests user"} );
	}

	//the stored certificate's notAfter, as if the year had passed.
	Ω setExpiration( UserPK userPK, DB::Value expiration )ε->void{
		let users = GetTable( "users" );
		DS().ExecuteSync( {Ƒ("update {} set expiration=? where {}=?", users->SqlName(), users->GetPK()->Name), {move(expiration), DB::Value{userPK.Value}}} );
	}
	Ω refusal( Crypto::PublicKey key, vector<byte> certificate )ι->string{
		try{
			keyLogin( move(key), move(certificate) );
		}
		catch( const Exception& e ){
			EXPECT_EQ( e.HttpStatus(), EHttpStatus::Unauthorized ) << e.what();
			return e.what();
		}
		return {};
	}

	TEST_F( LoginTests, NoCert_Rejected ){
		EXPECT_ANY_THROW( keyLogin(Untrusted.Key, {}) );
	}

	TEST_F( LoginTests, UntrustedCert_Rejected ){
		try{
			keyLogin( Untrusted.Key, vector<byte>{Untrusted.Der} );
			FAIL() << "keyLogin should have thrown.";
		}catch( const Exception& e ){
			EXPECT_EQ( e.Code(), (uint32)X509_V_ERR_DEPTH_ZERO_SELF_SIGNED_CERT );
		}
	}

	TEST_F( LoginTests, MismatchedCert_Rejected ){//a trusted cert must bind the jwt key.
		Server::Trust().AddCertificate( Trusted.Der );
		EXPECT_ANY_THROW( keyLogin(Untrusted.Key, vector<byte>{Trusted.Der}) );
	}

	TEST_F( LoginTests, TrustedCert_Enrolls ){
		Server::Trust().AddCertificate( Trusted.Der );
		let userPK = keyLogin( Trusted.Key, vector<byte>{Trusted.Der} );
		ASSERT_TRUE( userPK.Value );
		let user = Select( "users", userPK.Value, GetRoot(), "email issuer subjectAlt distinguished expiration fingerprint" );//the cert is the identity authority: UPN→name, CN→slug.
		EXPECT_EQ( Json::AsSV(user, "name"), "trusted-upn@jde-cpp.com" );
		EXPECT_EQ( Json::AsSV(user, "slug"), "loginTests-trusted" );
		EXPECT_EQ( Json::AsSV(user, "email"), "trusted@jde-cpp.com" );
		EXPECT_EQ( Json::AsSV(user, "distinguished"), "CN=loginTests-trusted,O=jde-cpp,C=US" );//subject DN.
		EXPECT_EQ( Json::AsSV(user, "issuer"), Json::AsSV(user, "distinguished") );//self-signed.
		//the SAN, openssl config syntax - the columns hold two different things and must not be interchangeable.
		EXPECT_EQ( Json::AsSV(user, "subjectAlt"), "email:trusted@jde-cpp.com,otherName:msUPN;UTF8:trusted-upn@jde-cpp.com,URI:urn:my.server.application" );
		EXPECT_FALSE( user.at("expiration").is_null() );//notAfter - CreateCertificate issues 365-day certs.
		//the cert's sha-256 in openssl's colon form - what an operator matches the row against.  32 bytes → 64 hex + 31 colons.
		let fingerprint = Json::AsSV( user, "fingerprint" );
		EXPECT_EQ( fingerprint, (Crypto::Certificate{Trusted.Der, SRCE_CUR}.Fingerprint) );
		EXPECT_EQ( fingerprint.size(), 95u ) << fingerprint;
		EXPECT_EQ( fingerprint[2], ':' ) << fingerprint;
		let again = keyLogin( Trusted.Key, {} );//existing user bypasses the gate.
		ASSERT_EQ( userPK.Value, again.Value );
		PurgeUser( userPK, GetRoot() );
	}

	//access-review4 #30:  the certificate was asked for at enrollment alone, so its key logged in for good.
	TEST_F( LoginTests, ExpiredCert_NeedsATrustedRenewal ){
		constexpr sv cn{ "loginTests-expired" };
		let pair = Generate( "j", cn );
		Server::Trust().AddCertificate( pair.Der );
		let userPK = keyLogin( pair.Key, vector<byte>{pair.Der} );
		setExpiration( userPK, DB::Value{Clock::now()+1h} );
		EXPECT_EQ( keyLogin(pair.Key, {}).Value, userPK.Value ) << "an hour left";

		setExpiration( userPK, DB::Value{Clock::now()-1h} );
		EXPECT_NE( refusal(pair.Key, {}).find("expired"), string::npos ) << "the key alone";
		let expired = Reissue( "j", cn, -24h );
		Server::Trust().AddCertificate( expired );
		EXPECT_NE( refusal(pair.Key, expired).find("expired"), string::npos ) << "trusted, and expired as well";
		let renewed = Reissue( "j", cn, std::chrono::days{365} );
		EXPECT_FALSE( refusal(pair.Key, renewed).empty() ) << "whoever holds the key can sign one, so it has to be trusted";
		EXPECT_FALSE( refusal(pair.Key, Trusted.Der).empty() ) << "another key's";

		Server::Trust().AddCertificate( renewed );
		EXPECT_EQ( keyLogin(pair.Key, renewed).Value, userPK.Value ) << "the same user";
		let user = Select( "users", userPK.Value, GetRoot(), "subjectAlt expiration fingerprint" );
		EXPECT_EQ( Json::AsSV(user, "slug"), cn );
		EXPECT_EQ( Json::AsSV(user, "subjectAlt"), "URI:urn:my.server.renewed" );
		EXPECT_EQ( Json::AsSV(user, "fingerprint"), (Crypto::Certificate{renewed, SRCE_CUR}.Fingerprint) );
		EXPECT_GT( Chrono::ToTimePoint(string{Json::AsSV(user, "expiration")}), Clock::now()+std::chrono::days{364} );
		EXPECT_EQ( keyLogin(pair.Key, {}).Value, userPK.Value ) << "recorded, so the key alone does again";
		PurgeUser( userPK, GetRoot() );
	}

	//The host's own, enrolled with no anchor, is renewed with none.  A key enrolled with no certificate has nothing to expire.
	TEST_F( LoginTests, ExpiredCert_OwnIsRenewedUntrusted ){
		constexpr sv cn{ "loginTests-own" };
		let pair = Generate( "k", cn );
		let own = []( const vector<byte>& der ){ return BlockAwait( Server::LoginAwait::Own(vector<byte>{der}, "login tests own") ); };
		let userPK = own( pair.Der );
		setExpiration( userPK, DB::Value{Clock::now()-1h} );
		let renewed = Reissue( "k", cn, std::chrono::days{365} );
		EXPECT_EQ( own(renewed).Value, userPK.Value );
		EXPECT_EQ( Json::AsSV(Select("users", userPK.Value, GetRoot(), "fingerprint"), "fingerprint"), (Crypto::Certificate{renewed, SRCE_CUR}.Fingerprint) );

		setExpiration( userPK, DB::Value{nullptr} );
		EXPECT_EQ( keyLogin(pair.Key, {}).Value, userPK.Value );
		PurgeUser( userPK, GetRoot() );
	}

	TEST_F( LoginTests, EmailFallback_NoUpn ){//no UPN in the SAN - name falls back to the email.
		let pair = Generate( "c", "loginTests-email", "email:fallback@jde-cpp.com" );
		Server::Trust().AddCertificate( pair.Der );
		let userPK = keyLogin( pair.Key, vector<byte>{pair.Der} );
		let user = Select( "users", userPK.Value, GetRoot(), "email" );
		EXPECT_EQ( Json::AsSV(user, "name"), "fallback@jde-cpp.com" );
		EXPECT_EQ( Json::AsSV(user, "email"), "fallback@jde-cpp.com" );
		PurgeUser( userPK, GetRoot() );
	}

	TEST_F( LoginTests, CnFallback_NoSan ){//no UPN or email - name falls back to the CN.
		let pair = Generate( "d", "loginTests-cn" );
		Server::Trust().AddCertificate( pair.Der );
		let userPK = keyLogin( pair.Key, vector<byte>{pair.Der} );
		let user = Select( "users", userPK.Value, GetRoot(), "email" );
		EXPECT_EQ( Json::AsSV(user, "name"), "loginTests-cn" );
		EXPECT_EQ( Json::AsSV(user, "slug"), "loginTests-cn" );
		EXPECT_TRUE( Json::FindSV(user, "email").value_or("").empty() );
		PurgeUser( userPK, GetRoot() );
	}

	TEST_F( LoginTests, EmptyCn_Rejected ){//the CN is the identity slug - a trusted cert without one cannot enroll.
		let pair = Generate( "e", "" );
		Server::Trust().AddCertificate( pair.Der );
		EXPECT_ANY_THROW( keyLogin(pair.Key, vector<byte>{pair.Der}) );
	}

	TEST_F( LoginTests, DuplicateCn_Rejected ){//the CN is the identity slug - a second key may not claim an enrolled CN.
		let first = Generate( "h", "loginTests-duplicate" );
		Server::Trust().AddCertificate( first.Der );
		let userPK = keyLogin( first.Key, vector<byte>{first.Der} );
		let second = Generate( "i", "loginTests-duplicate" );
		Server::Trust().AddCertificate( second.Der );
		EXPECT_ANY_THROW( keyLogin(second.Key, vector<byte>{second.Der}) );
		EXPECT_ANY_THROW( keyLogin(second.Key, {}) );//user_insert_key rejects before any insert - the second key is not enrolled.
		PurgeUser( userPK, GetRoot() );
	}

	TEST_F( LoginTests, DirAnchor_Enrolls ){//the production anchoring path: the operator copies a client cert into /access/trustedCertDirs - TrustVerify rescans on failure, so no AddCertificate and no restart.
		let pair = Generate( "f", "loginTests-dir" );
		let dir = testsDir()/"loginTests-trusted";
		fs::create_directories( dir );
		fs::copy_file( testsDir()/"loginTests-f-cert.pem", dir/"loginTests-f-cert.pem", fs::copy_options::overwrite_existing );
		Settings::Set( "/access/trustedCertDirs", jarray{dir.string()} );
		let userPK = keyLogin( pair.Key, vector<byte>{pair.Der} );
		let user = Select( "users", userPK.Value, GetRoot(), "email" );
		EXPECT_EQ( Json::AsSV(user, "slug"), "loginTests-dir" );
		PurgeUser( userPK, GetRoot() );
	}

	//install-issues "Noise in a production log":  a trusted dir that is not there - a product not installed, or not started
	//yet - is one Warning, not one per rescan; every failed verification rescans, so it used to repeat for the life of the
	//process.  Later sightings are Debug, and a dir that appears clears the memory, so its vanishing warns again.
	TEST_F( LoginTests, MissingAnchorDir_WarnsOnce ){
		let dir = testsDir()/Ƒ( "loginTests-missing-{}", Process::ProcessId() );//never created - and a name no earlier scan has seen.
		std::error_code ec; fs::remove_all( dir, ec );
		Server::Trust();//its first use scans too, where no test before this one has made it.
		Settings::Set( "/access/trustedCertDirs", jarray{dir.string()} );
		Logging::ClearMemory();
		EXPECT_ANY_THROW( keyLogin(Untrusted.Key, vector<byte>{Untrusted.Der}) );//a rescan each: the untrusted cert fails the verify, the rescan finds nothing.
		EXPECT_ANY_THROW( keyLogin(Untrusted.Key, vector<byte>{Untrusted.Der}) );
		EXPECT_ANY_THROW( keyLogin(Untrusted.Key, vector<byte>{Untrusted.Der}) );
		let missing = Logging::Find( [&](const Logging::Entry& e){ return e.Text().contains("does not exist") && e.Message().contains(dir.string()); } );
		ASSERT_EQ( missing.size(), 3u ) << "one line per rescan";
		EXPECT_EQ( missing[0].Level, ELogLevel::Warning );
		EXPECT_EQ( missing[1].Level, ELogLevel::Debug );
		EXPECT_EQ( missing[2].Level, ELogLevel::Debug );

		fs::create_directories( dir );//now there (empty): the next scan forgets it, so a later disappearance is a fresh Warning.
		Logging::ClearMemory();
		EXPECT_ANY_THROW( keyLogin(Untrusted.Key, vector<byte>{Untrusted.Der}) );
		fs::remove_all( dir, ec );
		EXPECT_ANY_THROW( keyLogin(Untrusted.Key, vector<byte>{Untrusted.Der}) );
		let again = Logging::Find( [&](const Logging::Entry& e){ return e.Text().contains("does not exist") && e.Message().contains(dir.string()); } );
		ASSERT_EQ( again.size(), 1u );
		EXPECT_EQ( again[0].Level, ELogLevel::Warning );
	}
}