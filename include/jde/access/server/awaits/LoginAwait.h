#pragma once
#include <jde/fwk/co/Await.h>
#include <jde/fwk/crypto/Certificate.h>
#include <jde/fwk/crypto/PublicKey.h>
#include <jde/db/awaits/ScalerAwait.h>

namespace Jde::Access::Server{
	//The user of a key that signed a login.  A new key is enrolled by its certificate, trusted under /access/trustedCertDirs.  The key
	//alone does from then on, until that certificate expires:  the login after needs one that would enroll it, which is stored in its place.
	struct LoginAwait final : TAwait<UserPK>{
		using base = TAwait<UserPK>;
		LoginAwait( Crypto::PublicKey publicKey, vector<byte> certificate, string&& description, SRCE )ι;
		//The host's own certificate, enrolled with no trust anchor:  its `ssl` block names it and the host holds its key.  The hub,
		//which never logs in to itself, so its collector's certificate token has a user (HistHost::Collector).
		Ω Own( vector<byte> certificate, string&& description, SRCE )ε->LoginAwait;
		α Suspend()ι->void override;
	private:
		LoginAwait( Crypto::PublicKey publicKey, vector<byte> certificate, string&& description, bool own, SL sl )ι;
		α LoginTask()ι->VoidTask;
		α Vouched()ε->Crypto::Certificate;//the presented certificate, trusted and the key's.
		α Renewal( UserPK userPK, TimePoint expired )ε->DB::Sql;
		α InsertUser( string&& modulusHex, uint32_t exponent, Crypto::Certificate&& info, string name )ι->DB::ScalerAwait<UserPK::Type>::Task;
		vector<byte> _certificate;
		string _description;
		bool _own;
		Crypto::PublicKey _publicKey;
	};
}