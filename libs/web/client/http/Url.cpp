#include <jde/web/client/http/Url.h>
#include <absl/strings/match.h>
#include <jde/fwk/str.h>

#define let const auto

namespace Jde::Web::Client{
	α Origin::operator==( const Origin& o )Ι->bool{ return Port==o.Port && IsSsl==o.IsSsl && absl::EqualsIgnoreCase( Host, o.Host ); }
	α Origin::Authority()Ι->string{
		auto y = Host.contains( ':' ) ? Ƒ( "[{}]", Host ) : Host;
		return Port==(IsSsl ? 443 : 80) ? y : Ƒ( "{}:{}", y, Port );
	}

	//What comes before the character, not the character:  this is logged.
	Ω checkCharacters( sv part, SL sl )ε->void{
		let bad = std::ranges::find_if( part, [](char c){ return (uint8)c<=0x20 || c==0x7f; } );
		THROW_IFSL( bad!=part.end(), "'{}' is followed by a space or a control character, which a url can't have.", sv{part.begin(), bad} );
	}
	Ω parseOrigin( sv url, SL sl )ε->std::pair<Origin,sv>{
		checkCharacters( url, sl );
		let isSsl = absl::StartsWithIgnoreCase( url, "https://" );
		THROW_IFSL( !isSsl && !absl::StartsWithIgnoreCase(url, "http://"), "'{}' is not an http or https url.", url );
		let rest = url.substr( isSsl ? 8 : 7 );
		let authority = rest.substr( 0, rest.find_first_of("/?#") );
		THROW_IFSL( authority.contains('@'), "'{}' carries a user, which a request does not send.", url );
		let parts = Str::ParseUrl( authority );
		let port = parts.Port.empty() ? PortType( isSsl ? 443 : 80 ) : Str::TryTo<PortType>( string{parts.Port} );
		THROW_IFSL( !port, "'{}' has a port that is not one.", url );
		return { {string{parts.Host}, *port, isSsl}, rest.substr(authority.size()) };
	}

	Url::Url( Client::Origin origin, string target, SL sl )ε:
		Origin{ move(origin) },
		Target{ move(target) }{
		auto& host = Origin.Host;
		if( host.starts_with('[') && host.ends_with(']') )
			host = host.substr( 1, host.size()-2 );
		checkCharacters( host, sl );
		THROW_IFSL( host.empty() || host.find_first_of("/\\?#@[]")!=string::npos, "'{}' is not a host.", host );

		checkCharacters( Target, sl );
		Target.resize( std::min(Target.find('#'), Target.size()) );
		if( Target.empty() || Target.starts_with('?') )
			Target.insert( 0, "/" );
		THROW_IFSL( !Target.starts_with('/'), "'{}' is not a path.", Target );
	}
	Url::Url( sv url, SL sl )ε{
		let [origin, target] = parseOrigin( url, sl );
		*this = Url{ origin, string{target}, sl };
	}

	α Url::Resolve( sv location, SL sl )Ε->Url{
		if( location.starts_with("//") )//a server, by this one's scheme.
			return Url{ Ƒ("{}:{}", Origin.IsSsl ? "https" : "http", location), sl };
		return location.starts_with('/') ? Url{ Origin, string{location}, sl } : Url{ location, sl };
	}
	α Url::ToString()Ι->string{ return Ƒ( "{}://{}{}", Origin.IsSsl ? "https" : "http", Origin.Authority(), Target ); }
}