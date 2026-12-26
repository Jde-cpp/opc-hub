#pragma once
#include <jde/access/access.h>
#include <jde/ql/types/MutationQL.h>

//Writes a table's ops do not declare are the system's alone.  These have callers that are not, so Server::CustomMutation
//routes them here:  an admin check, then the stock mutation run as the system, with the args named for it and no other.
namespace Jde::Access::Server{
	struct AdminWriteAwait : TAwait<jvalue>, noncopyable{
		AdminWriteAwait( QL::MutationQL m, UserPK executer, SRCE )ι:TAwait<jvalue>{ sl }, _mutation{ move(m) }, _executer{ executer }{}
		α Suspend()ι->void override{ Execute(); }
	protected:
		β Test()ε->void=0;
		β Execute()ι->TAwait<jvalue>::Task=0;//Test, then the stock mutation as the system.
		QL::MutationQL _mutation;
		Jde::UserPK _executer;
	};

	//updatePermissionRight( id:42, allowed:255, denied:0 ) - the Permissions tab's save.  A known user with Administer on the grant's
	//resource, the right RoleMAwait::RemovePermission asks to drop it.
	struct PermissionRightMAwait final : AdminWriteAwait{
		using AdminWriteAwait::AdminWriteAwait;
	private:
		α Test()ε->void override;
		α Execute()ι->TAwait<jvalue>::Task override;//its event says which resource, which the arguments don't.
	};

	//createResource / updateResource - every instance's resource sync (ResourceSyncAwait), which reaches the AppServer as the
	//instance's own login - and purgeResource by a criteria row's key, schemaName, slug and criteria:  a gateway purging a hist group's
	//own row with the group (#357);  by id alone, a root's included, a purge stays the system's.  A known user who administers the row's
	//schema (Authorize::TestSchemaAdmin) - on an update, the schema it is in, any it moves to, and the row itself when it is enforced;  on a
	//purge under an open root, who may grant on the row (Authorize::TestAdminGrant), as its grants go with it (access_resource_purge).  A
	//schema with no enforced root passes, so a fresh install syncs.
	struct ResourceMAwait final : AdminWriteAwait{
		using AdminWriteAwait::AdminWriteAwait;
	private:
		α Test()ε->void override;
		α Execute()ι->TAwait<jvalue>::Task override;//reads the row's schema, and leaves a created row unenforced.
	};

	//createProvider / purgeProvider - a standalone OpcGateway's provider row for an OpcServer connection, run as the gateway's own
	//login (the hub's run as the system).  A known user with Administer on `users`:  a purge takes the provider's identities with it,
	//and says so of each, as its own purge would:  the caches hold identities, and no providers.
	struct ProviderMAwait final : AdminWriteAwait{
		using AdminWriteAwait::AdminWriteAwait;
	private:
		α Test()ε->void override;
		α Execute()ι->TAwait<jvalue>::Task override;
	};
}