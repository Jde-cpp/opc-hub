#pragma once
#include <open62541/server.h>
#include <jde/access/Authorize.h>
#include <absl/synchronization/mutex.h>
#include <jde/opc/server/INodeAccess.h>

namespace Jde::Opc::Server{
	//The OpcServer's INodeAccess:  a node's rights from the nodeIds resource that governs it.
	struct OpcAuthorize final: Access::Authorize, INodeAccess{
		OpcAuthorize( string app )ι:Access::Authorize{move(app)}{}
		//The rights this user holds on this node, in the generic vocabulary the acl rows are written in:  what its governing
		//resource - its own, else the nearest configured ancestor's, else root - and every configured ancestor of that one up to
		//root allow, less what any of them denies, enforced or not;  All where none of them is enforced.  A grant on a node adds
		//to the ones above it and never takes them away (reviews-issue/252-effective-rights-group.md #1).  ERights::All when the
		//server enforces no base resource at all (unauthorized:  every node open).  The node-scoped answer every access-control
		//callback owes;  a flat Authorize::Rights/Test on a resource *name* answers All for a name nothing created,
		//which is what left writeMask, browse and AddReferences ungated (opcserver-review3 #8).
		α NodeRights( const NodeId& nodeId, UserPK executer )ι->Access::ERights override;
		//The rights this user holds on this node for an edit of its history:  NodeRights where a resource that is enforced
		//governs the node, and None where none does, though reads then answer All.  An open server knows who asked but holds
		//no policy that says they may change the record, and the audit trail needs one (historian spec *Authorization*, #237).
		α EditRights( const NodeId& nodeId, UserPK executer )ι->Access::ERights override;
		//Whether the user may browse the node - list it, as a folder:  Read on the node, or on any resource configured beneath
		//it in the Objects tree, so the path down to a granted branch lists as r-x on each parent directory does
		//(open62541-1.5.9 review #2, #4).  Outside that tree - Root, Types, Views, the type nodes - namespace 0 and the type
		//nodes stay open whatever the root resource says:  a branch-restricted user decodes the values it may read with them.
		//Reads nothing from the server - since 1.5.9 it answers for every attribute read but Value (review #12).
		α MayBrowse( const NodeId& nodeId, UserPK executer )ι->bool override;
		α UserRights( const NodeId& nodeId, UserPK executer )ι->EAccess override;//NodeRights in UA access-level bits, for getUserAccessLevel, but HistoryWrite, which is EditRights'.
		//The rights for a call of `method` on `object`:  the object's chain with a resource configured on the method node itself one
		//level below it - a grant there adds, a deny there wins (reviews-issue/318-opc-calls.md #2).  Not the method's NodeRights:  an
		//instance of a type references the type's method node rather than copying it, so the instances share one node, which the walk
		//maps to whichever instance it met first.
		α CallRights( const NodeId& object, const NodeId& method, UserPK executer )ι->Access::ERights override;
		α AssignRights( UA_Server& server )ι->void;
		//The AppServer's delegated admin check (ServerSocketSession::TestAdminAwait → OpcServerQL's adminCheck):  who may grant on a node is
		//whoever NodeRights gives Administer there - the same resolution, which only this server can make.  Other targets take the generic flat rule.  Throws AccessException
		//on denial;  a plain Exception before AssignRights has run, so a check that races startup (the socket registers before
		//Configure and AssignRights) is a denial, never a guess.
		α TestAdminNode( str slug, str criteria, UserPK user, SRCE )ε->void;

