#pragma once
#include <jde/fwk/chrono.h>
#include <jde/fwk/co/Await.h>
#include <jde/fwk/co/BlockAwait.h>
#include <jde/fwk/crypto/PublicKey.h>
#include <jde/web/ISessionAuthority.h>
#include <jde/web/Jwt.h>
#include <jde/app/usings.h>
#include <jde/app/log/ProtoLog.h>
#include <jde/web/client/proto/Web.FromServer.pb.h>
#include <jde/fwk/log/SpdLog.h>	//no longer reachable through <jde/fwk.h>

namespace Jde::QL{ struct RequestQL; }
namespace Jde::App{
	α InstanceName()ι->string;//settings "/instanceName", else Debug/Release - the name the AppServer registers a process under, its own included.
	struct IApp : Web::ISessionAuthority{
		α InstancePK()Ι->ProgInstPK{ return _instancePK; }
		α ConnectionPK()Ι->App::ConnectionPK{ return _connectionPK; }
		β PublicKey()Ι->Crypto::PublicKey = 0;//the AppServer's, which an app client is given again by each reconnect.
		α SetAppPKs( ProgInstPK instPK, App::ConnectionPK pk )ι->void{ _instancePK = instPK; _connectionPK = pk; }
		α SessionInfoAwait( SessionPK, bool /*hasSocket*/=false, SL=SRCE_CUR )ε->up<TAwait<Web::FromServer::SessionInfo>> override{ return {}; }//a local app's:  unreachable, as Sessions::UpsertAwait asks no local app.
		α Verify( const Web::Jwt& jwt )Ε->void;
		β ClientQuery( QL::RequestQL&& q, UserPK executer, SRCE )ε->up<TAwait<jvalue>>; //AppServer->[Gateway]|[OpcServer]:  `status` alone, unless an app serves more.
		Ω Status()ι->jobject{
			return jobject{
				{"memory", Process::MemorySize()},
				{"startTime", ToIsoString<seconds>(Process::StartTime())},
				{"uptimeSeconds", duration_cast<std::chrono::seconds>(Clock::now()-Process::StartTime()).count()},
				{"timeZone", TimeZoneName()}
			};
		}
		//This process's IANA zone, std::chrono::current_zone(), or UTC when it can't be determined, since a throw would take the status
		//with it:  a new calendar's default zone (docs/calendar/spec.md *Open questions* #8).
		Ω TimeZoneName()ι->str;

		α LoadLogSettings( SRCE )ι->void;//every log target's instanceTagLevel rows, applied to the loggers this process runs.
		template<class T=jobject> [[nodiscard]] α Query( string&& q, jobject variables, bool returnRaw=true, SRCE )ε->up<TAwait<T>>;
		template<class T=jobject> α QuerySync( string&& q, jobject variables, bool returnRaw=true, SRCE )ε->T;

	protected:
		β QueryArray( string&& q, jobject variables, bool returnRaw, SRCE )ε->up<TAwait<jarray>> = 0;
		β QueryObject( string&& q, jobject variables, bool returnRaw, SRCE )ε->up<TAwait<jobject>> = 0;
		β QueryValue( string&& q, jobject variables, bool returnRaw, SRCE )ε->up<TAwait<jvalue>> = 0;
	private:
		atomic<ProgInstPK> _instancePK{};//atomic:  a reconnect sets them while others read.
		atomic<App::ConnectionPK> _connectionPK{};
	};

	Ŧ IApp::Query( string&& q, jobject variables, bool returnRaw, SL sl )ε->up<TAwait<T>>{
		if constexpr ( std::is_same_v<T, jarray> )
			return QueryArray( move(q), move(variables), returnRaw, sl );
		else if constexpr ( std::is_same_v<T, jobject> )
			return QueryObject( move(q), move(variables), returnRaw, sl );
		else if constexpr ( std::is_same_v<T, jvalue> )
			return QueryValue( move(q), move(variables), returnRaw, sl );
		else
			static_assert( false, "Unsupported type for IApp::Query" );
	}
	Ŧ IApp::QuerySync( string&& q, jobject variables, bool returnRaw, SL sl )ε->T{
		up<TAwait<T>> await = Query<T>( move(q), move(variables), returnRaw, sl );
		return BlockAwait<TAwait<T>,T>( move(*await) );
	}
	Ξ IApp::Verify( const Web::Jwt& jwt )Ε->void{
		const auto key = PublicKey();
		THROW_IF( key!=jwt.PublicKey, "Signor not trusted" );
		Crypto::Verify( key, jwt.HeaderBodyEncoded, jwt.Signature );
	}
}