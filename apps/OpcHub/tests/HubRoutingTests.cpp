#include <absl/cleanup/cleanup.h>
#include <jde/fwk/io/file.h>
#include <jde/fwk/crypto/issue.h>
#include <jde/tests/HttpTest.h>
#include <jde/app/server/appStartup.h>
#include <jde/app/server/LocalClient.h>
#include "../../OpcGateway/src/GatewayAppClient.h"
#include "../../OpcGateway/src/opcInternal.h"
#include "../../OpcGateway/src/auth/OpcServerSession.h"
#include "../../OpcGateway/tests/utils/helpers.h"
#include <jde/opc/server/UAAccess.h>
#include <jde/opc/uatypes/opcHelpers.h>
#include "../../OpcServer/src/globals.h"
#include <jde/opc/server/UAServer.h>
#include "helpers.h"
#define let const auto

//One listener for both roles (src/HttpRequestAwait.cpp, src/ql/HubQL.cpp): the AppServer's and the gateway's REST routes, one
///graphql over access+app+gateway, one session table and one live logger.  AppPort()==GatewayPort() - the split names stay so
//the two apps' helpers keep working.  Plain http - the server detects ssl per connection.
namespace Jde::Opc::Hub::Tests{
	using Web::Client::ClientHttpResException;
	namespace http = boost::beast::http;
	using Gateway::Tests::GatewayPort;

	struct HubRoutingTests : HttpTest{
		//`id` the default connection until the cleanup returned runs.
		Ω DefaultConnection( Gateway::ServerCnnctnPK id, string authorization ){
			auto set = [id, authorization=move(authorization)]( bool isDefault ){ QL( AppPort(), Ƒ("mutation updateServerConnection( id:{}, isDefault:{} )", id, isDefault), authorization ); };
			set( true );
			return absl::Cleanup{ [set]{ try{ set( false ); }catch( const std::exception& e ){ ADD_FAILURE() << "the connection is still the default:  " << e.what(); } } };
		}
		Ω Allowed( const jobject& permissionRight )->flat_set<string>{//its `allowed`, by name.
			flat_set<string> y;
			for( let& r : Json::FindDefaultArray(permissionRight, "allowed") )
				y.emplace( r.is_string() ? string{r.get_string()} : string{} );
			return y;
		}
	};

	TEST_F( HubRoutingTests, BothRestSurfaces ){
		let clientId = Get( AppPort(), "/GoogleAuthClientId" );
		EXPECT_EQ( Json::AsString(clientId.Json(), "value"), "opc-hub-tests-google-client-id" );
		let errorCodes = Get( GatewayPort(), "/ErrorCodes?scs=2150891520" );//BadCertificateUntrusted
		EXPECT_EQ( Json::AsArray(errorCodes.Json(), "errorCodes").size(), 1u );
	}

	//what the SPA discovers: the gateway role of this process, at the one port - a local registration, no socket.
	TEST_F( HubRoutingTests, OpcGatewaysListsSelf ){
		let res = Get( AppPort(), "/opcGateways" );
		let json = res.Json();//Json() builds a value - hold it, the array below is a reference into it.
		let& servers = Json::AsArray( json, "servers" );
		ASSERT_GE( servers.size(), 1u ) << serialize( json );
		let& self = servers[0].as_object();
		EXPECT_EQ( Json::AsNumber<PortType>(self, "port"), GatewayPort() );
		EXPECT_EQ( Json::AsString(self, "host"), Settings::FindString("/http/host").value_or(Process::HostName()) );
		EXPECT_EQ( Json::AsString(self, "instanceName"), *Settings::FindString("/instanceName") );
	}

	//one process, one registration: a Tests.OpcHub row and no separate gateway row.
	TEST_F( HubRoutingTests, OneConnectionRow ){
		let data = QL( AppPort(), "connections( deleted:null ){ id programName instanceName instanceId }" ).as_object();
		uint hub{}, gateway{};
		for( let& c : Json::AsArray(data, "connections") ){
			let program = Json::AsString( c.as_object(), "programName" );
			hub += program==Process::AppName();
			gateway += program=="Jde.OpcGateway";
		}
		EXPECT_EQ( hub, 1u ) << serialize( data );
		EXPECT_EQ( gateway, 0u ) << serialize( data );
	}