		β Load( Access::Identities&& identities, Access::ResourcePermissions&& resources, flat_map<Access::RolePK,Access::Role>&& roles, flat_multimap<Access::IdentityPK,Access::PermissionRole>&& acl )ι->void override;//a reconnect's snapshot, which no event reports (access-review4 #12).
		β CreateResource( Access::Resource&& resource )ε->void override;
		β UpdateResource( Access::ResourcePK pk, const jobject& args )ε->bool override;
		β UpdateResourceDeleted( Access::ResourcePK pk, sv schemaName, const jobject& args, bool restored )ε->void override;
		β PurgeResource( Access::ResourcePK pk )ι->void override;//#364:  purges are heard now, so the node map follows - a purged row no longer governs its node.
		//A grant on a node mints its resource in the db, and the roleAdded event is all the cache hears of it - no resourcesCreated,
		//so CreateResource's re-map never ran and the grant waited for a restart (reviews/m3-closing.md #14's open end).
		β AddRolePermission( Access::RolePK rolePK, const Access::Permission& permission, const jobject& resource )ι->void override;
	private:
		α ReassignRights( sv why )ι->void;
		α IsNodeResource( Access::ResourcePK pk, sv schemaName, const jobject& args )ι->bool;
		//AssignRights' walk of the Objects tree, filled with no lock held - UA_Server_browse takes the serviceMutex the access-control
		//callbacks run under - and published afterwards (opcserver-review3 #10).
		struct Walk final{
			α Descend( const NodeId& nodeId, UA_Server& server, Access::ResourcePK resourcePK )ι->void;
			std::map<NodeId, Access::ResourcePK> Base;//the nodeIds resources, by the node each names - the root's by ObjectsFolder.
			bool Enforcing{};//any of them enforced.
			Access::ResourcePK RootResource{};//the root's, when there is one.
			std::map<NodeId, Access::ResourcePK> NodeResources;//each node the walk met, to the resource governing it.
			std::map<NodeId, vector<Access::ResourcePK>> Beneath;//each node, to the base resources met below it.
			std::map<Access::ResourcePK, Access::ResourcePK> Enclosing;//each base resource met below the root, to the one governing the node above it.
			std::set<NodeId> TypeNodes;//outside namespace 0, collected when the root is enforced.
			std::set<NodeId> Visited;
			vector<NodeId> Path;//the node being walked and its ancestors.
		};
		α Publish( Walk&& walk )ι->void;//the walk's maps swapped in under _nodeResourcesMutex.
		struct NodeAccess final{ Access::ERights Rights; Access::ERights Edits; };//NodeRights and EditRights, from one look at the governing resources.
		α Resolve( const NodeId& nodeId, UserPK executer )ι->NodeAccess;
		//The user's rights under the chain:  the OR of what its resources allow, less the OR of what they deny, enforced or not.
		//All where none of them is loaded and enforced, and the edit rights None there:  an edit needs a resource that is enforced.
		ABSL_SHARED_LOCKS_REQUIRED(Mutex) α RightsOnLocked( const vector<Access::ResourcePK>& chain, UserPK executer )ι->NodeAccess;
		struct Governing final{ vector<Access::ResourcePK> Chain; bool InTree; };//InTree:  AssignRights' walk under Objects mapped the node.
		//The resources governing the node - its own, else the nearest configured ancestor's, else root, then each one enclosing
		//that up to root - or nullopt when it is open:  no base resources at all, or none over it and no root.
		ABSL_SHARED_LOCKS_REQUIRED(_nodeResourcesMutex) α GoverningLocked( const NodeId& nodeId )Ι->optional<Governing>;
		ABSL_SHARED_LOCKS_REQUIRED(_nodeResourcesMutex) α ChainLocked( Access::ResourcePK resourcePK )Ι->vector<Access::ResourcePK>;//resourcePK, then up _enclosing.
		absl::Mutex _nodeResourcesMutex;
		std::map<NodeId, Access::ResourcePK> _nodeResources ABSL_GUARDED_BY(_nodeResourcesMutex);
		std::map<NodeId, vector<Access::ResourcePK>> _beneath ABSL_GUARDED_BY(_nodeResourcesMutex);//the resources configured below each node in the Objects tree that has any.
		std::map<Access::ResourcePK, Access::ResourcePK> _enclosing ABSL_GUARDED_BY(_nodeResourcesMutex);//each criteria resource's nearest configured ancestor's, the root's for one with no other.
		std::map<NodeId, Access::ResourcePK> _configured ABSL_GUARDED_BY(_nodeResourcesMutex);//the walk's Base:  the nodeIds resources by the node each names, for CallRights.
		std::set<NodeId> _typeNodes ABSL_GUARDED_BY(_nodeResourcesMutex);//the ObjectTypes, VariableTypes, DataTypes and ReferenceTypes outside namespace 0, for MayBrowse.
		bool _enabled ABSL_GUARDED_BY(_nodeResourcesMutex){};//true once a base resource is enforced; when false the server is unauthorized and every node is fully accessible, but for edits of its history.
		std::atomic<bool> _assigned{};//AssignRights has run (with or without base resources) - TestAdminNode denies until then.
		Access::ResourcePK _rootResourcePK ABSL_GUARDED_BY(_nodeResourcesMutex){};//resource covering the ObjectsFolder root; unmapped nodes inherit it rather than being granted all access.
	};
}