#pragma once
#include "../usings.h"

namespace Jde::Web::Client{
	//What a connection is made to, and so what a credential sent on it was given for.
	struct Origin final{
		α operator==( const Origin& o )Ι->bool;//the three alike, a host in either case.
		α Authority()Ι->string;//as a url or a Host header names it:  an IPv6 literal in brackets, and the port where it isn't the scheme's own.
		string Host;//as it is dialled:  an IPv6 literal without its brackets.
		PortType Port{ 443 };
		bool IsSsl{ true };
	};
	//An http or https url as it is requested, its fragment left out.  Throws for one that is no such url, that carries a user, or
	//that has a space or a control character, which would end the request line and begin what follows it as another.
	struct Url final{
		Url( sv url, SRCE )ε;
		Url( Client::Origin origin, string target, SRCE )ε;
		α Resolve( sv location, SRCE )Ε->Url;//where a Location it was answered with leads:  a url, or a path on its own server.
		α ToString()Ι->string;
		Client::Origin Origin;
		string Target;//the path and the query.
	};
}