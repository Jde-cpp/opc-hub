#include "ServerMock.h"
#include <jde/web/client/ClientSsl.h>
#include "jde/fwk.h"
#include <jde/web/Jwt.h>
#include <jde/web/server/Server.h>
#include <jde/web/server/Web.FromServer.h>
#include <jde/fwk/process/execution.h>
#include <jde/ql/IQL.h>
#include <jde/ql/ql.h>
#include <jde/ql/types/MutationQL.h>
#include <jde/ql/types/TableQL.h>

#define let const auto

namespace Jde::Web{
	optional<std::jthread> _webThread;

	//Signs in the user a token's name gives the pk of.
	struct TestAppClient : ISessionAuthority{
		α IsLocal()Ι->bool override{ return true; }
		α Login( Jwt&& jwt, SL sl )ε->up<TAwait<Web::FromServer::SessionInfo>> override{
			return mu<CompletedAwait<Web::FromServer::SessionInfo>>( [name=move(jwt.UserName)]{
				let pk = Str::TryTo<UserPK::Type>( name );
				THROW_IF( !pk, "No user '{}'.", name );
				Web::FromServer::SessionInfo y;
				y.set_user_pk( *pk );
				return y;
			}, sl );
		}
		α SessionInfoAwait( SessionPK, bool, SL )ε->up<TAwait<Web::FromServer::SessionInfo>> override{ return {}; }
	};
	sp<ISessionAuthority> _appClient = ms<TestAppClient>();
	α Mock::AppClient()ι->sp<ISessionAuthority>{ return _appClient; }

	//Answers off the caller's stack:  Resume() runs the awaiting coroutine to completion and destroys this awaitable along with the
	//frame that owns it, so it can't be called from inside Suspend() - post it and let Suspend() return first.
	struct SessionInfoStubAwait final : TAwait<Web::FromServer::SessionInfo>{
		SessionInfoStubAwait( function<Web::FromServer::SessionInfo()> answer, SL sl )ι:TAwait<Web::FromServer::SessionInfo>{sl}, _answer{move(answer)}{}
		α Suspend()ι->void override{
			Post( [this]{
				optional<Web::FromServer::SessionInfo> info; up<Exception> e;
				try{
					info = _answer();
				}
				catch( Exception& x ){
					e = x.Move();
				}
				if( info )
					Resume( move(*info) );
				else
					ResumeExp( move(*e) );
			} );
		}
	private:
		function<Web::FromServer::SessionInfo()> _answer;
	};
	struct AppServerStub final : TestAppClient{
		AppServerStub( Mock::SessionAnswer answer )ι:_answer{move(answer)}{}
		α IsLocal()Ι->bool override{ return false; }
		α SessionInfoAwait( SessionPK sessionId, bool hasSocket, SL sl )ι->up<TAwait<Web::FromServer::SessionInfo>> override{
			return mu<SessionInfoStubAwait>( [sessionId, hasSocket, answer=_answer]{ return answer(sessionId, hasSocket); }, sl );
		}
	private:
		Mock::SessionAnswer _answer;
	};
	α Mock::AppServer( SessionAnswer answer )ι->sp<ISessionAuthority>{ return ms<AppServerStub>( move(answer) ); }
	α Mock::ForeignAppClient( string userEndpoint, UserPK userPK, steady_clock::duration expiresIn )ι->sp<ISessionAuthority>{
		return AppServer( [=]( SessionPK sessionId, bool ){ return Server::ToProto( Server::SessionInfo{sessionId, steady_clock::now()+expiresIn, userPK, userEndpoint, true} ); } );
	}
	α Mock::FailingAppClient( EHttpStatus status )ι->sp<ISessionAuthority>{
		return AppServer( [status]( SessionPK, bool )->Web::FromServer::SessionInfo{ throw Exception{ "SessionInfoAwait stub failure", ExceptionArgs{status} }; } );
	}

	//#248: /graphql end to end with no database.  `echo` is a system table, so the parser resolves no view for it, and the query
	//`echo` and the mutation `createEcho` answer with what reached them - the parse, the variables and the response shape are
	//what is under test.  Anything else falls through to the select, which has no data source here.
	struct EchoQL final : QL::IQL{
		α Authorizer()ε->Access::Authorize& override{ throw Exception{"noImpl"}; }
		α AuthorizerPtr()ε->sp<Access::Authorize> override{ return {}; }
		α CustomQuery( QL::TableQL& ql, QL::Creds, SL sl )ι->up<TAwait<jvalue>> override{
			if( ql.JsonName!="echo" )
				return {};
			jarray columns;
			for( let& c : ql.Columns )
				columns.emplace_back( c.JsonName );
			return mu<CompletedAwait<jvalue>>( [y=jobject{ {"args", ql.ExtrapolateVariables()}, {"columns", move(columns)} }]()->jvalue{ return y; }, sl );
		}
		α CustomMutation( QL::MutationQL& m, QL::Creds, SL sl )ι->up<TAwait<jvalue>> override{
			if( m.JsonTableName!="echo" )
				return {};
			return mu<CompletedAwait<jvalue>>( [y=jobject{ {"command", m.CommandName}, {"args", m.ExtrapolateVariables()} }]()->jvalue{ return y; }, sl );
		}
		α LogQuery( QL::TableQL&&, QL::Creds, SL )ε->up<TAwait<jvalue>> override{ throw Exception{"noImpl"}; }
		α LogSettingsQuery( QL::TableQL&&, QL::Creds, SL )ε->up<TAwait<jvalue>> override{ throw Exception{"noImpl"}; }
		α StatusQuery( QL::TableQL&&, QL::Creds, SL )ε->jobject override{ throw Exception{"noImpl"}; }
		α Query( string, jobject, UserPK, bool, SL )ε->up<TAwait<jvalue>> override{ throw Exception{"noImpl"}; }
		α QueryObject( string, jobject, UserPK, bool, SL )ε->up<TAwait<jobject>> override{ throw Exception{"noImpl"}; }
		α QueryArray( string, jobject, UserPK, bool, SL )ε->up<TAwait<jarray>> override{ throw Exception{"noImpl"}; }
		α Upsert( string, jobject, UserPK )ε->jarray override{ throw Exception{"noImpl"}; }
		α Schemas()Ι->const vector<sp<DB::AppSchema>>& override{ return _schemas; }
		α Subscribe( string&&, jobject, sp<QL::IListener>, UserPK, SL )ε->up<TAwait<vector<QL::SubscriptionId>>> override{ throw Exception{"noImpl"}; }
	private:
		vector<sp<DB::AppSchema>> _schemas;
	};
	sp<QL::IQL> _ql = ms<EchoQL>();
	α Mock::RequestHandler::QLServer()ι->sp<QL::IQL>{ return _ql; }

	sp<Mock::RequestHandler> _requestHandler;
	α Mock::Start( jobject settings )ε->void{
		QL::SetSystemTables( {"echo"} );
		_requestHandler = ms<RequestHandler>( move(settings) );
		Server::Start( _requestHandler );//generates the self-signed cert if needed and self-anchors it (C1) - in-process clients trust the mock with no incantation here.
	}

	α Mock::Handler()ι->Server::IRequestHandler&{ return *_requestHandler; }
	α Mock::WebSessions()ι->const sp<Server::Sessions>&{ return _requestHandler->WebSessions(); }

	α Mock::Stop()ι->void{
		Server::Stop( _requestHandler );
	}
}