	//one /graphql over the three schemas: the gateway's, the app's and access' tables, the merged custom queries and the
	//merged status - and access tables stay off the gateway's ConnectAwait (GatewayQLAwait::Test answers null for them).
	TEST_F( HubRoutingTests, MergedGraphQL ){
		WebSession session;
		EXPECT_TRUE( QL(AppPort(), "serverConnections{ id slug url }").as_object().contains("serverConnections") );
		EXPECT_TRUE( QL(AppPort(), "connections{ id programName }").as_object().contains("connections") );
		EXPECT_TRUE( QL(AppPort(), "users{ id name }", session.Authorization).as_object().contains("users") );
		let status = Json::AsObject( QL(AppPort(), "status{ memory clients monitoredItems }", session.Authorization).as_object(), "status" );
		EXPECT_TRUE( status.contains("memory") && status.contains("clients") && status.contains("monitoredItems") ) << serialize( status );
		let type = QL( AppPort(), "__type(name:\"ServerConnection\"){ name fields{ name } }" ).as_object();
		EXPECT_TRUE( type.contains("__type") ) << serialize( type );
	}

	//#429:  the one /graphql's schema has both halves' mutations:  the gateway's declared in its introspection files, the app
	//server's in code, and each table's own.
	TEST_F( HubRoutingTests, MergedMutationType ){
		let schema = QL( AppPort(), "__schema{ mutationType{ fields{ name } } }" ).as_object();
		flat_set<string> names;
		for( let& field : Json::AsArray(Json::AsObject(Json::AsObject(schema, "__schema"), "mutationType"), "fields") )
			names.emplace( Json::AsString(Json::AsObject(field), "name") );
		ASSERT_FALSE( QL::SystemMutations().empty() );
		for( let& command : QL::SystemMutations() )
			EXPECT_TRUE( names.contains(command) ) << command << " is declared nowhere";
		for( sv name : {"testConnection"sv, "copyCalendarPattern"sv, "updateLogSetting"sv, "addRole"sv, "createServerConnection"sv, "createCalendar"sv, "createUser"sv} )
			EXPECT_TRUE( names.contains(string{name}) ) << name;
	}

	//ql-review4 #15:  a caller's mistake answered 500 `Query failed.`, and what was wrong stayed in the server's log.
	TEST_F( HubRoutingTests, ACallersMistakeIsNamed ){
		for( let& [ql,words] : vector<std::pair<sv,sv>>{
			{"__schema{ types{ name } }", "__schema answers queryType, mutationType and subscriptionType, not 'types'."},
			{R"(providers( providerType:"Doohickey" ){ id })", "'Doohickey' is not a value of"}
		} ){
			try{
				QL( AppPort(), string{ql} );
				ADD_FAILURE() << ql << " answered";
			}
			catch( const ClientHttpResException& e ){
				EXPECT_EQ( e.Status(), http::status::bad_request ) << ql;
				EXPECT_NE( e.Res().Body().find(words), string::npos ) << e.Res().Body();
			}
		}
	}

	//#255:  the instance pages' Web Sessions tab - the hub's own instance lists this process's map, over the one /graphql.
	TEST_F( HubRoutingTests, WebSessionsOfTheHub ){
		WebSession session;
		let instanceId = App::Server::AppClient()->InstancePK();
		ASSERT_TRUE( instanceId );
		let sessions = Json::AsArray( QL(AppPort(), Ƒ("sessions( instanceId:{} ){{ endpoint lastUpdate expiration }}", instanceId), session.Authorization).as_object(), "sessions" );
		EXPECT_TRUE( std::ranges::any_of(sessions, [](let& s){ return Json::AsString(s.as_object(), "endpoint")==Host; }) ) << serialize( sessions );
	}

