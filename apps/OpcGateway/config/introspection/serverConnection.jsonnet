//Live fields the gateway grafts onto the DB-backed ServerConnection rows (ql/OpcSessionsQLAwait.cpp: ServerCnnctnSessionsQLAwait answers
//`serverConnections{ … opcSessions{count} }`). `extend: true` appends these to the introspected server_connections columns instead of replacing them.
local types = import 'scalars.libsonnet';
local String = types.String, UInt = types.UInt, Boolean = types.Boolean, Json = types.Json, NonNull = types.NonNull, List = types.List, Object = types.Object;
//testConnection( opc, url, kind, driver, certificateUri, … ){ … } (ql/TestConnectionQLAwait.h):  what a test connect answers, every
//field optional, since the row's kind decides which it has.
local testConnection = {
	fields: [
		//a UA row:  the server's description, the channel as the session was opened, and the namespaces.
		{ name: "applicationUri", type: String },
		{ name: "productUri", type: String },
		{ name: "applicationName", type: String },
		{ name: "applicationType", type: String },
		{ name: "gatewayServerUri", type: String },
		{ name: "discoveryProfileUri", type: String },
		{ name: "discoveryUrls", type: List(NonNull(String)) },
		{ name: "securityPolicyUri", type: String },
		{ name: "securityMode", type: String },
		{ name: "namespaces", type: List(Object("Namespace")) },
		//an Open Protocol row:  what MID 0002 answered (Open Protocol Tables 13 to 18), null where its revision carries none.
		{ name: "controllerName", type: String },
		{ name: "supplierCode", type: String }, //revision 2
		{ name: "openProtocolVersion", type: String }, //revision 3, with the two software versions
		{ name: "controllerSoftwareVersion", type: String },
		{ name: "toolSoftwareVersion", type: String },
		{ name: "controllerSerialNumber", type: String }, //revision 4
		{ name: "systemType", type: UInt }, //revision 5:  1 Power Focus 4000, 2 Power MACS 4000, 3 Power Focus 6000, 4 Micro Torque Focus 6000
		{ name: "systemSubtype", type: UInt },
		{ name: "stationId", type: UInt }, //revision 6
		{ name: "stationName", type: String }
	]
};
local serverConnection = {
	extend: true,
	fields: [
		{ name: "connectionStatus", type: { kind: "OBJECT", name: "ConnectionStatus" } },
		{ name: "opcSessions", type: { kind: "OBJECT", name: "OpcSessions" } },
		{ name: "opcConnections", type: { kind: "OBJECT", name: "OpcConnections" } },
		{ name: "rejectedCertificate", type: { kind: "OBJECT", name: "RejectedCertificate" } },
		{ name: "clientCertificate", type: { kind: "OBJECT", name: "ClientCertificate" } },
		{ name: "clientDiagnostics", type: { kind: "OBJECT", name: "ClientDiagnostics" } }
	]
};
//The mutations by their whole names, and updateVariable and updateNode, whose `variable` and `node` are no tables.  A node is
//{ ns, i } or s, g or b in place of i, or its text.
local opc = { name: "opc", type: NonNull(String), description: "The connection's slug" };
local mutations = [
	{ name: "testConnection", description: "Connects with settings not yet saved, and answers what the server says of itself.  Update on serverConnections", type: Object("TestConnection"), args: [
		opc,
		{ name: "url", type: NonNull(String) },
		{ name: "kind", type: String },
		{ name: "driver", type: String, description: "The driver's block, json text" },
		{ name: "certificateUri", type: String },
		{ name: "securityMode", type: String },
		{ name: "securityPolicy", type: String },
		{ name: "locale", type: String },
		{ name: "sessionTimeout", type: UInt, description: "Milliseconds, as the three after it;  null for the gateway's own" },
		{ name: "requestTimeout", type: UInt },
		{ name: "pingInterval", type: UInt },
		{ name: "ttl", type: UInt }
	] },
	//discover( url, servers, requestTimeout ) (ql/DiscoverQLAwait.h):  the servers a discovery url lists, { applicationUri productUri
	//applicationName applicationType gatewayServerUri discoveryProfileUri discoveryUrls }, or the endpoints of a server's url,
	//{ url applicationUri policy mode securityLevel tokenPolicies{ type policy policyId } certificate{ … } }.
	{ name: "discover", description: "FindServers at a url with `servers`, GetEndpoints without.  Update on serverConnections", type: List(Json), args: [
		{ name: "url", type: NonNull(String) },
		{ name: "servers", type: Boolean, description: "The servers the url lists, where the default is its endpoints" },
		{ name: "requestTimeout", type: UInt, description: "Milliseconds, at most 15000" }
	] },
	{ name: "trustServer", description: "Moves the server certificate the connection's verifier rejected into a trusted dir.  Administer on serverConnections", type: Boolean, args: [
		opc,
		{ name: "thumbprint", type: NonNull(String), description: "The rejected certificate's SHA-1, rejectedCertificate's" }
	] },
	//call( opc, object, method, args ){ statusCode inputArgumentResults outputArguments } (ql/CallQLAwait.h).
	{ name: "call", description: "Calls a method of the server's, as the caller's session", type: Json, args: [
		opc,
		{ name: "object", type: NonNull(Json), description: "The object's node" },
		{ name: "method", type: NonNull(Json), description: "The method's node" },
		{ name: "args", type: List(Json), description: "The input arguments, in order" }
	] },
	//refreshConditions( opc, node ){ statusCode } (ql/RefreshConditionsQLAwait.h).
	{ name: "refreshConditions", description: "ConditionRefresh on the caller's events subscription of the node", type: Json, args: [
		opc,
		{ name: "node", type: NonNull(Json), description: "The node its events are subscribed at" }
	] },
	//updateVariable( opc, id, value, indexRange ){ value … } (ql/VariableQLAwait.h):  the node read back, as the selection names it.
	{ name: "updateVariable", description: "Writes a variable's value, as the caller's session", type: Json, args: [
		opc,
		{ name: "id", type: NonNull(Json), description: "The variable's node" },
		{ name: "value", type: NonNull(Json), description: "As the node's DataType reads it" },
		{ name: "indexRange", type: String, description: "A NumericRange's text, \"2:4\" or \"2\"" }
	] },
	//updateNode( opc, id, attributes ){ … } (ql/NodeQLMAwait.h):  the attributes read back, as the selection names them.
	{ name: "updateNode", description: "Writes a node's attributes, as the caller's session", type: Json, args: [
		opc,
		{ name: "id", type: NonNull(Json), description: "The node" },
		{ name: "attributes", type: NonNull(Json), description: "Each attribute by its name:  { description, writeMask, historizing, … }" }
	] }
];
//The queries a server answers, as the caller's session with it (ql/GatewayQLAwait.h), and the gateway's own two.
local ids = { name: "id", type: Json, description: "Required:  the node, or a list of them" };
local nodeArgs = [
	opc,
	{ name: "id", type: Json, description: "The node, or for the plural a list:  this or `path`" },
	{ name: "path", type: String, description: "A browse path from `root`, in place of `id`" },
	{ name: "root", type: String, description: "Objects, the default, or Root" }
];
local queries = [
	//node( opc, id ){ id browseName displayName nodeClass value … path references{…} children{…} properties{…} parents{…} }:  the
	//attributes by their names (async/ReadAwait.cpp), with `... on Variable` and the other classes' fragments.
	{ name: "node", description: "A node's attributes, and its references, children or properties", type: Json, args: nodeArgs },
	{ name: "nodes", description: "Each node's attributes", type: List(Json), args: nodeArgs },
	{ name: "variable", description: "node, by its other name", type: Json, args: nodeArgs },
	{ name: "variables", description: "nodes, by its other name", type: List(Json), args: nodeArgs },
	//{ name typeId binaryEncodingId xmlEncodingId memSize typeKind pointerFree overlayable members{ name padding isArray isOptional type{…} } }.
	{ name: "dataType", description: "A DataType's structure", type: Json, args: [ opc, ids ] },
	{ name: "dataTypes", description: "Each DataType's structure", type: List(Json), args: [ opc, ids ] },
	//{ name inputArguments{ name dataType baseDataType valueRank arrayDimensions description } outputArguments{…} }.
	{ name: "method", description: "A method's arguments", type: Json, args: [ opc, { name: "id", type: NonNull(Json), description: "The method's node, one" } ] },
	//{ applicationUri productUri applicationName applicationType gatewayServerUri discoveryProfileUri discoveryUrls }.
	{ name: "serverDescription", description: "What the server says of itself", type: Json, args: [ opc ] },
	{ name: "namespaces", description: "The server's namespace array", type: List(Object("Namespace")), args: [ opc ] },
	{ name: "securityPolicyUri", description: "The session's security policy", type: String, args: [ opc ] },
	{ name: "securityMode", description: "The session's security mode", type: String, args: [ opc ] },
	//{ connection{ slug } type user{ id … } count }.
	{ name: "opcSessions", description: "The gateway's sessions with its servers, by connection, credential kind and user.  Read on sessions", type: List(Json) },
	//{ url policies{ uri mode } trustedCertDirs rejectedCertDir served( group ){ id nodeId path } sessions{ id type policy mode since user{…} } }.
	{ name: "endpoint", description: "The gateway's own OPC UA server, null where it runs none.  Read on endpoint", type: Json }
];
{
	Mutation: { fields: mutations },
	Query: { fields: queries },
	ServerConnection: serverConnection, //the web client's canonical name (schemaWithEnums("ServerConnection")).
	serverConnections: serverConnection, //the query's name.
	TestConnection: testConnection,
	testConnection: testConnection, //the mutation's name.
	Namespace: { //a namespace of the server's NamespaceArray.
		fields: [
			{ name: "index", type: NonNull(UInt) },
			{ name: "uri", type: NonNull(String) }
		]
	},
	OpcSessions: { //config-only types: no view, so __type(name:...) is answered from here alone.
		fields: [
			{ name: "count", type: NonNull(UInt) }
		]
	},
	OpcConnections: {
		fields: [
			{ name: "count", type: NonNull(UInt) }
		]
	},
	ConnectionStatus: { //Connected|Idle|Error, from the live UAClients and UAClient::ConnectErrors() - `error` carries why the last attempt failed.
		fields: [
			{ name: "name", type: NonNull(String) },
			{ name: "error", type: String }
		]
	},
	RejectedCertificate: { //the server certificate our verifier rejected for this slug (ServerTrust), null when there is none;  trustServer moves its file into a trusted dir
		fields: [
			{ name: "subject", type: NonNull(String) },
			{ name: "issuer", type: NonNull(String) },
			{ name: "notBefore", type: NonNull(String) },
			{ name: "notAfter", type: NonNull(String) },
			{ name: "uri", type: NonNull(String) },
			{ name: "thumbprint", type: NonNull(String) } //the SHA-1, the name of the .der and the argument trustServer takes
		]
	},
	ClientCertificate: { //the gateway's own issued certificate for this connection, the one it presents, null when its file does not exist;  `pem` is the file for the page to download
		fields: [
			{ name: "path", type: NonNull(String) },
			{ name: "subject", type: NonNull(String) },
			{ name: "notBefore", type: NonNull(String) },
			{ name: "notAfter", type: NonNull(String) },
			{ name: "uri", type: NonNull(String) },
			{ name: "pem", type: NonNull(String) }
		]
	},
	ClientDiagnostics: { //the caller's own client of the connection, as it stands (UAClient::ClientDiagnostics, #427), else the lost one a reconnect chain holds, null with neither - the sub-query never connects
		fields: [
			{ name: "connectedSince", type: NonNull(String) }, //when the gateway's client for this connection and credential first had its session, carried over a reconnect
			{ name: "reconnects", type: NonNull(UInt) }, //breaks it came back from
			{ name: "lastBreak", type: String }, //when the last of them was, null for none
			{ name: "sessionAge", type: UInt }, //whole seconds since the session now up was activated, null with none up:  a lost client a reconnect chain holds, or one reconnecting in place
			{ name: "monitoredItems", type: NonNull(UInt) }, //on this client
			{ name: "parkedItems", type: NonNull(UInt) }, //the connection's:  items a lost client left for a reconnect, on no client yet
			{ name: "reconnectWaiting", type: NonNull(Boolean) }, //a reconnect chain of the connection is in its backoff wait
			{ name: "clients", type: NonNull(UInt) } //the connection's open clients, one per credential - opcConnections' count
		]
	}
}