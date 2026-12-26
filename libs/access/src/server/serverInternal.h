#pragma once

namespace Jde::DB{ struct AppSchema; struct IDataSource; struct InsertClause; struct ISqlRunner; struct Table; }
namespace Jde::QL{ struct LocalQL; struct TableQL; }
namespace Jde{ struct AnyVoidTask; }
namespace Jde::Access{ struct Authorize; }
namespace Jde::Access::Server{
	α LocalQL()ι->QL::LocalQL&;
	α Authorizer()ι->Authorize&;
	α TestAccessAdmin( str slug, UserPK executer, SRCE )ε->void;//Administer on one of the access schema's own resources, by (schema, slug):  another schema's slug never answers.
	//Refuses, 404, a list with a pk that is no role's.  Roles and direct grants share access_permissions' pks, so a grant's sent for a role would
	//be granted, or made a member, on Administer of `roles` alone, not of the grant's resource (access-review4 #9).  Every entry that takes a
	//role's pk asks it, after its admin check;  one that takes a grant's asks ReadGrant.
	α TestIsRole( vector<RolePK> rolePKs, SRCE )ε->AnyVoidTask;
	//A grant as it is stored, `{id allowed denied resource{id schemaName slug criteria deleted}}`, for its event and its reply:  the caches
	//take a grant's rights and its resource's key from the event, and the client's spelling of either need not be the row's (access-review4 #2, A).
	//Refuses, 404, a pk that is no grant's, a role's included:  a role has no rights row.
	//A deleted resource's too:  access_role_add makes a missing root unenforced, and a grant that named no resource id was dropped (reviews/m3-closing.md #11).
	α ReadGrant( DB::ISqlRunner& db, PermissionPK pk, jobject& grant, SRCE )ε->AnyVoidTask;
	α FindGrant( DB::ISqlRunner& db, PermissionPK pk, jobject& grant, SRCE )ε->AnyVoidTask;//ReadGrant, with the id alone where there is no such grant, in place of its refusal.
	//Runs a grant's proc and reads the grant back in one transaction, so a grant the caller is refused, or that no event could say, isn't
	//there:  MySQL's and SQL Server's procs commit each statement on its own (access-review4 #21).
	α WriteGrant( DB::InsertClause proc, jobject& grant, SRCE )ε->AnyVoidTask;
	//One row's children, `group(id:5){ groupMembers{…} }`:  its id or slug is the one filter and nothing of its own is asked for, so they
	//need no parent to be matched to.
	α IsKeyAlone( const QL::TableQL& query )ι->bool;
	α DS()ι->DB::IDataSource&;
	α GetTablePtr( str name, SRCE )ε->sp<DB::Table>;
	α GetTable( str name, SRCE )ε->const DB::Table&;
	α AccessSchema()ι->DB::AppSchema&;
	α PublishPurged( UserPK::Type identityPK, bool isGroup )ι->void;//userPurged or groupPurged, for one that went with its provider.
	α PublishUserCreated( UserPK userPK, string name )ι->void;//the userCreated event for a user the login procs made - see the definition
}