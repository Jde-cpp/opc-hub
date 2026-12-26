// GraphQL introspection for the access schema's Group and User types - the field list and type of each, including the
// fields no table column carries (Group.members, the Identity union; User's certificate fields).  Read by QL::Configure
// from the `ql:` path beside a schema's `meta:` in the args files (libs/ql ql.cpp AddIntrospection) and served to the
// site's __type queries.  `Mutation` holds what the tables' shapes can't say, which __schema{ mutationType } answers after
// the tables' own verbs (libs/ql Introspection.cpp, #429).
local String = { kind:"SCALAR", name:'String' };
local NonNullString = { kind: 'NON_NULL', name:null, ofType:String };
local Id = { kind: 'NON_NULL', name:null, ofType:{kind:"SCALAR", name:"ID"} };
local Attributes = { kind:"SCALAR", name: 'UInt' };
local DateTime = { kind:"SCALAR",name:'DateTime' };
local NonNullDateTime = { kind:'NON_NULL',name:null, ofType: DateTime };
local Json = { kind:"SCALAR", name:'Json' };
local NonNullJson = { kind:'NON_NULL', name:null, ofType: Json };
// addRole and removeRole (RoleMAwait):  `roles` has procs and no map, so the engine has no add or remove for it.  The role by
// its id or its slug, and one of `role`, the member roles, or `permissionRight`, a grant.  Answers the rows written, a
// grant's add its { permissionRight:{ id } }.
local roleArgs = [
	{ name: 'id', type: {kind:"SCALAR", name:"ID"}, description: "The role, or its slug" },
	{ name: 'slug', type: String, description: "The role, in place of its id" },
	{ name: 'role', type: Json, description: "The member roles:  { id } or { slug }, one or a list" },
	{ name: 'permissionRight', type: Json, description: "A grant:  { allowed, denied, resource:{ id } } or resource:{ slug, schemaName, criteria, name }, a remove's { id }" }
];
{
	Group:{
		fields: [
				{ name: 'id', type: Id },
				{ name: 'name', type: NonNullString },
				{ name: 'attributes',type: Attributes },
				{ name: 'created', type: NonNullDateTime },
				{ name: 'updated', type: DateTime },
				{ name: 'deleted', type:DateTime },
				{ name: 'slug',  type:String },
				{ name: 'description', type: String },
				{ name: 'provider', type: {kind:"ENUM", name:'Provider'} },
				{ name: 'members', type: {name: null, kind: "LIST", ofType: {name: "Identity", kind: "UNION"}} }
		]},
	User:{
		fields: [
				{ name: 'id', type: Id },
				{ name: 'name', type: NonNullString },
				{ name: 'provider', type: {kind:"ENUM", name:'Provider'} },
				{ name: 'slug',  type: NonNullString },
				{ name: 'attributes',type: Attributes },
				{ name: 'created', type: NonNullDateTime },
				{ name: 'updated', type: DateTime },
				{ name: 'deleted', type:DateTime },
				{ name: 'description', type: String },
				{ name: 'email', type: String },
				{ name: 'loginName', type: String },
				{ name: 'modulus', type: String },
				{ name: 'exponent', type: Attributes },
				{ name: 'issuer', type: String },
				{ name: 'subjectAlt', type: String },
				{ name: 'distinguished', type: String },
				{ name: 'expiration', type: DateTime },
				{ name: 'fingerprint', type: String }
		]},
	//userRights, groupRights and resourceRights (IdentityRightsAwait, ResourceRightsAwait), over no table.
	Query:{
		fields: [
				{ name: 'userRights', description: "A user's rights by resource, each with the grants it comes from.  The caller's own, or with Read on acl anyone's", type: { kind:"LIST", name:null, ofType:Json }, args: [
					{ name: 'id', type: { kind:"SCALAR", name:'ID' }, description: "The user;  the caller where none is sent" }
				] },
				{ name: 'groupRights', description: "A group's rights by resource.  Read on acl", type: { kind:"LIST", name:null, ofType:Json }, args: [
					{ name: 'id', type: { kind:"NON_NULL", name:null, ofType:{ kind:"SCALAR", name:'ID' } }, description: "The group" }
				] },
				{ name: 'resourceRights', description: "A resource's rights by role, group and user.  Read on acl", type: Json, args: [
					{ name: 'id', type: { kind:"NON_NULL", name:null, ofType:{ kind:"SCALAR", name:'ID' } }, description: "The resource" }
				] }
		]},
	Mutation:{
		fields: [
				{ name: 'addRole', description: "Adds member roles to a role, or a grant", type: Json, args: roleArgs },
				{ name: 'removeRole', description: "Removes member roles from a role, or a grant", type: Json, args: roleArgs },
				//acl and profiles are keyed by two columns, so the engine has no stock purge or update for them.  AclQLAwait's create and
				//purge, neither of which reads acl's columns, and ProfileAwait's update, keyed on the caller and the url.
				{ name: 'createAc', description: "Gives a user or a group a grant or a role.  Administer of the grant's resource, or of roles.  A grant answers its { permissionRight:{ id } }", type: Json, args: [
					{ name: 'identity', type: NonNullJson, description: "The user or group:  { id }" },
					{ name: 'permissionRight', type: Json, description: "A grant:  { allowed, denied, resource:{ id } } or resource:{ slug, schemaName, criteria }, the rights as numbers" },
					{ name: 'role', type: Json, description: "A role, in place of permissionRight:  { id }" }
				] },
				{ name: 'purgeAc', description: "Takes a grant or a role from a user or a group.  Administer of the grant's resource, or of roles", type: Json, args: [
					{ name: 'identity', type: NonNullJson, description: "The user or group:  { id }" },
					{ name: 'permissionRight', type: Json, description: "The grant:  { id }" },
					{ name: 'role', type: Json, description: "The role, in place of permissionRight:  { id }" }
				] },
				{ name: 'updateProfile', description: "Writes one of the caller's profiles, made where there is none", type: Json, args: [
					{ name: 'url', type: NonNullString, description: "The profile's key" },
					{ name: 'value', type: String, description: "What it holds;  null, or left out, deletes it" }
				] }
		]}
}