#include <jde/access/server/awaits/LoginAwait.h>
#include <jde/fwk/co/AnyAwait.h>
#include <jde/db/IDataSource.h>
#include <jde/db/generators/Statement.h>
#include <jde/db/generators/UpdateClause.h>
#include <jde/db/meta/AppSchema.h>
#include <jde/access/Authorize.h>
#include <jde/access/server/accessServer.h>
#include "../serverInternal.h"

#define let const auto
namespace Jde::Access::Server{

	LoginAwait::LoginAwait( Crypto::PublicKey publicKey, vector<byte> certificate, string&& description, SL sl )ι:
		LoginAwait{ move(publicKey), move(certificate), move(description), false, sl }
	{}
	LoginAwait::LoginAwait( Crypto::PublicKey publicKey, vector<byte> certificate, string&& description, bool own, SL sl )ι:
		base{ sl }, _certificate{ move(certificate) }, _description{ move(description) }, _own{ own }, _publicKey{ move(publicKey) }
	{}
	α LoginAwait::Own( vector<byte> certificate, string&& description, SL sl )ε->LoginAwait{
		auto publicKey = Crypto::ExtractPublicKey( certificate, sl );
		return LoginAwait{ move(publicKey), move(certificate), move(description), true, sl };
	}

	α LoginAwait::Vouched()ε->Crypto::Certificate{
		THROW_IF( _certificate.empty(), "No certificate presented." );
		if( !_own )
			TrustVerify( _certificate, _sl );
		THROW_IF( Crypto::ExtractPublicKey(_certificate, _sl)!=_publicKey, "Certificate public key does not match jwt key." );
		return Crypto::Certificate{ _certificate, _sl };
	}
	α LoginAwait::Renewal( UserPK userPK, TimePoint expired )ε->DB::Sql{
		optional<Crypto::Certificate> info;
		try{
			info = Vouched();//not its dates alone:  whoever holds the key can sign a certificate with any.
		}
		catch( const runtime_error& e ){
			throw Exception{ _sl, {EHttpStatus::Unauthorized}, "The certificate this key enrolled with expired '{}', and the login brings none to replace it:  {}", ToIsoString<std::chrono::seconds>(expired), e.what() };
		}
		let& users = GetTable( "users" );
		DB::UpdateClause update;
		update.Add( users.GetColumnPtr("issuer"), {move(info->Issuer)} );
		update.Add( users.GetColumnPtr("subject_alt"), {move(info->SubjectAltName)} );
		update.Add( users.GetColumnPtr("distinguished"), {move(info->DistinguishedName)} );
		update.Add( users.GetColumnPtr("expiration"), DB::Value{info->Expiration} );
		update.Add( users.GetColumnPtr("fingerprint"), {move(info->Fingerprint)} );
		update.Where.Add( users.GetPK(), DB::Value{userPK.Value} );
		return update.Move();
	}
	α LoginAwait::LoginTask()ι->VoidTask{
		try{
			let userTable = GetTablePtr( "users" );
			let identityTable = GetTablePtr( "identities" );
			DB::WhereClause where;
			where.Add( userTable->GetColumnPtr("modulus"), DB::Value{_publicKey.ModulusHex()} );
			where.Add( userTable->GetColumnPtr("exponent"), DB::Value{_publicKey.ExponentInt()} );
			where.Add( userTable->GetColumnPtr("provider_id"), DB::Value{underlying(EProviderType::Key)} );
			DB::Statement statement{
				{ {userTable->GetPK(), userTable->GetColumnPtr("expiration")} },
				{ DB::Join{userTable->GetPK(), identityTable->GetPK()} },
				move( where )
			};
			let rows = co_await Any( DS().SelectAsync(statement.Move(), _sl) );
			if( rows.empty() ){ //enrollment - the presented certificate must chain to a trust anchor and bind the jwt key; it is also the identity authority.
				THROW_IF( _certificate.empty(), "Public key not enrolled and no certificate presented." );
				auto info = Vouched();
				THROW_IF( info.CommonName.empty(), "Certificate subject CN is required for enrollment." );
				auto name = info.Upn.size() ? info.Upn : info.Email.size() ? info.Email : info.CommonName;//UPN → email → CN.
				InsertUser( _publicKey.ModulusHex(), _publicKey.ExponentInt(), move(info), move(name) );
			}
			else{
				const UserPK userPK{ rows[0].Get<UserPK::Type>(0) };
				if( let expiration = rows[0].GetOpt<DB::DBTimePoint>(1); expiration && *expiration<=Clock::now() )
					co_await Any( DS().Execute(Renewal(userPK, *expiration), _sl) );
				ResumeScaler( userPK );
			}
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}
	α LoginAwait::InsertUser( string&& modulusHex, uint32_t exponent, Crypto::Certificate&& info, string name )ι->DB::ScalerAwait<UserPK::Type>::Task{ //name by value: it is read after the insert suspends, when LoginTask's local is gone.
		DB::InsertClause insert{ AccessSchema().Prefix+"user_insert_key",
			{ DB::Value{move(modulusHex)}, DB::Value{exponent}, DB::Value{underlying(EProviderType::Key)},
				DB::Value{ name }, //users.name
				DB::Value{ move(info.CommonName) }, //users.slug
				DB::Value{ move(_description) }, DB::Value{ move(info.Issuer) },
				DB::Value{ move(info.SubjectAltName) },
				DB::Value{ move(info.DistinguishedName) },
				info.Email.empty() ? DB::Value{ nullptr } : DB::Value{ move(info.Email) }, DB::Value{ info.Expiration },
				DB::Value{ move(info.Fingerprint) }} };
		try{
			UserPK userPK{ co_await DS().InsertSeq<UserPK::Type>(move(insert)) };
			Authorizer().CreateUser( userPK, name );
			PublishUserCreated( userPK, move(name) );//the clients' caches - CreateUser is the server's own
			ResumeScaler( userPK );
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}

	α LoginAwait::Suspend()ι->void{
		LoginTask();
	}
}