	//#364:  the hub holds the gateway's `sessions` - its OPC UA sessions, Read only - beside the app schema's, and the gate that asked
	//by slug alone answered with the gateway's:  enforcing it refused the listing and every purge, a gateway logout's included.  The
	//gate is app/sessions, unenforced here, so a user the gateway's grants nothing still lists and purges.
	TEST_F( HubRoutingTests, TheGatewaysSessionsDoNotGateWebSessions ){
		let enforce = []( bool on ){ App::Server::AppClient()->QuerySync<jvalue>( Ƒ("mutation {}Resource( schemaName:\"gateway\", slug:\"sessions\", criteria:null )", on ? "restore" : "delete"), {} ); };
		let rows = Json::AsArray( App::Server::AppClient()->QuerySync<jvalue>("resources( schemaName:\"gateway\", slug:\"sessions\", criteria:null ){ deleted }", {}) );
		let wasEnforced = rows.size() && rows[0].as_object().at("deleted").is_null();
		if( !wasEnforced )
			enforce( true );
		absl::Cleanup restore{ [&]{ if( !wasEnforced ) enforce( false ); } };//as it was found (364-sessions-resource review #9).
		WebSession caller{ Jde::UserPK{999'999} };//no user:  no grant anywhere.
		WebSession other{ Jde::UserPK{1}, "10.255.0.16" };
		let instanceId = App::Server::AppClient()->InstancePK();
		ASSERT_TRUE( instanceId );
		let sessions = Json::AsArray( QL(AppPort(), Ƒ("sessions( instanceId:{} ){{ endpoint }}", instanceId), caller.Authorization).as_object(), "sessions" );
		EXPECT_TRUE( std::ranges::any_of(sessions, [](let& s){ return Json::AsString(s.as_object(), "endpoint")=="10.255.0.16"; }) ) << serialize( sessions );
		QL( AppPort(), Ƒ("mutation purgeSession( id:\"{}\" )", other.Authorization), caller.Authorization );
		EXPECT_FALSE( App::Server::WebSessions()->Find(other.Id) );
	}

	//POST /login by shape: a Bearer JWT is the app's, a JSON body with `opc` the gateway's OPC login, neither is the app's 401.
	TEST_F( HubRoutingTests, LoginByShape ){
		EXPECT_EQ( FailureStatus([&]{ Post(AppPort(), "/login", "{}"); }), http::status::unauthorized );
		EXPECT_NE( FailureStatus([&]{ Post(AppPort(), "/login", "{}", "Bearer not-a-jwt"); }), optional<http::status>{} );
		let opc = FailureStatus( [&]{ Post(AppPort(), "/login", serialize(jobject{{"opc","noSuchServer"},{"user","u"},{"password","p"}})); } );
		EXPECT_TRUE( opc.has_value() && *opc!=http::status::not_found ) << "the opc login was not routed to the gateway.";
	}

	//POST /logout ends the web session (and so both protocols' sockets) - the gateway's and the app's logout in one.
	TEST_F( HubRoutingTests, LogoutRemovesSession ){
		WebSession session;
		let res = Post( AppPort(), "/logout", "{}", session.Authorization );
		EXPECT_TRUE( Json::AsBool(res.Json(), "removed") );
		EXPECT_FALSE( App::Server::WebSessions()->Find(session.Id) );
	}

	//install-issues #54:  the page's OPC sign-out sent no Authorization, so the hub removed the session made for the request,
	//answered removed:true, and the signed-in session - with its cached OPC credential - lived on.  A header-less logout now
	//answers false and leaves the signed-in session alone;  one naming the session ends it and its credential.
	TEST_F( HubRoutingTests, OpcLogoutEndsItsSession ){
		WebSession root;
		auto isDefault = DefaultConnection( Gateway::Tests::GetConnection(Gateway::Tests::OpcServerSlug).Id, root.Authorization );
		let res = Post( AppPort(), "/login", serialize(jobject{{"opc",""},{"user","user1"},{"password","0123456789ABCD"}}) );
		let authorization = string{ res.Headers()[http::field::authorization] };
		let sessionId = Str::TryTo<SessionPK,16>( authorization ).value_or( 0 );
		ASSERT_TRUE( sessionId ) << "the login minted no session";
		ASSERT_TRUE( Gateway::GetCredential(sessionId, Gateway::Tests::OpcServerSlug) );

		let anonymous = Post( AppPort(), "/logout", "{}" );
		EXPECT_FALSE( Json::AsBool(anonymous.Json(), "removed") ) << "a logout naming no session reported one removed";
		EXPECT_TRUE( App::Server::WebSessions()->Find(sessionId) );
		EXPECT_TRUE( Gateway::GetCredential(sessionId, Gateway::Tests::OpcServerSlug) );

		let named = Post( AppPort(), "/logout", "{}", authorization );
		EXPECT_TRUE( Json::AsBool(named.Json(), "removed") );
		EXPECT_FALSE( App::Server::WebSessions()->Find(sessionId) );
		EXPECT_FALSE( Gateway::GetCredential(sessionId, Gateway::Tests::OpcServerSlug) ) << "the OPC credential outlived the session";
	}

	//install-issues #56:  a second copy of a running hub ran its whole startup against the first's database before its listener
	//failed - endAppInstances ended every live app connection, and AddConnection registered the doomed copy.  This process's hub
	//holds the port, so a second Configure is that copy:  it has to stop before the database, and the connections stay as they were.
	TEST_F( HubRoutingTests, SecondCopyStopsBeforeTheDatabase ){
		auto live = [&]{
			vector<uint> ids;
			for( let& c : Json::AsArray(QL(AppPort(), "connections( deleted:null ){ id }").as_object(), "connections") )
				ids.push_back( Json::AsNumber<uint>(c.as_object(), "id") );
			std::ranges::sort( ids );
			return ids;
		};
		let before = live();
		ASSERT_FALSE( before.empty() );
		EXPECT_THROW( App::Server::Configure(Settings::AsObject("/http")), Exception );
		EXPECT_EQ( live(), before ) << "the second copy touched the live connections";
	}

	//a session minted through the AppServer role is honoured by the gateway role without a lookup - one table, IsLocal.
	TEST_F( HubRoutingTests, SessionShared ){
		WebSession session;
		let data = QL( GatewayPort(), "status{ memory }", session.Authorization ).as_object();
		EXPECT_TRUE( Json::AsObject(data, "status").contains("memory") ) << serialize( data );
		EXPECT_TRUE( App::Server::WebSessions()->Remove(session.Id) );
		EXPECT_THROW( QL(GatewayPort(), "status{ memory }", session.Authorization), ClientHttpResException );//revoked on one surface, gone on the other.
	}

	//a level set through the AppServer role's mutation is read straight back from the live logger through the gateway role
	//(logSetting{} wants an authenticated caller - a session minted in-process, as the SPA's would be after login).
	TEST_F( HubRoutingTests, LogLevelRoundTrip ){
		let instance = Gateway::AppClient()->InstancePK();
		ASSERT_NE( instance, 0u );
		WebSession session;
		auto level = [&]()->string{
			let data = QL( GatewayPort(), "logSetting{ text }", session.Authorization ).as_object();
			let& text = Json::AsObject( Json::AsObject(data, "logSetting"), "text" );
			return text.contains("test") ? string{ text.at("test").as_string() } : string{};
		};
		QL( AppPort(), Ƒ("mutation updateInstanceTagLevel( \"id\":{}, \"text\":[{{tags:[\"test\"],level:\"Critical\"}}] )", instance), session.Authorization );
		EXPECT_EQ( level(), "Critical" );
		QL( AppPort(), Ƒ("mutation updateInstanceTagLevel( \"id\":{}, \"text\":[{{tags:[\"test\"],level:null}}] )", instance), session.Authorization );
		EXPECT_NE( level(), "Critical" );
	}

	//install-issues #3/#4: the hub serves the site (/http/site) from the listener the api shares - the page (index.html, always
	//revalidated), the build's hashed assets (cached for good), a nested asset - and an extension-less path that is no route of
	//the api is the page, the deep-link fallback IIS needed the rewrite module for.  A missing asset is 404, a dot segment never
	//resolves, and the api's own GETs come first.
	TEST_F( HubRoutingTests, SiteServedFromTheHub ){
		let index = Get( AppPort(), "/" );
		EXPECT_EQ( index.Status(), http::status::ok );
		EXPECT_EQ( string{index.Headers()[http::field::content_type]}, "text/html; charset=utf-8" );
		EXPECT_EQ( string{index.Headers()[http::field::cache_control]}, "no-cache" );
		EXPECT_NE( index.Body().find("<app-root>"), string::npos );
		let js = Get( AppPort(), "/main-ABCDEFGH.js" );
		EXPECT_EQ( string{js.Headers()[http::field::content_type]}, "text/javascript; charset=utf-8" );
		EXPECT_EQ( string{js.Headers()[http::field::cache_control]}, "public, max-age=31536000, immutable" );
		let chunk = Get( AppPort(), "/chunk-D_2EVq-6.js" );//esbuild's hash alphabet has `_` and `-`: still a hashed name.
		EXPECT_EQ( chunk.Body(), "chunk\n" );
		EXPECT_EQ( string{chunk.Headers()[http::field::cache_control]}, "public, max-age=31536000, immutable" );
		EXPECT_EQ( Get(AppPort(), "/assets/site/hello.txt").Body(), "hello\n" );
		//install-issues #23: a dot in the last segment is not an extension - a user slug carries the Google email, an OPC
		//user ends `.web` - so these routes have to reach the page too, not 404 as a missing `.com`/`.web` file.
		for( let route : {"/login", "/apps/gateways", "/access/users", "/access/users/Google-johnmduffy@gmail.com", "/access/users/OpcServer.web"} )
			EXPECT_EQ( Get(AppPort(), route).Body(), index.Body() ) << route;
		for( let target : {"/missing.js", "/assets/../Opc.Hub.Tests.jsonnet", "/.git/config"} )
			EXPECT_EQ( FailureStatus([&]{ Get(AppPort(), target); }), optional{http::status::not_found} ) << target;
		//web-review4 #6:  a leading "//" was looked up from the disk's root, and its answer told what is there:  404 for a file, the
		//page for none and a 500 with the path where the hub may not look.
		for( let target : {"//etc/passwd", "//etc/nope", "/%2Fetc/passwd", "///etc/passwd", "//root/x"} )
			EXPECT_EQ( FailureStatus([&]{ Get(AppPort(), target); }), optional{http::status::not_found} ) << target;
		let tooLong = "/"+string( 300, 'a' );//past a file name's 255, which was a 500 with the site's path.
		EXPECT_EQ( Get(AppPort(), tooLong).Body(), index.Body() );
		EXPECT_EQ( FailureStatus([&]{ Get(AppPort(), tooLong+".js"); }), optional{http::status::not_found} );
		EXPECT_TRUE( Get(AppPort(), "/opcGateways").Json().contains("servers") );//the api's own GET, ahead of the page
	}

	//install-issues #2's certificate:  the hub's web certificate names this machine - DNS:$(HostName) in the config's subjectAltName,
	//the settings expander's built-in - beside localhost, so https://<machine>:1967 passes the name check once the certificate is
	//trusted there; a config change re-issues on the same key (Crypto::ReissueReason), so an existing install picks it up.
	TEST_F( HubRoutingTests, CertificateNamesTheHost ){
		let ssl = Crypto::CryptoSettings{ Json::FindDefaultObject(Settings::AsObject("/http"), "ssl"), {} };
		let san = Crypto::Certificate{ Crypto::ReadCertificate(ssl.Certificate.Path), SRCE_CUR }.SubjectAltName;
		EXPECT_NE( san.find("DNS:"+Process::HostName()), string::npos ) << san;
		EXPECT_NE( san.find("DNS:localhost"), string::npos ) << san;
	}

	//install-issues #1 (b):  the login page's username with no DOMAIN\ posts an empty `opc`, which ServerCnnctnAwait reads as
	//the default connection.  What follows the connect has to key on the slug it resolved to (PasswordAwait::Execute) - the provider
	//lookup, and the credential cache GetCredential reads by slug - and the OpcServer's side of the login (UAAccess::ResolveUser)
	//has to name the user the hub's AddSession did.  A wrong password is the server's BadUserAccessDenied, surfaced as 401.
	TEST_F( HubRoutingTests, LoginDefaultConnection ){
		WebSession root;
		auto isDefault = DefaultConnection( Gateway::Tests::GetConnection(Gateway::Tests::OpcServerSlug).Id, root.Authorization );//the embedded OpcServer's row, with its provider row
		auto body = []( sv password ){ return serialize( jobject{{"opc",""},{"user","user1"},{"password",password}} ); };
		let res = Post( AppPort(), "/login", body("0123456789ABCD") );
		let authorization = string{ res.Headers()[http::field::authorization] };
		ASSERT_FALSE( authorization.empty() ) << "the login minted no session";
		let sessionId = Str::TryTo<SessionPK,16>( authorization ).value_or( 0 );
		let cred = Gateway::GetCredential( sessionId, Gateway::Tests::OpcServerSlug );//keyed by the resolved slug, not ""
		ASSERT_TRUE( cred ) << "the credential is not cached under the default connection's slug";
		EXPECT_EQ( cred->LoginName(), "user1" );
		EXPECT_TRUE( cred->UserPK() ) << "AddSession resolved no user";
		EXPECT_EQ( Opc::Server::UAAccess::ResolveUser(*Opc::Server::AppClient(), "user1").Value, cred->UserPK().Value ) << "the OpcServer resolves the login to another user than the hub";
		EXPECT_EQ( FailureStatus([&]{ Post(AppPort(), "/login", body("nope")); }), optional{http::status::unauthorized} );
		Post( AppPort(), "/logout", "{}", authorization );
	}

	//open62541-1.5.9 review #3:  a username login's UserPK is not stable over a session's life - the first login on a fresh
	//install activates as UserPK{}, since the hub inserts the user only afterwards, and the next re-activation resolves the
	//hub's row.  The stack already holds a re-activation to the same user name, so ActivateSession takes the resolved user
	//rather than refusing it as an identity change, which the open62541 client answers by closing the connection.
	TEST_F( HubRoutingTests, ReactivatingAUsernameLoginResolvesItsUser ){
		let login = Post( AppPort(), "/login", serialize(jobject{{"opc",Gateway::Tests::OpcServerSlug},{"user","user1"},{"password","0123456789ABCD"}}) );//the hub's row for user1, if no earlier test made it.
		Post( AppPort(), "/logout", "{}", string{login.Headers()[http::field::authorization]} );
		let resolved = Opc::Server::UAAccess::ResolveUser( *Opc::Server::AppClient(), "user1" );
		ASSERT_TRUE( resolved );

		UA_UserNameIdentityToken token; UA_UserNameIdentityToken_init( &token );
		token.policyId = UA_STRING_ALLOC( "open62541-username-policy" );
		token.userName = UA_STRING_ALLOC( "user1" );
		token.password = UA_BYTESTRING_ALLOC( "0123456789ABCD" );
		UA_ExtensionObject identity; UA_ExtensionObject_init( &identity );
		UA_ExtensionObject_setValueNoDelete( &identity, &token, &UA_TYPES[UA_TYPES_USERNAMEIDENTITYTOKEN] );
		void* slot = new Opc::Server::UAAccess::SessionContext{ "", TimePoint::max(), 0, UserPK{} };//as first activated, before the hub had the user.
		let ua = Opc::Server::GetUAServer().Ptr();
		EXPECT_EQ( Opc::Server::UAAccess::ActivateSession(ua, &UA_Server_getConfig(ua)->accessControl, nullptr, nullptr, nullptr, &identity, &slot), UA_STATUSCODE_GOOD );
		EXPECT_EQ( static_cast<Opc::Server::UAAccess::SessionContext*>(slot)->UserPK, resolved );
		Opc::Server::UAAccess::CloseSession( ua, nullptr, nullptr, slot );
		UA_UserNameIdentityToken_clear( &token );
	}

	//The "OPC UA Server" component's seeds (setup/OpcHubSetup.nsi SEC_OPCSERVER, setup/linux/build-deb.sh), applied the way the
	//hub applies them - DB::SeedFile, twice:  the Google provider type and row, provider 7 for the bundled server, the server
	//as the default connection.  Here the connection insert also takes ServerCnnctnMAwait's provider step (the gateway is configured
	//and its client connected by now, unlike inside either build's first sync), which has to reuse the seeded provider row rather than insert a second
	//one (ProviderMAwait::Check).
	TEST_F( HubRoutingTests, OpcServerComponentSeeds ){
		WebSession root;
		let& scriptPaths = Settings::FindDefaultArray( "/dbServers/scriptPaths" );//<repo>/apps/AppServer/config/sql/<dialect>, libs/access/config/sql/<dialect>, apps/OpcGateway/config/sql/<dialect>
		ASSERT_EQ( scriptPaths.size(), 3u );
		auto configDir = [&]( uint i ){ return fs::path{ string{Json::AsSV(scriptPaths[i])} }.parent_path().parent_path(); };
		let ql = App::Server::QLPtr();
		let& schema = *Gateway::GetViewPtr( "server_connections" )->Schema;//not skipping unchanged files, SeedFile asks the schema for nothing else.
		for( uint pass=0; pass<2; ++pass ){
			for( let& file : {configDir(1)/"release-google.mutation", configDir(1)/"release-opcServer.mutation", configDir(2)/"release-opcServer.mutation", configDir(1)/"release-opcServer.roles"} )
				ASSERT_NO_THROW( DB::SeedFile(schema, file.filename().string(), IO::Load(file), ql, false) ) << file.string() << " pass " << pass;//Upsert is idempotent (LocalQL checks the slug first), so the .roles createRole survives the second pass.
		}
		auto one = [&]( string query, sv name )->jobject { let d = QL( AppPort(), move(query), root.Authorization ); let& v = d.as_object().at( name ); return v.is_object() ? v.get_object() : jobject{}; };
		EXPECT_EQ( Json::FindDefaultSV(one("provider(id:1){ id providerTypeId }", "provider"), "providerTypeId"), "Google" );//the ql spells the enum by name
		EXPECT_EQ( Json::FindDefaultSV(one("provider(name:\"OpcServer\"){ id providerTypeId }", "provider"), "providerTypeId"), "OpcServer" );//id 7 on an install; here the test connection's provider took 7 first, so the seeded insert was skipped and the connection's create step made the row
		let connection = one( "serverConnection(slug:\"OpcServer\"){ id url isDefault certificateUri }", "serverConnection" );
		EXPECT_EQ( Json::FindDefaultSV(connection, "url"), "opc.tcp://127.0.0.1:4840" );
		EXPECT_EQ( Json::FindDefaultSV(connection, "certificateUri"), Ƒ("urn:{}:Jde-Cpp:OpcServer", Process::HostName()) );//the server's applicationUri (Opc.Server.jsonnet), the seed's $(HostName) expanded.
		EXPECT_TRUE( Json::FindBool(connection, "isDefault").value_or(false) );
		//install-issues #25: the machine role this component ships (release-opcServer.roles) - Administer on opc.install nodeIds,
		//so granting OpcServer.web is one tick on its Roles tab, the grant the server's startup warning asks for.
		let role = one( "role(slug:\"opc-server-instance\"){ name permissionRight{ allowed resource(schemaName:\"opc.install\", slug:\"nodeIds\"){ slug } } }", "role" );
		EXPECT_EQ( Json::FindDefaultSV(role, "name"), "OPC Server Instance" ) << serialize( role );
		let perm = Json::FindDefaultObject( role, "permissionRight" );
		EXPECT_EQ( Json::FindDefaultSV(Json::FindDefaultObject(perm, "resource"), "slug"), "nodeIds" ) << "grants on opc.install nodeIds";
		EXPECT_TRUE( Allowed(perm).contains("Administer") ) << "Administer - the delegation grant - " << serialize( perm );
		//...and on its logs:  Administer, as every enforced root of the schema must have for the delegation to hold, plus Read and
		//Update for its own log levels - LoadLogSettings reads them over the socket as this account, and a change saves the same way.
		let logsRole = one( "role(slug:\"opc-server-instance\"){ permissionRight{ allowed resource(schemaName:\"opc.install\", slug:\"logs\"){ slug } } }", "role" );
		let logs = Json::FindDefaultObject( logsRole, "permissionRight" );
		EXPECT_EQ( Json::FindDefaultSV(Json::FindDefaultObject(logs, "resource"), "slug"), "logs" ) << serialize( logsRole );
		EXPECT_EQ( Allowed(logs), (flat_set<string>{"Administer", "Read", "Update"}) ) << serialize( logs );
		//...and Read on the access tables its access load and event subscriptions read as this account (ConfigureAwait):  each
		//declares Read, so enforcing one would otherwise stop the server starting (325-logs-resource review #3).
		for( let slug : {"acl", "groups", "resources", "roles", "users"} ){
			let accessRole = one( Ƒ("role(slug:\"opc-server-instance\"){{ permissionRight{{ allowed resource(schemaName:\"access\", slug:\"{}\"){{ slug }} }} }}", slug), "role" );
			let grant = Json::FindDefaultObject( accessRole, "permissionRight" );
			EXPECT_EQ( Json::FindDefaultSV(Json::FindDefaultObject(grant, "resource"), "slug"), slug ) << serialize( accessRole );
			EXPECT_EQ( Allowed(grant), (flat_set<string>{"Read"}) ) << slug << ": " << serialize( grant );
		}
		//...and Create on the hub's app/registration, which registering takes once that is enforced (reviews-issue/pre-auth-pass.md #1).
		let registrationRole = one( "role(slug:\"opc-server-instance\"){ permissionRight{ allowed resource(schemaName:\"app\", slug:\"registration\"){ slug } } }", "role" );
		let registration = Json::FindDefaultObject( registrationRole, "permissionRight" );
		EXPECT_EQ( Json::FindDefaultSV(Json::FindDefaultObject(registration, "resource"), "slug"), "registration" ) << serialize( registrationRole );
		EXPECT_EQ( Allowed(registration), (flat_set<string>{"Create"}) ) << serialize( registration );
		Gateway::Tests::PurgeServerCnnctn( Json::FindNumber<Gateway::ServerCnnctnPK>(connection, "id").value_or(0) );//the purge takes its provider with it
		EXPECT_TRUE( one("provider(name:\"OpcServer\"){ id }", "provider").empty() );
	}
	//The shipped Owner (libs/access/config/release.roles), "every permission on every resource":  with the roles under it, each
	//right of every root the hub declares, so a table a release adds fails here until the seed names it.  The historian's, OEE's,
	//the calendars' and the flows' tables went in with no line.  The seed names the installed OPC UA server's schema, opc.install:
	//the server here is another instance, so its roots are asked of their opc.install twins, rows the seed's reference made.
	//And Gateway Instance, Administer on each of the gateway's:  its sync is refused where one is enforced that it lacks (access-review4 #15).
	TEST_F( HubRoutingTests, OwnerHoldsEveryRightOnEveryResource ){
		auto app = App::Server::AppClient();
		constexpr sv slug{ "hubOwnerRights" };
		auto purgeUser = [&]{
			for( let& r : app->QuerySync<jarray>("users( slug:$slug ){ id }", {{"slug", slug}}) )
				app->QuerySync<jvalue>( "purgeUser( id:$id )", {{"id", Json::AsNumber<uint>(r.as_object(), "id")}} );
		};
		purgeUser();//a run killed before its cleanup.
		//A user that exists, which resourceRights asks for (Authorize::TestUser):  the default session's user 1 is none on SQL Server, whose ids start at 1001.
		WebSession root{ Jde::UserPK{Json::AsNumber<Jde::UserPK::Type>(app->QuerySync<jobject>("createUser( slug:$slug, name:$slug ){ id }", {{"slug", slug}}), "id")} };
		absl::Cleanup purgedUser = [&]{
			try{ purgeUser(); }
			catch( const std::exception& e ){ ADD_FAILURE() << "the user '" << slug << "' is left:  " << e.what(); }
		};
		let& scriptPaths = Settings::FindDefaultArray( "/dbServers/scriptPaths" );
		ASSERT_EQ( scriptPaths.size(), 3u );
		let seed = fs::path{ string{Json::AsSV(scriptPaths[1])} }.parent_path().parent_path()/"release.roles";
		let& schema = *Gateway::GetViewPtr( "server_connections" )->Schema;
		auto ql = [&]( string query ){ return QL( AppPort(), move(query), root.Authorization ); };
		auto findRole = [&]( sv slug ){ return Json::FindNumber<uint>( Json::FindDefaultObject(ql(Ƒ("role( slug:\"{}\" ){{ id }}", slug)).as_object(), "role"), "id" ); };
		absl::Cleanup purge = [&]{//on the way out of an ASSERT or a throw too, a seed half applied among them.  A destructor:  nothing may leave it.
			for( let slug : {"owner", "engineer", "operator", "maint-tech", "gateway-instance", "sa", "viewer"} ){//parents before children.
				try{
					if( let id = findRole(slug); id )
						ql( Ƒ("mutation purgeRole( id:{} )", *id) );
				}
				catch( const std::exception& e ){
					ADD_FAILURE() << "the shipped role '" << slug << "' is left:  " << e.what();
				}
			}
		};
		ASSERT_NO_THROW( DB::SeedFile(schema, seed.filename().string(), IO::Load(seed), App::Server::QLPtr(), false) );
		let owner = findRole( "owner" ).value_or( 0 ), instance = findRole( "gateway-instance" ).value_or( 0 );
		ASSERT_NE( owner, 0u ) << "the seed made no owner";
		ASSERT_NE( instance, 0u ) << "nor a gateway-instance";
		let resources = Json::AsArray( ql("resources( criteria:null ){ id schemaName slug allowed }").as_object(), "resources" );
		flat_map<string,uint> ids;//by schema/slug
		for( let& v : resources ){
			let& r = Json::AsObject( v );
			ids.emplace( Ƒ("{}/{}", Json::AsSV(r, "schemaName"), Json::AsSV(r, "slug")), Json::AsNumber<uint>(r, "id") );
		}
		uint declared{};
		for( let& v : resources ){
			let& r = Json::AsObject( v );
			let allowed = Access::ToRights( Json::FindDefaultArray(r, "allowed") );
			if( empty(allowed) )//a row a role's reference made, which no server here declares.
				continue;
			++declared;
			let schemaName = Json::AsSV( r, "schemaName" );
			let key = Ƒ( "{}/{}", schemaName.starts_with("opc") ? "opc.install" : schemaName, Json::AsSV(r, "slug") );
			Access::ERights held{}, instanceHeld{};
			if( let id = ids.find(key); id!=ids.end() ){
				for( let& role : Json::AsArray(Json::AsObject(ql(Ƒ("resourceRights( id:{} ){{ roles{{ id allowed }} }}", id->second)).as_object(), "resourceRights"), "roles") ){
					let roleId = Json::AsNumber<uint>( Json::AsObject(role), "id" );
					if( roleId==owner || roleId==instance )
						( roleId==owner ? held : instanceHeld ) = (Access::ERights)Json::AsNumber<uint8>( Json::AsObject(role), "allowed" );
				}
			}
			EXPECT_EQ( underlying(held & allowed), underlying(allowed) ) << "owner on " << key;
			if( schemaName=="gateway" )
				EXPECT_EQ( underlying(instanceHeld), underlying(Access::ERights::Administer) ) << "gateway-instance on " << key;
		}
		EXPECT_GT( declared, 30u ) << "the access, app and gateway tables, and the OPC UA server's two";
	}
	//A group's history fields reach the gateway's historian through HubQL, not the pass-through or the engine:  a read of a
	//group the hub doesn't host answers that it doesn't, and an edit, with nothing enforcing hist_groups, is refused before
	//anything else is looked at (Authorize::TestEnforced).
	TEST_F( HubRoutingTests, GroupHistoryReachesTheHistorian ){
		WebSession root;
		let answer = [&]( string query )->string{
			try{
				return Post( AppPort(), "/graphql", serialize(jobject{{"query", move(query)}}), root.Authorization ).Body();
			}
			catch( ClientHttpResException& e ){
				return e.Res().Body();
			}
		};
		constexpr sv args{ "group: 999999, nodes: {nsu:\"urn:jde:pumps\", i:6054}, start: {seconds:1767225600, nanos:0}, end: {seconds:1767312000, nanos:0}" };
		let read = answer( Ƒ("history( {} ){{ values{{ value }} }}", args) );
		EXPECT_NE( read.find("isn't one this gateway historizes"), string::npos ) << read;
		let edit = answer( Ƒ("purgeHistory( {} ){{ nodes{{ status }} }}", args) );
		EXPECT_NE( edit.find("needs a grant on an enforced resource"), string::npos ) << edit;
		let capabilities = answer( "historyCapabilities( group: 999999 ){ update }" );
		EXPECT_NE( capabilities.find("isn't one this gateway historizes"), string::npos ) << capabilities;
	}
}