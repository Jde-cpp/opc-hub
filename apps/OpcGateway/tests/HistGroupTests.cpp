//Historian 5b (#223):  the gateway's groups and templates (spec *Collection*, *Templates*) - the four tables, each edit's
//live side (HistGroupMAwait), the collector's items on a client of its own, and resolveHistory - against the embedded
//OpcServer's pumps nodeset:  pump1 to pump4 under the Objects folder, each with a status and a motorRpm, in urn:jde:pumps.
#include <jde/fwk/co/BlockAwait.h>
#include <jde/opc/UAException.h>
#include "utils/HistGroupFixture.h"
#include "../src/async/ConnectAwait.h"
#include "../src/async/Subscriptions.h"
#include "utils/Subscribing.h"
#define let const auto

namespace Jde::Opc::Gateway::Tests{
	//HistGroupFixture's groups as the tables hold them:  templates, members and rows, and the histGroupNodes resource.  Its
	//CreateGroup, Purge and Ex shadow the fixture's:  a group from a template and a root, a purge by table, a node as an ExNodeId.
	struct HistGroupTests : HistGroupFixture{
	protected:
		Ω Rows( sv ql, jobject vars={} )ε->jarray{ return QL().QuerySync<jarray>( string{ql}, move(vars), User() ); }
		//The spellings the columns hold:  a node by its namespace URI, and a one-segment path from the group's root.
		Ω Column( UA_UInt32 i )ι->string{ return serialize( HistGroupFixture::Ex(i) ); }
		Ω Ex( UA_UInt32 i )ι->ExNodeId{ return ExNodeId{ HistGroupFixture::Ex(i) }; }
		Ω Path( sv name )ι->string{ return serialize( jarray{ jobject{{"nsu", PumpsUri}, {"name", name}} } ); }
		Ω CreateTemplate( sv slug )ε->uint32{ return Id( Mutate("createHistTemplate( name:$name, slug:$slug ){ id }", {{"name", Ƒ("Template {}", slug)}, {"slug", slug}}) ); }
		Ω CreateMember( uint32 templateId, sv name, jobject thresholds={} )ε->uint32{
			string ql{ "createHistTemplateNode( histTemplateId:$t, path:$path" };
			jobject vars{ {"t", templateId}, {"path", Path(name)} };
			for( let& [key,value] : thresholds ){
				ql += Ƒ( ", {}:${}", key, key );
				vars[key] = value;
			}
			return Id( Mutate(ql+" ){ id }", move(vars)) );
		}
		Ω CreateGroup( sv slug, optional<uint32> templateId, optional<UA_UInt32> root, jobject thresholds={} )ε->jvalue{
			string ql{ "createHistGroup( name:$name, slug:$slug, serverConnectionId:$connection, histTemplateId:$template, root:$root" };
			jobject vars{ {"name", Ƒ("Group {}", slug)}, {"slug", slug}, {"connection", _connection}, {"template", templateId ? jvalue{*templateId} : jvalue{}}, {"root", root ? jvalue{Column(*root)} : jvalue{}} };
			for( let& [key,value] : thresholds ){
				ql += Ƒ( ", {}:${}", key, key );
				vars[key] = value;
			}
			return Mutate( ql+" ){ id guid }", move(vars) );
		}
		Ω GroupNodes( uint32 group )ε->jarray{ return Rows( "histGroupNodes( histGroupId:$group ){ id node histTemplateNodeId minTimeInterval }", {{"group", group}} ); }
		//The row of the group that holds `node`, as the tables spell it.
		Ω Row( uint32 group, UA_UInt32 node )ε->optional<jobject>{
			for( let& row : GroupNodes(group) ){
				if( Json::AsSV(row.as_object(), "node")==Column(node) )
					return row.as_object();
			}
			return nullopt;
		}
		Ω Purge( sv table, uint32 id )ι->void{
			try{
				Mutate( Ƒ("purge{}( id:$id )", table), {{"id", id}} );
			}
			catch( const std::exception& e ){
				WARNT( ELogTags::Test, "purge{}({}):  {}", table, id, e.what() );
			}
		}
		//histGroupNodes enforced, as an admin may set it, with the suite's user granted nothing on it, until the cleanup returned runs
		//or is invoked.  `deleted` is the enforcement switch, so restore = enforce, as BrowseTests'
		//EnforcedConnectionResourceRefusesAnUngrantedSession has it.  Each way waits for the gateway's authorizer, which hears of the
		//change after the mutation returns:  what follows is judged under it, the test's purges and the next suite's writes included.
		Ω EnforceGroupNodes()ε{
			EnforceResource( "gateway", "histGroupNodes", true );
			return absl::Cleanup{ []{ try{ EnforceResource( "gateway", "histGroupNodes", false ); }catch( const std::exception& e ){ ADD_FAILURE() << "histGroupNodes wasn't opened again:  " << e.what(); } } };
		}
		Ŧ Records( const sp<HistGroupHost>& host )ε->vector<T>{
			vector<T> y;
			for( auto& record : host->Group()->Buffer() ){
				if( auto p = std::get_if<T>(&record); p )
					y.push_back( move(*p) );
			}
			return y;
		}
	};

	//A template applied to a root:  each member resolves to a hist_group_nodes row and a member of the library's group, with
	//a NodeAdded by the caller, its thresholds from the member then the group, and an item on the collector's client.  A path
	//that leads nowhere is left out, and resolveHistory says so for it and Good for the rest.
	TEST_F( HistGroupTests, TemplateResolvesIntoGroup ){
		let templateId = CreateTemplate( "pump-template" );
		absl::Cleanup purgeTemplate = [=]{ Purge( "HistTemplate", templateId ); };
		let rpmMember = CreateMember( templateId, "motorRpm", {{"minTimeInterval", 1000}} );
		let statusMember = CreateMember( templateId, "status" );
		let missingMember = CreateMember( templateId, "noSuchNode" );

		let itemsBefore = Items();
		let created = CreateGroup( "pump1", templateId, Pump1, {{"maxTimeInterval", 60000}} );
		let groupId = Id( created );
		absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
		let guid = Json::AsString( Json::AsObject(created), "guid" );
		EXPECT_EQ( guid.size(), 36u ) << guid;
		let byGuid = Rows( "histGroups( guid:$guid ){ id guid }", {{"guid", guid}} );//a Guid column:  its text filters, and selects back the same.
		ASSERT_EQ( byGuid.size(), 1u ) << serialize( byGuid );
		EXPECT_EQ( Json::AsNumber<uint32>(byGuid[0].as_object(), "id"), groupId );
		EXPECT_EQ( Json::AsSV(byGuid[0].as_object(), "guid"), guid );

		let rpm = Row( groupId, Rpm1 ), status = Row( groupId, Status1 );
		ASSERT_TRUE( rpm && status ) << serialize( GroupNodes(groupId) );
		EXPECT_EQ( GroupNodes(groupId).size(), 2u ) << "the path that leads nowhere was left out";
		EXPECT_EQ( Json::AsNumber<uint32>(*rpm, "histTemplateNodeId"), rpmMember );
		EXPECT_EQ( Json::AsNumber<uint32>(*status, "histTemplateNodeId"), statusMember );
		let rpmIndex = Id( *rpm ), statusIndex = Id( *status );

		auto host = HistHost::Instance().Find( groupId );
		ASSERT_TRUE( host );
		EXPECT_EQ( host->Guid(), guid );
		EXPECT_EQ( host->Members().size(), 2u );
		EXPECT_EQ( host->Group()->Find(Ex(Rpm1)), rpmIndex ) << "the row id is the node's index";
		EXPECT_EQ( host->Group()->Find(Ex(Status1)), statusIndex );
		EXPECT_EQ( host->FindThresholds(rpmIndex)->MinTimeInterval, 1s ) << "the member's";
		EXPECT_EQ( host->FindThresholds(rpmIndex)->MaxTimeInterval, 1min ) << "the group's";
		EXPECT_EQ( host->FindThresholds(statusIndex)->MinTimeInterval, Duration::zero() ) << "the default";
		EXPECT_EQ( host->FindThresholds(statusIndex)->MaxTimeInterval, 1min );
		let added = Records<Opc::Hist::NodeAdded>( host );
		ASSERT_EQ( added.size(), 2u );
		for( let& record : added ){
			ASSERT_TRUE( record.By ) << "a caller's change carries a writer";
			EXPECT_EQ( record.By->IdentityId, User() );
			EXPECT_EQ( record.By->UserName, AppClient()->Acl()->UserName(User()) );
		}
		ASSERT_NO_THROW( WaitSubscribed(host, 2) );
		auto collector = Collector();
		ASSERT_TRUE( collector ) << "the collector connects under its own credential";
		EXPECT_TRUE( collector->Credential().IsCollector() );
		EXPECT_EQ( Items(), itemsBefore+2 );

		let resolved = Mutate( "resolveHistory( group:$group ){ nodes{ templateNode path node status } }", {{"group", groupId}} );
		let& nodes = Json::AsArray( Json::AsObject(resolved), "nodes" );
		ASSERT_EQ( nodes.size(), 3u ) << serialize( resolved );
		for( let& j : nodes ){
			let& node = j.as_object();
			let member = Json::AsNumber<uint32>( node, "templateNode" );
			let statusCode = Json::AsNumber<StatusCode>( node, "status" );
			if( member==missingMember ){
				EXPECT_EQ( statusCode, UA_STATUSCODE_BADNOMATCH ) << serialize( node );
				EXPECT_TRUE( node.at("node").is_null() );
				EXPECT_EQ( Json::AsSV(node, "path"), Path("noSuchNode") );
			}
			else{
				EXPECT_EQ( statusCode, UA_STATUSCODE_GOOD ) << serialize( node );
				EXPECT_EQ( ExNodeId{node.at("node")}, Ex(member==rpmMember ? Rpm1 : Status1) );
			}
		}
		EXPECT_EQ( GroupNodes(groupId).size(), 2u ) << "resolveHistory adds nothing a row already holds";
		EXPECT_THROW( Mutate("purgeHistTemplate( id:$id )", {{"id", templateId}}), std::exception ) << "a template a group uses stays";

		Mutate( "purgeHistGroup( id:$id )", {{"id", groupId}} );
		std::move( purgeGroup ).Cancel();
		EXPECT_TRUE( GroupNodes(groupId).empty() ) << "a purge takes the group's rows";
		EXPECT_FALSE( HistHost::Instance().Find(groupId) );
		EXPECT_FALSE( HistHost::Instance().Historian()->FindGroup(guid) );
		ASSERT_NO_THROW( WaitItems(itemsBefore) ) << "the items went with the group";

		Mutate( "purgeHistTemplate( id:$id )", {{"id", templateId}} );
		std::move( purgeTemplate ).Cancel();
		EXPECT_TRUE( Rows("histTemplateNodes( histTemplateId:$t ){ id }", {{"t", templateId}}).empty() ) << "a purge takes the template's members";
	}

	//A purge takes the group's own access row and the grants on it (#357), through the AppServer:  keyed by the guid no later group
	//takes, and nothing else would ever purge them - the Resources page lists no criteria row.  The gateway's authorizer isn't told,
	//resource purges aren't subscribed, which costs nothing:  no gate asks for the guid again.
	TEST_F( HistGroupTests, APurgeTakesTheGroupsAccessRow ){
		let created = CreateGroup( "purged-access", nullopt, nullopt );
		let groupId = Id( created );
		absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
		let guid = Json::AsString( Json::AsObject(created), "guid" );
		auto reopen = EnforcedHistGroups();
		ScopeHistGroup( groupId, Access::ERights::Read );
		let app = AppClient();
		let resources = [&]{ return app->QuerySync<jarray>( "resources( schemaName:\"gateway\", slug:\"histGroups\", criteria:$criteria ){ id }", {{"criteria", guid}} ); };
		let rows = resources();
		ASSERT_EQ( rows.size(), 1u ) << serialize( rows );
		let resourceId = Id( rows[0] );
		let grants = [&]{ return app->QuerySync<jarray>( "permissionRights( resourceId:$id ){ id }", {{"id", resourceId}} ); };
		ASSERT_FALSE( grants().empty() ) << "ScopeHistGroup grants the suite's user";

		Mutate( "purgeHistGroup( id:$id )", {{"id", groupId}} );
		std::move( purgeGroup ).Cancel();
		EXPECT_TRUE( Rows("histGroups( id:$id ){ id }", {{"id", groupId}}).empty() );
		EXPECT_TRUE( resources().empty() ) << "the group's access row went with it";
		EXPECT_TRUE( grants().empty() ) << "and the grants on it";
	}
	//The access row goes after the group, best effort:  a refusal - here an enforced histGroupNodes, a `gateway` root the gateway's
	//login doesn't administer - or an AppServer out of reach used to fail the group's purge.  The row stays, inert:  no later group
	//takes its guid (#357 review #2).
	TEST_F( HistGroupTests, ARefusedAccessPurgeStillPurgesTheGroup ){
		let created = CreateGroup( "refused-access", nullopt, nullopt );
		let groupId = Id( created );
		absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
		let guid = Json::AsString( Json::AsObject(created), "guid" );
		auto reopen = EnforcedHistGroups();
		ScopeHistGroup( groupId, Access::ERights::Read );
		let app = AppClient();
		absl::Cleanup purgeRow = [&]{//once histGroupNodes is open again, the gateway's login administers the schema.
			try{ app->QuerySync<jvalue>( "purgeResource( schemaName:\"gateway\", slug:\"histGroups\", criteria:$criteria )", {{"criteria", guid}} ); }
			catch( const std::exception& e ){ WARNT( ELogTags::Test, "group {}'s access row:  {}", groupId, e.what() ); }
		};
		{
			auto open = EnforceGroupNodes();
			Mutate( "purgeHistGroup( id:$id )", {{"id", groupId}} );
		}
		std::move( purgeGroup ).Cancel();
		EXPECT_TRUE( Rows("histGroups( id:$id ){ id }", {{"id", groupId}}).empty() );
		EXPECT_EQ( app->QuerySync<jarray>("resources( schemaName:\"gateway\", slug:\"histGroups\", criteria:$criteria ){ id }", {{"criteria", guid}}).size(), 1u ) << "the access row stays";
	}

	//A member whose create fails answers its own status, and the group's create succeeds without it:  the failure used to fail
	//the create whose hist_groups row was already written (historian-groups-templates #5).  The group's id comes by its slug, so
	//the row is purged either way;  the second is the create's failure, if any.
	Ω tryCreateGroup( sv slug, uint32 templateId, UA_UInt32 root, ServerCnnctnPK connection )ε->tuple<uint32,optional<string>>{
		optional<string> failure;
		try{
			BlockAwait( QL::QLAwait<jvalue>{"createHistGroup( name:$name, slug:$slug, serverConnectionId:$connection, histTemplateId:$template, root:$root ){ id }",
				{{"name", Ƒ("Group {}", slug)}, {"slug", slug}, {"connection", connection}, {"template", templateId}, {"root", serialize(jobject{{"nsu", PumpsUri}, {"i", root}})}}, AppClient()->UserPK(), QLPtr()} );
		}
		catch( const std::exception& e ){
			failure = e.what();
		}
		let rows = QL().QuerySync<jarray>( "histGroups( slug:$slug ){ id }", {{"slug", slug}}, UserPK{UserPK::System} );
		THROW_IF( rows.size()!=1, "'{}' has {} hist_groups rows:  {}", slug, rows.size(), failure.value_or("") );
		return { Json::AsNumber<uint32>(rows[0].as_object(), "id"), move(failure) };
	}
	//The one member's answer:  its status, and the group that holds its node where that is why.
	Ω memberResolved( uint32 groupId )ε->jobject{
		let resolved = BlockAwait( QL::QLAwait<jvalue>{"resolveHistory( group:$group ){ nodes{ status holder{ id name } } }", {{"group", groupId}}, AppClient()->UserPK(), QLPtr()} );
		let& nodes = Json::AsArray( Json::AsObject(resolved), "nodes" );
		THROW_IF( nodes.size()!=1, "{} members answered, not 1:  {}", nodes.size(), serialize(resolved) );
		return nodes[0].as_object();
	}
	Ω memberStatus( uint32 groupId )ε->StatusCode{ return Json::AsNumber<StatusCode>( memberResolved(groupId), "status" ); }
	//Refused:  histGroupNodes enforced and histGroups not, as an admin may set them, and the suite's user granted nothing on either.
	TEST_F( HistGroupTests, ARefusedMemberIsItsStatus ){
		let templateId = CreateTemplate( "refused-template" );
		absl::Cleanup purgeTemplate = [=]{ Purge( "HistTemplate", templateId ); };
		CreateMember( templateId, "motorRpm" );
		auto open = EnforceGroupNodes();

		let [groupId, failure] = tryCreateGroup( "refused", templateId, Pump1, _connection );
		absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
		EXPECT_FALSE( failure ) << "the member's refusal failed the group's create:  " << failure.value_or( "" );
		EXPECT_EQ( memberStatus(groupId), UA_STATUSCODE_BADUSERACCESSDENIED );
		std::move( open ).Invoke();
		EXPECT_TRUE( GroupNodes(groupId).empty() );
	}
	//A duplicate:  the member resolves to a node another group already holds.
	TEST_F( HistGroupTests, AMemberAnotherGroupHoldsIsNodeIdExists ){
		let itemsBefore = Items();
		{
			let holderId = Id( CreateGroup("holder", nullopt, nullopt) );
			absl::Cleanup purgeHolder = [=]{ Purge( "HistGroup", holderId ); };
			Mutate( "createHistGroupNode( histGroupId:$g, node:$node ){ id }", {{"g", holderId}, {"node", Column(Rpm3)}} );
			let templateId = CreateTemplate( "held-template" );
			absl::Cleanup purgeTemplate = [=]{ Purge( "HistTemplate", templateId ); };
			CreateMember( templateId, "motorRpm" );

			let [groupId, failure] = tryCreateGroup( "held", templateId, Pump3, _connection );
			absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
			EXPECT_FALSE( failure ) << "the held node failed the group's create:  " << failure.value_or( "" );
			EXPECT_TRUE( GroupNodes(groupId).empty() );
			let member = memberResolved( groupId );
			EXPECT_EQ( Json::AsNumber<StatusCode>(member, "status"), UA_STATUSCODE_BADNODEIDEXISTS );
			let holder = member.if_contains( "holder" ) ? member.at( "holder" ).if_object() : nullptr;//#337:  the answer names the group that holds the node.
			ASSERT_TRUE( holder ) << serialize( member );
			EXPECT_EQ( Json::AsNumber<uint32>(*holder, "id"), holderId );
			EXPECT_EQ( Json::AsSV(*holder, "name"), "Group holder" );
			try{
				Mutate( "createHistGroupNode( histGroupId:$g, node:$node ){ id }", {{"g", groupId}, {"node", Column(Rpm3)}} );
				ADD_FAILURE() << "a node another group holds";
			}
			catch( const std::exception& e ){
				EXPECT_NE( string{e.what()}.find("already in group 'Group holder'"), string::npos ) << e.what();
			}

			//historian-group-template-admin #3:  a group the caller may not read is named to them nowhere - its own resource enforced and
			//granted nothing, under the root enforced and granted everything, which the held group inherits.  The answer keeps its id,
			//and the refusal says it by id.
			auto reopen = EnforcedHistGroups();
			ScopeHistGroup( holderId, Access::ERights::None );
			absl::Cleanup unscope = [=]{//before the purges, which the holder's resource would refuse
				try{ UnscopeHistGroup( holderId ); }catch( const std::exception& e ){ ADD_FAILURE() << "the holder's resource wasn't deleted:  " << e.what(); }
			};
			let unnamed = memberResolved( groupId );
			EXPECT_EQ( Json::AsNumber<StatusCode>(unnamed, "status"), UA_STATUSCODE_BADNODEIDEXISTS );
			let ref = unnamed.if_contains( "holder" ) ? unnamed.at( "holder" ).if_object() : nullptr;
			ASSERT_TRUE( ref ) << serialize( unnamed );
			EXPECT_EQ( Json::AsNumber<uint32>(*ref, "id"), holderId );
			EXPECT_TRUE( ref->contains("name") && ref->at("name").is_null() ) << serialize( unnamed );
			try{
				Mutate( "createHistGroupNode( histGroupId:$g, node:$node ){ id }", {{"g", groupId}, {"node", Column(Rpm3)}} );
				ADD_FAILURE() << "a node another group holds";
			}
			catch( const std::exception& e ){
				let what = string{ e.what() };
				EXPECT_NE( what.find(Ƒ("already in group {} on this connection", holderId)), string::npos ) << what;
				EXPECT_EQ( what.find("Group holder"), string::npos ) << what;
			}
		}
		ASSERT_NO_THROW( WaitItems(itemsBefore) ) << "the holder's item, which the next test would count";
	}

	//A member whose node this group holds already, added by hand before the template had the member:  the answer names this group,
	//from its own row (historian-group-template-admin #7).  Adding the node by hand again is refused as this group's, once the
	//insert has hit the index (#6).
	TEST_F( HistGroupTests, AMemberThisGroupHoldsNamesIt ){
		let itemsBefore = Items();
		{
			let templateId = CreateTemplate( "self-template" );
			absl::Cleanup purgeTemplate = [=]{ Purge( "HistTemplate", templateId ); };
			let [groupId, failure] = tryCreateGroup( "self", templateId, Pump3, _connection );
			absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
			ASSERT_FALSE( failure ) << failure.value_or( "" );
			Mutate( "createHistGroupNode( histGroupId:$g, node:$node ){ id }", {{"g", groupId}, {"node", Column(Rpm3)}} );
			CreateMember( templateId, "motorRpm" );
			let member = memberResolved( groupId );
			EXPECT_EQ( Json::AsNumber<StatusCode>(member, "status"), UA_STATUSCODE_BADNODEIDEXISTS );
			let holder = member.if_contains( "holder" ) ? member.at( "holder" ).if_object() : nullptr;
			ASSERT_TRUE( holder ) << serialize( member );
			EXPECT_EQ( Json::AsNumber<uint32>(*holder, "id"), groupId );
			EXPECT_EQ( Json::AsSV(*holder, "name"), "Group self" );
			try{
				Mutate( "createHistGroupNode( histGroupId:$g, node:$node ){ id }", {{"g", groupId}, {"node", Column(Rpm3)}} );
				ADD_FAILURE() << "a node the group holds";
			}
			catch( const std::exception& e ){
				EXPECT_NE( string{e.what()}.find(Ƒ("is already in this group, 'Group self' ({}), as an ad hoc node", groupId)), string::npos ) << e.what();
			}
		}
		ASSERT_NO_THROW( WaitItems(itemsBefore) ) << "the node's item, which the next test would count";
	}

	//historian-groups-templates #10:  every Conflict was answered as another group's.  Two resolves of one group at once both ask
	//for a pending member, and the second's insert hits the unique index on the row the first just made:  the member resolved,
	//and both answer Good.  The member is left pending as ARefusedMemberIsItsStatus leaves it.
	TEST_F( HistGroupTests, ConcurrentResolvesAreBothGood ){
		ASSERT_NO_THROW( WaitItems(0) ) << "an earlier test's items are still going";
		{
			let templateId = CreateTemplate( "concurrent-template" );
			absl::Cleanup purgeTemplate = [=]{ Purge( "HistTemplate", templateId ); };
			CreateMember( templateId, "motorRpm" );
			auto open = EnforceGroupNodes();
			let [groupId, failure] = tryCreateGroup( "concurrent", templateId, Pump2, _connection );
			absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
			ASSERT_FALSE( failure ) << failure.value_or( "" );
			std::move( open ).Invoke();
			ASSERT_TRUE( GroupNodes(groupId).empty() ) << "the member isn't pending";

			std::array<StatusCode,2> statuses{};
			std::array<string,2> errors;
			{
				auto resolve = [&]( uint i ){
					try{
						statuses[i] = memberStatus( groupId );
					}
					catch( const std::exception& e ){
						errors[i] = e.what();
					}
				};
				std::jthread a{ resolve, 0 }, b{ resolve, 1 };
			}
			for( uint i=0; i<2; ++i ){
				EXPECT_TRUE( errors[i].empty() ) << errors[i];
				EXPECT_EQ( statuses[i], UA_STATUSCODE_GOOD ) << "resolve " << i;
			}
			EXPECT_EQ( GroupNodes(groupId).size(), 1u );
			ASSERT_NO_THROW( WaitSubscribed(HistHost::Instance().Find(groupId), 1) ) << "its item, before the purge, so the wait below sees it go";
		}
		ASSERT_NO_THROW( WaitItems(0) );
	}

	//A group with no template is an ad hoc node list:  a node given by the server's namespace index is stored by its URI, joins
	//with a NodeAdded, takes its own item, keeps its thresholds through an edit, which reaches its item in place, and leaves by
	//purge with a NodeRemoved, freeing the (connection, node) index.  A second group on the connection can't hold it meanwhile.
	TEST_F( HistGroupTests, AdHocNodeJoinsAndLeaves ){
		let itemsBefore = Items();
		let groupId = Id( CreateGroup("pump2-adhoc", nullopt, nullopt) );
		absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
		auto host = HistHost::Instance().Find( groupId );
		ASSERT_TRUE( host );
		EXPECT_TRUE( host->Members().empty() );

		let nodeId = Id( Mutate("createHistGroupNode( histGroupId:$g, node:$node, minTimeInterval:500 ){ id }", {{"g", groupId}, {"node", jobject{{"ns", _ns}, {"i", Rpm2}}}}) );
		auto rows = GroupNodes( groupId );
		ASSERT_EQ( rows.size(), 1u );
		EXPECT_EQ( Json::AsSV(rows[0].as_object(), "node"), Column(Rpm2) ) << "spelled by URI, not the index the caller gave";
		EXPECT_EQ( host->Members().size(), 1u );
		EXPECT_EQ( host->FindThresholds(nodeId)->MinTimeInterval, 500ms );
		EXPECT_EQ( Records<Opc::Hist::NodeAdded>(host).size(), 1u );
		ASSERT_NO_THROW( WaitSubscribed(host, 1) );
		EXPECT_EQ( Items(), itemsBefore+1 );

		Mutate( "updateHistGroupNode( id:$id, minTimeInterval:250 )", {{"id", nodeId}} );
		EXPECT_EQ( host->FindThresholds(nodeId)->MinTimeInterval, 250ms );
		EXPECT_EQ( host->Group()->FindThresholds(nodeId)->MinTimeInterval, 250ms );
		EXPECT_THROW( Mutate("updateHistGroupNode( id:$id, node:$node )", {{"id", nodeId}, {"node", Column(Rpm4)}}), std::exception ) << "a node's node never changes";
		EXPECT_THROW( Mutate("createHistGroupNode( histGroupId:$g, node:$node, exceptionDeviation:-1 ){ id }", {{"g", groupId}, {"node", Column(Rpm4)}}), std::exception ) << "a threshold the library would refuse";
		//historian-threshold-overrides #3:  an infinite deviation passed Check, so the row held it before the library refused it.
		EXPECT_THROW( Mutate("updateHistGroupNode( id:$id, exceptionDeviation:$d )", {{"id", nodeId}, {"d", std::numeric_limits<double>::infinity()}}), std::exception );
		for( let& row : Rows("histGroupNodes( histGroupId:$g ){ id exceptionDeviation }", {{"g", groupId}}) ){
			if( Json::AsNumber<uint32>(row.as_object(), "id")==nodeId )
				EXPECT_TRUE( row.as_object().at("exceptionDeviation").is_null() ) << "refused before the row:  " << serialize( row );
		}
		EXPECT_THROW( Mutate("createHistGroupNode( histGroupId:$g, node:$node ){ id }", {{"g", groupId}, {"node", "not a node"}}), std::exception );

		let twinId = Id( CreateGroup("pump2-twin", nullopt, nullopt) );
		absl::Cleanup purgeTwin = [=]{ Purge( "HistGroup", twinId ); };
		try{//#337:  the refusal is a Conflict that names the group holding the node, not the database's word for the index.
			Mutate( "createHistGroupNode( histGroupId:$g, node:$node ){ id }", {{"g", twinId}, {"node", Column(Rpm2)}} );
			ADD_FAILURE() << "a node belongs to at most one group per server";
		}
		catch( const Exception& e ){
			EXPECT_EQ( e.HttpStatus(), EHttpStatus::Conflict ) << e.what();
			EXPECT_NE( string{e.what()}.find(Ƒ("group 'Group pump2-adhoc' ({})", groupId)), string::npos ) << e.what();
		}
		EXPECT_TRUE( GroupNodes(twinId).empty() );
		try{//the same node again in its own group names the group and the row that holds it.
			Mutate( "createHistGroupNode( histGroupId:$g, node:$node ){ id }", {{"g", groupId}, {"node", Column(Rpm2)}} );
			ADD_FAILURE() << "a node joins a group once";
		}
		catch( const Exception& e ){
			EXPECT_EQ( e.HttpStatus(), EHttpStatus::Conflict ) << e.what();
			EXPECT_NE( string{e.what()}.find(Ƒ("an ad hoc node (row {})", nodeId)), string::npos ) << e.what();
		}

		Mutate( "purgeHistGroupNode( id:$id )", {{"id", nodeId}} );
		EXPECT_TRUE( GroupNodes(groupId).empty() );
		EXPECT_TRUE( host->Members().empty() );
		let removed = Records<Opc::Hist::NodeRemoved>( host );
		ASSERT_EQ( removed.size(), 1u );
		EXPECT_EQ( removed[0].Index, nodeId );
		ASSERT_TRUE( removed[0].By );
		EXPECT_EQ( removed[0].By->IdentityId, User() );
		ASSERT_NO_THROW( WaitItems(itemsBefore) );

		let rejoined = Id( Mutate("createHistGroupNode( histGroupId:$g, node:$node ){ id }", {{"g", twinId}, {"node", Column(Rpm2)}}) );
		EXPECT_GT( rejoined, nodeId ) << "a rejoin is a new row, and so a new node_index";
		EXPECT_EQ( HistHost::Instance().Find(twinId)->Group()->Find(Ex(Rpm2)), rejoined );
	}

	//historian-groups-templates #7:  a threshold edit while the node's create is out.  The create had asked for the old
	//parameters, and the edit skipped the modify because the node wasn't Subscribed yet, so the item kept the old sampling.
	//The pass takes the node and submits its create in one turn of the collector's strand - DataChangeAwait's PostUA dispatches
	//inline there - so a strand task that finds the node taken holds the strand behind the create, and its answer waits.
	namespace{
		struct Joiner final : IDataChange{
			α SendDataChange( const ServerCnnctnNK&, const NodeId&, const Value&, const ITypes* )ι->void override{}
			α to_string()Ι->string override{ return "HistGroupTests.Joiner"; }
		};
	}
	enum class EHold{ Waiting, Holding, Unstaged };
	//Unstaged:  the node was taken with no subscription to create on, so the create waits on one and isn't out yet.  The host is
	//looked up each turn, since a restore makes a new one.  No sleep between turns:  each re-post queues right behind the
	//turn that takes the node, ahead of the run_iterate that would read its create's answer.
	Ω holdOnceTaken( sp<UAClient> client, HistGroupPK groupId, NodeId node, double sampling, sp<std::atomic<EHold>> state, steady_clock::time_point until )ι->void{
		client->PostStrand( [=]()mutable{
			if( auto host = HistHost::Instance().Find(groupId); host && host->ItemParameters(client->Slug(), node, client->PublishingInterval()).SamplingInterval==sampling ){
				if( !client->CreatedSubscriptionResponse() )
					*state = EHold::Unstaged;
				else{
					*state = EHold::Holding;
					std::this_thread::sleep_for( 700ms );
				}
			}
			else if( steady_clock::now()<until )
				holdOnceTaken( move(client), groupId, move(node), sampling, move(state), until );
		});
	}
	TEST_F( HistGroupTests, AnEditDuringTheCreateReachesTheItem ){
		auto collector = BlockAwait( ConnectAwait{string{OpcServerSlug}, HistHost::Instance().Collector(OpcServerSlug)} );
		//No group holds an item now, so an earlier test's last delete pass, which drops the subscription with its last item, is done;
		//then a subscription for the pass to find, so it takes the node and submits the create in one turn.
		ASSERT_NO_THROW( WaitItems(0) ) << "an earlier test's items are still going";
		ASSERT_NO_THROW( BlockAwait(SubscribeAwait{collector}) );
		{
			let groupId = Id( CreateGroup("pump4-edit", nullopt, nullopt) );
			absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
			auto host = HistHost::Instance().Find( groupId );
			ASSERT_TRUE( host );
			const NodeId node{ _ns, Rpm4 };
			auto state = ms<std::atomic<EHold>>( EHold::Waiting );
			holdOnceTaken( collector, groupId, node, 1000.0, state, steady_clock::now()+10s );
			let nodeId = Id( Mutate("createHistGroupNode( histGroupId:$g, node:$node, minTimeInterval:1000 ){ id }", {{"g", groupId}, {"node", Column(Rpm4)}}) );
			Stopwatch sw;
			while( *state==EHold::Waiting )
				ASSERT_NO_THROW( sw.CheckTimeout(10s, 1ms) ) << "the pass never took the node";
			if( *state==EHold::Unstaged || host->Subscribed() )
				GTEST_SKIP() << "the create wasn't out when the strand was held - nothing to edit under";

			Mutate( "updateHistGroupNode( id:$id, minTimeInterval:100 )", {{"id", nodeId}} );
			ASSERT_NO_THROW( WaitSubscribed(host, 1) );
			//The item's parameters as a second listener's ack reports them:  GetResult reads what the create, then a modify, stored.
			Stopwatch modified;
			for( ;; ){
				auto joiner = ms<Joiner>();
				let ack = BlockAwait( DataChangeAwait{{node}, joiner, collector} );
				UAClient::Unsubscribe( joiner );
				ASSERT_EQ( ack.results_size(), 1 );
				if( ack.results(0).revised_sampling_interval()==100.0 ){
					Opc::Hist::Thresholds sampled; sampled.MinTimeInterval = 100ms;
					EXPECT_EQ( ack.results(0).revised_queue_size(), HistGroupHost::Parameters(sampled, collector->PublishingInterval()).QueueSize ) << "a publishing interval of 100ms samples, plus one";
					break;
				}
				ASSERT_NO_THROW( modified.CheckTimeout(5s, 50ms) ) << "the item still samples at " << ack.results(0).revised_sampling_interval() << "ms";
			}
		}
		ASSERT_NO_THROW( WaitItems(0) );
	}

	//The server's revised publishing interval reaches a member's item and the group's heartbeat hold (#526):  the OpcServer
	//revises nothing, so the collector's stored answer says 2 s.  A 100 ms member's queue holds 2 s of samples, plus one -
	//6 at the requested interval - and the hold is 2 s.
	TEST_F( HistGroupTests, TheRevisedIntervalSizesTheQueueAndTheHold ){
		auto collector = BlockAwait( ConnectAwait{string{OpcServerSlug}, HistHost::Instance().Collector(OpcServerSlug)} );
		ASSERT_NO_THROW( WaitItems(0) ) << "an earlier test's items are still going";
		ASSERT_NO_THROW( BlockAwait(SubscribeAwait{collector}) );
		{
			RevisedInterval revised{ collector, 2000 };
			let groupId = Id( CreateGroup("pump3-revised", nullopt, nullopt) );
			absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
			auto host = HistHost::Instance().Find( groupId );
			ASSERT_TRUE( host );
			Mutate( "createHistGroupNode( histGroupId:$g, node:$node, minTimeInterval:100 ){ id }", {{"g", groupId}, {"node", Column(Rpm3)}} );
			ASSERT_NO_THROW( WaitSubscribed(host, 1) );
			auto joiner = ms<Joiner>();
			let ack = BlockAwait( DataChangeAwait{{NodeId{_ns, Rpm3}}, joiner, collector} );
			UAClient::Unsubscribe( joiner );
			ASSERT_EQ( ack.results_size(), 1 );
			EXPECT_EQ( ack.results(0).revised_sampling_interval(), 100.0 );
			EXPECT_EQ( ack.results(0).revised_queue_size(), 21u ) << "ceil(2000/100)+1";
			EXPECT_EQ( host->Group()->PublishingInterval(), 2s ) << "the heartbeat hold";
		}
		ASSERT_NO_THROW( WaitItems(0) );
	}

	//historian-groups-templates #9:  a pass with a node the server refused dropped the pass a member joined meanwhile asked for,
	//so that member waited RetryInterval, 30s, for its item;  now it runs at once.  A restore subscribes every row in one pass,
	//so the refused node and a good one go out together;  the strand is held behind that create, as in
	//AnEditDuringTheCreateReachesTheItem, and the member joins during the hold, after the pass took its nodes.  The good node
	//still waiting says the pass was still out.
	TEST_F( HistGroupTests, AJoinDuringARefusedPassIsNotHeldForTheRetry ){
		auto collector = BlockAwait( ConnectAwait{string{OpcServerSlug}, HistHost::Instance().Collector(OpcServerSlug)} );
		ASSERT_NO_THROW( WaitItems(0) ) << "an earlier test's items are still going";
		{
			let groupId = Id( CreateGroup("pump1-refused", nullopt, nullopt) );
			absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
			constexpr UA_UInt32 missing{ 99999 };//no such node:  BadNodeIdUnknown.
			Mutate( "createHistGroupNode( histGroupId:$g, node:$node, minTimeInterval:1000 ){ id }", {{"g", groupId}, {"node", Column(missing)}} );
			Mutate( "createHistGroupNode( histGroupId:$g, node:$node ){ id }", {{"g", groupId}, {"node", Column(Status1)}} );
			ASSERT_NO_THROW( WaitSubscribed(HistHost::Instance().Find(groupId), 1) );
			Mutate( "deleteHistGroup( id:$id )", {{"id", groupId}} );
			ASSERT_NO_THROW( WaitItems(0) );
			ASSERT_NO_THROW( BlockAwait(SubscribeAwait{collector}) );

			auto state = ms<std::atomic<EHold>>( EHold::Waiting );
			holdOnceTaken( collector, groupId, NodeId{_ns, missing}, 1000.0, state, steady_clock::now()+10s );
			Mutate( "restoreHistGroup( id:$id )", {{"id", groupId}} );
			Stopwatch held;
			while( *state==EHold::Waiting )
				ASSERT_NO_THROW( held.CheckTimeout(10s, 1ms) ) << "the pass never took the node";
			auto host = HistHost::Instance().Find( groupId );
			ASSERT_TRUE( host );
			if( *state==EHold::Unstaged || host->Subscribed() )
				GTEST_SKIP() << "the restore's create wasn't out when the strand was held";

			Mutate( "createHistGroupNode( histGroupId:$g, node:$node ){ id }", {{"g", groupId}, {"node", Column(Rpm1)}} );
			Stopwatch sw;
			while( host->Subscribed()!=2 )
				ASSERT_NO_THROW( sw.CheckTimeout(10s, 10ms) ) << "the member waited for the refused node's retry";
		}
		ASSERT_NO_THROW( WaitItems(0) );
	}

	//A deleted group's members leave and its items go; a restored one's rows join again.
	TEST_F( HistGroupTests, DeleteAndRestore ){
		let itemsBefore = Items();
		let created = CreateGroup( "pump4-delete", nullopt, nullopt );
		let groupId = Id( created );
		absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
		let nodeId = Id( Mutate("createHistGroupNode( histGroupId:$g, node:$node ){ id }", {{"g", groupId}, {"node", Column(Rpm4)}}) );
		auto host = HistHost::Instance().Find( groupId );
		ASSERT_TRUE( host );
		ASSERT_NO_THROW( WaitSubscribed(host, 1) );

		Mutate( "deleteHistGroup( id:$id )", {{"id", groupId}} );
		EXPECT_FALSE( HistHost::Instance().Find(groupId) );
		EXPECT_FALSE( HistHost::Instance().Historian()->FindGroup(Json::AsString(Json::AsObject(created), "guid")) );
		EXPECT_EQ( GroupNodes(groupId).size(), 1u ) << "a delete keeps the rows for the restore";
		ASSERT_NO_THROW( WaitItems(itemsBefore) );

		Mutate( "restoreHistGroup( id:$id )", {{"id", groupId}} );
		auto restored = HistHost::Instance().Find( groupId );
		ASSERT_TRUE( restored );
		EXPECT_NE( restored, host );
		EXPECT_EQ( restored->Group()->Find(Ex(Rpm4)), nodeId ) << "the row keeps its index";
		ASSERT_NO_THROW( WaitSubscribed(restored, 1) );
		EXPECT_EQ( Items(), itemsBefore+1 );
	}

	//historian-groups-templates #11:  a member its template gained while the group was deleted - TemplateNodeCreated resolves live
	//groups only - stayed unresolved through the restore, until someone ran resolveHistory.
	TEST_F( HistGroupTests, ARestoreResolvesTheMembersItMissed ){
		ASSERT_NO_THROW( WaitItems(0) ) << "an earlier test's items are still going";
		{
			let templateId = CreateTemplate( "restore-template" );
			absl::Cleanup purgeTemplate = [=]{ Purge( "HistTemplate", templateId ); };
			CreateMember( templateId, "status" );
			let groupId = Id( CreateGroup("pump4-restore", templateId, Pump4) );
			absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
			ASSERT_EQ( GroupNodes(groupId).size(), 1u );

			Mutate( "deleteHistGroup( id:$id )", {{"id", groupId}} );
			let rpmMember = CreateMember( templateId, "motorRpm" );
			EXPECT_EQ( GroupNodes(groupId).size(), 1u ) << "a deleted group resolves nothing";
			Mutate( "restoreHistGroup( id:$id )", {{"id", groupId}} );
			EXPECT_EQ( GroupNodes(groupId).size(), 2u ) << serialize( GroupNodes(groupId) );
			let rpm = Row( groupId, Rpm4 );
			ASSERT_TRUE( rpm ) << "the restore didn't resolve the member added while the group was deleted";
			EXPECT_EQ( Json::AsNumber<uint32>(*rpm, "histTemplateNodeId"), rpmMember );
			auto host = HistHost::Instance().Find( groupId );
			ASSERT_TRUE( host );
			EXPECT_EQ( host->Members().size(), 2u );
			ASSERT_NO_THROW( WaitSubscribed(host, 2) );
		}
		ASSERT_NO_THROW( WaitItems(0) );
	}

	//A template edit reaches every group made from it:  a member added resolves in each group, one removed takes its node
	//from each, and a threshold on the member, the group or the node resolves row, then member, then group.
	TEST_F( HistGroupTests, TemplateEditsReachTheGroup ){
		let templateId = CreateTemplate( "pump3-template" );
		absl::Cleanup purgeTemplate = [=]{ Purge( "HistTemplate", templateId ); };
		let rpmMember = CreateMember( templateId, "motorRpm" );
		let groupId = Id( CreateGroup("pump3", templateId, Pump3) );
		absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
		auto host = HistHost::Instance().Find( groupId );
		ASSERT_TRUE( host );
		ASSERT_EQ( GroupNodes(groupId).size(), 1u );
		let rpmRow = Id( *Row(groupId, Rpm3) );

		let statusMember = CreateMember( templateId, "status", {{"maxTimeInterval", 30000}} );
		ASSERT_EQ( GroupNodes(groupId).size(), 2u ) << "a member added resolves in the template's groups";
		let statusRow = Id( *Row(groupId, Status3) );
		EXPECT_EQ( host->FindThresholds(statusRow)->MaxTimeInterval, 30s );
		ASSERT_NO_THROW( WaitSubscribed(host, 2) );

		Mutate( "updateHistTemplateNode( id:$id, maxTimeInterval:45000 )", {{"id", rpmMember}} );
		EXPECT_EQ( host->FindThresholds(rpmRow)->MaxTimeInterval, 45s ) << "the member's edit reaches the node made from it";
		Mutate( "updateHistGroup( id:$id, exceptionDeviation:2 )", {{"id", groupId}} );
		EXPECT_EQ( host->FindThresholds(rpmRow)->ExceptionDeviation, 2 ) << "the group's, where the member leaves it null";
		EXPECT_EQ( host->FindThresholds(statusRow)->ExceptionDeviation, 2 );
		Mutate( "updateHistGroupNode( id:$id, exceptionDeviation:5 )", {{"id", rpmRow}} );
		EXPECT_EQ( host->FindThresholds(rpmRow)->ExceptionDeviation, 5 ) << "the row's over the group's";
		EXPECT_EQ( host->FindThresholds(statusRow)->ExceptionDeviation, 2 );
		EXPECT_EQ( host->FindThresholds(rpmRow)->MaxTimeInterval, 45s );
		EXPECT_THROW( Mutate("updateHistTemplateNode( id:$id, path:$path )", {{"id", rpmMember}, {"path", Path("status")}}), std::exception ) << "a member's path never changes";
		EXPECT_THROW( Mutate("updateHistGroup( id:$id, root:$root )", {{"id", groupId}, {"root", Column(Pump1)}}), std::exception ) << "a group's root never changes";

		Mutate( "purgeHistTemplateNode( id:$id )", {{"id", statusMember}} );
		EXPECT_EQ( GroupNodes(groupId).size(), 1u ) << "a member removed takes its node from the template's groups";
		EXPECT_FALSE( Row(groupId, Status3) );
		EXPECT_FALSE( host->Group()->Find(Ex(Status3)) );
		let removed = Records<Opc::Hist::NodeRemoved>( host );
		ASSERT_EQ( removed.size(), 1u );
		EXPECT_EQ( removed[0].Index, statusRow );
	}

	//historian-groups-templates #12:  every hist_groups update modified every subscribed item, one ModifyMonitoredItems each, a
	//rename included.  Now an edit sends one request for the items whose parameters it changes, and none when it changes none.
	//Counted by the embedded server's session diagnostics, every session's:  the items' parameters alone can't show it.
	Ω modifyRequests()ε->uint{
		UA_Variant v; UA_Variant_init( &v );
		UAε( UA_Server_readValue(Server::FindUAServer()->Ptr(), UA_NODEID_NUMERIC(0, UA_NS0ID_SERVER_SERVERDIAGNOSTICS_SESSIONSDIAGNOSTICSSUMMARY_SESSIONDIAGNOSTICSARRAY), &v) );
		uint y{};
		if( v.type==&UA_TYPES[UA_TYPES_SESSIONDIAGNOSTICSDATATYPE] ){
			for( uint i=0; i<v.arrayLength; ++i )
				y += ((UA_SessionDiagnosticsDataType*)v.data)[i].modifyMonitoredItemsCount.totalCount;
		}
		UA_Variant_clear( &v );
		return y;
	}
	TEST_F( HistGroupTests, AGroupEditModifiesItsItemsOnce ){
		ASSERT_NO_THROW( WaitItems(0) ) << "an earlier test's items are still going";
		auto collector = BlockAwait( ConnectAwait{string{OpcServerSlug}, HistHost::Instance().Collector(OpcServerSlug)} );
		{
			let groupId = Id( CreateGroup("pumps-edit", nullopt, nullopt) );
			absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
			for( let node : {Rpm1, Rpm2, Rpm3} )
				Mutate( "createHistGroupNode( histGroupId:$g, node:$node ){ id }", {{"g", groupId}, {"node", Column(node)}} );
			auto host = HistHost::Instance().Find( groupId );
			ASSERT_TRUE( host );
			ASSERT_NO_THROW( WaitSubscribed(host, 3) );

			let before = modifyRequests();
			Mutate( "updateHistGroup( id:$id, name:$name, exceptionDeviation:2 )", {{"id", groupId}, {"name", "Pumps renamed"}} );
			std::this_thread::sleep_for( 300ms );//a request sent would be answered by now.
			EXPECT_EQ( modifyRequests(), before ) << "a rename and a deviation change no item's sampling or queue";

			Mutate( "updateHistGroup( id:$id, minTimeInterval:250 )", {{"id", groupId}} );
			Stopwatch sw;
			while( modifyRequests()==before )
				ASSERT_NO_THROW( sw.CheckTimeout(5s, 10ms) ) << "the edit modified no item";
			std::this_thread::sleep_for( 300ms );//and no second request follows.
			EXPECT_EQ( modifyRequests(), before+1 ) << "one request for the group's three items";
			auto joiner = ms<Joiner>();
			let ack = BlockAwait( DataChangeAwait{{NodeId{_ns, Rpm3}}, joiner, collector} );
			UAClient::Unsubscribe( joiner );
			ASSERT_EQ( ack.results_size(), 1 );
			EXPECT_EQ( ack.results(0).revised_sampling_interval(), 250.0 ) << "the request's last item";
		}
		ASSERT_NO_THROW( WaitItems(0) );
	}

	//historian-groups-templates #13:  a member's path was stored as its caller wrote it, so one path in two spellings made two
	//members of one template, which resolved to one node.  It is stored as HistPathText writes it, and the second is the same key.
	TEST_F( HistGroupTests, APathIsStoredOneWay ){
		let templateId = CreateTemplate( "spelling-template" );
		absl::Cleanup purgeTemplate = [=]{ Purge( "HistTemplate", templateId ); };
		let spelling = Ƒ( R"([ {{"name":"motorRpm", "nsu":"{}"}} ])", PumpsUri );
		let created = Mutate( "createHistTemplateNode( histTemplateId:$t, path:$path ){ id path }", {{"t", templateId}, {"path", spelling}} );
		EXPECT_EQ( Json::AsSV(Json::AsObject(created), "path"), Path("motorRpm") ) << "the reply's path";
		let rows = Rows( "histTemplateNodes( histTemplateId:$t ){ id path }", {{"t", templateId}} );
		ASSERT_EQ( rows.size(), 1u );
		EXPECT_EQ( Json::AsSV(rows[0].as_object(), "path"), Path("motorRpm") ) << "stored as its caller wrote it";
		EXPECT_THROW( CreateMember(templateId, "motorRpm"), std::exception ) << "the same path in another spelling is another member";
		EXPECT_EQ( Rows("histTemplateNodes( histTemplateId:$t ){ id }", {{"t", templateId}}).size(), 1u );
	}

	//What a create refuses before it writes:  a group with no connection, one that isn't an id or one that doesn't exist, a member
	//with no path or a format that isn't one, a node with no group.
	TEST_F( HistGroupTests, CreateRefusals ){
		EXPECT_THROW( Mutate("createHistGroup( name:$name, slug:$slug ){ id }", {{"name", "No connection"}, {"slug", "no-connection"}}), std::exception );
		for( let& connection : {jvalue{std::to_string(_connection)}, jvalue{_connection+0.5}, jvalue{-1}} ){
			try{
				Mutate( "createHistGroup( name:$name, slug:$slug, serverConnectionId:$connection, root:$root ){ id }",
					{{"name", "Bad connection"}, {"slug", "bad-connection"}, {"connection", connection}, {"root", serialize(jobject{{"ns", _ns}, {"i", Pump1}})}} );
				ADD_FAILURE() << "serverConnectionId " << serialize( connection ) << " was taken.";
			}
			catch( const Exception& e ){
				EXPECT_EQ( e.HttpStatus(), EHttpStatus::BadRequest ) << serialize( connection ) << ":  " << e.what();
			}
		}
		EXPECT_TRUE( Rows("histGroups( slug:$slug ){ id }", {{"slug", "bad-connection"}}).empty() );
		try{//historian-groups-templates N1:  a root by index spells through a connection that doesn't exist, which is a 404.
			Mutate( "createHistGroup( name:$name, slug:$slug, serverConnectionId:999999, root:$root ){ id }",
				{{"name", "No such connection"}, {"slug", "no-such-connection"}, {"root", serialize(jobject{{"ns", _ns}, {"i", Pump1}})}} );
			ADD_FAILURE() << "a connection that doesn't exist was taken";
		}
		catch( const Exception& e ){
			EXPECT_EQ( e.HttpStatus(), EHttpStatus::NotFound ) << e.what();
		}
		let templateId = CreateTemplate( "refusals" );
		absl::Cleanup purgeTemplate = [=]{ Purge( "HistTemplate", templateId ); };
		EXPECT_THROW( Mutate("createHistTemplateNode( histTemplateId:$t, path:$path ){ id }", {{"t", templateId}, {"path", "motorRpm"}}), std::exception ) << "a path is a json list of {nsu, name}";
		EXPECT_THROW( Mutate("createHistTemplateNode( histTemplateId:$t, path:$path ){ id }", {{"t", templateId}, {"path", "[]"}}), std::exception );
		EXPECT_THROW( Mutate("createHistTemplateNode( histTemplateId:$t, path:$path, exceptionDeviationFormat:9 ){ id }", {{"t", templateId}, {"path", Path("motorRpm")}}), std::exception );
		//historian-groups-templates N5:  a format a uint8 can't hold was cast, undefined - 259 and 1.5 passed Check as 3 and 1 - and
		//the insert's exact conversion then refused them, and a string, as a 500.
		for( let& format : {jvalue{259}, jvalue{1.5}, jvalue{-1}, jvalue{"1"}} ){
			try{
				Mutate( "createHistTemplateNode( histTemplateId:$t, path:$path, exceptionDeviationFormat:$format ){ id }", {{"t", templateId}, {"path", Path("motorRpm")}, {"format", format}} );
				ADD_FAILURE() << "exceptionDeviationFormat " << serialize( format ) << " was taken.";
			}
			catch( const Exception& e ){
				EXPECT_EQ( e.HttpStatus(), EHttpStatus::BadRequest ) << serialize( format ) << ":  " << e.what();
			}
		}
		EXPECT_TRUE( Rows("histTemplateNodes( histTemplateId:$t ){ id }", {{"t", templateId}}).empty() );
		EXPECT_THROW( Mutate("createHistGroupNode( histGroupId:999999, node:$node ){ id }", {{"node", Column(Rpm1)}}), std::exception ) << "no such group";
	}

	//A group's member list for the web (#338):  historyThresholds answers each member with its node by the server's index, its
	//template member and path, each threshold's effective value with where it comes from - the row's own, its template member's,
	//its group's or the default - and whether the caller may override them.  An override cleared back to null, by a literal or a
	//variable bound to null as the web sends it, inherits again, which the live group follows;  and the server's word on an
	//enumeration comes with the member once its item is in.
	TEST_F( HistGroupTests, ThresholdsAnswerWithSources ){
		let templateId = CreateTemplate( "threshold-sources" );
		absl::Cleanup purgeTemplate = [=]{ Purge( "HistTemplate", templateId ); };
		let rpmMember = CreateMember( templateId, "motorRpm", {{"minTimeInterval", 1000}} );
		let groupId = Id( CreateGroup("pump2-thresholds", templateId, Pump2, {{"maxTimeInterval", 60000}}) );
		absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
		auto host = HistHost::Instance().Find( groupId );
		ASSERT_TRUE( host );
		ASSERT_EQ( GroupNodes(groupId).size(), 1u );
		let rpmRow = Id( *Row(groupId, Rpm2) );
		Mutate( "updateHistGroupNode( id:$id, exceptionDeviation:5, exceptionDeviationFormat:1 )", {{"id", rpmRow}} );
		let thresholds = []( uint32 group ){ return QL().QuerySync<jobject>( "historyThresholds( group:$group ){ update nodes{ id node templateNode path enumeration band thresholds{ name value source } } }", {{"group", group}}, User() ); };
		//A member's answer by its row, and a threshold's value and source by its name.
		let member = []( const jobject& answer, uint32 id )->jobject{
			for( let& node : Json::AsArray(answer, "nodes") ){
				if( Json::AsNumber<uint32>(node.as_object(), "id")==id )
					return node.as_object();
			}
			return {};
		};
		let threshold = []( const jobject& node, sv name )->const jobject&{
			for( let& t : Json::AsArray(node, "thresholds") ){
				if( Json::AsSV(t.as_object(), "name")==name )
					return t.as_object();
			}
			THROW( "{} isn't answered:  {}", name, serialize(node) );
		};
		let number = [&]( const jobject& node, sv name )->optional<double>{ let& v = threshold( node, name ).at( "value" ); return v.is_null() ? nullopt : optional<double>{ v.to_number<double>() }; };
		let source = [&]( const jobject& node, sv name )->string{ return string{ Json::AsSV(threshold(node, name), "source") }; };
		ASSERT_NO_THROW( WaitSubscribed(host, 1) );
		auto answer = thresholds( groupId );
		EXPECT_TRUE( Json::AsBool(answer, "update") ) << "nothing enforces hist_group_nodes";
		auto rpm = member( answer, rpmRow );
		ASSERT_FALSE( rpm.empty() ) << serialize( answer );
		EXPECT_EQ( Json::AsNumber<uint32>(rpm, "templateNode"), rpmMember );
		EXPECT_EQ( Json::AsSV(rpm, "path"), Path("motorRpm") );
		let& node = Json::AsObject( rpm, "node" );
		EXPECT_EQ( Json::AsSV(node, "nsu"), PumpsUri );
		EXPECT_EQ( Json::FindNumber<NsIndex>(node, "ns").value_or(0), _ns ) << "by the server's index, as a page keys its variables";
		EXPECT_EQ( Json::AsNumber<UA_UInt32>(node, "i"), Rpm2 );
		EXPECT_EQ( number(rpm, "exceptionDeviation"), 5 ); EXPECT_EQ( source(rpm, "exceptionDeviation"), "node" );
		EXPECT_EQ( number(rpm, "exceptionDeviationFormat"), 1 ); EXPECT_EQ( source(rpm, "exceptionDeviationFormat"), "node" );
		EXPECT_EQ( number(rpm, "minTimeInterval"), 1000 ); EXPECT_EQ( source(rpm, "minTimeInterval"), "template" );
		EXPECT_EQ( number(rpm, "maxTimeInterval"), 60000 ); EXPECT_EQ( source(rpm, "maxTimeInterval"), "group" );
		EXPECT_EQ( threshold(rpm, "stepped").at("value"), jvalue{true} ); EXPECT_EQ( source(rpm, "stepped"), "default" );

		Mutate( "updateHistGroupNode( id:$id, exceptionDeviation:$deviation, exceptionDeviationFormat:null )", {{"id", rpmRow}, {"deviation", jvalue{}}} );
		rpm = member( thresholds(groupId), rpmRow );
		EXPECT_FALSE( number(rpm, "exceptionDeviation") ) << "cleared, it inherits the default:  no band";
		EXPECT_EQ( source(rpm, "exceptionDeviation"), "default" );
		EXPECT_EQ( number(rpm, "exceptionDeviationFormat"), 0 ); EXPECT_EQ( source(rpm, "exceptionDeviationFormat"), "default" );
		EXPECT_FALSE( host->FindThresholds(rpmRow)->ExceptionDeviation ) << "the live group follows";
		EXPECT_EQ( rpm.at("band"), jvalue{"none"} );
		Mutate( "updateHistGroup( id:$id, exceptionDeviation:2 )", {{"id", groupId}} );
		rpm = member( thresholds(groupId), rpmRow );
		EXPECT_EQ( number(rpm, "exceptionDeviation"), 2 ); EXPECT_EQ( source(rpm, "exceptionDeviation"), "group" );
		EXPECT_EQ( host->FindThresholds(rpmRow)->ExceptionDeviation, 2 );

		//The server's word on each member's DataType, once its item is in:  motorRpm is a Double, ServerStatus.State an enumeration.
		let state = Id( Mutate("createHistGroupNode( histGroupId:$g, node:$node ){ id }", {{"g", groupId}, {"node", serialize(jobject{{"nsu", "http://opcfoundation.org/UA/"}, {"i", UA_NS0ID_SERVER_SERVERSTATUS_STATE}})}}) );
		ASSERT_NO_THROW( WaitSubscribed(host, 2) );
		Stopwatch sw;
		while( !host->Description(rpmRow).value_or(HistDescription{}).Enumeration || !host->Description(rpmRow)->Ranged || !host->Description(state).value_or(HistDescription{}).Enumeration )
			ASSERT_NO_THROW( sw.CheckTimeout(15s, 10ms) );
		answer = thresholds( groupId );
		EXPECT_EQ( member(answer, rpmRow).at("enumeration"), jvalue{false} );
		EXPECT_EQ( member(answer, state).at("enumeration"), jvalue{true} );
		EXPECT_EQ( member(answer, rpmRow).at("band"), jvalue{"applied"} ) << "the group's 2, absolute";
		EXPECT_EQ( member(answer, state).at("band"), jvalue{"enumeration"} );
		//historian-threshold-overrides #4:  a percent format whose range the node lacks stores every change, which the member says
		//where its thresholds can't.
		Mutate( "updateHistGroupNode( id:$id, exceptionDeviationFormat:3 )", {{"id", rpmRow}} );
		EXPECT_EQ( member(thresholds(groupId), rpmRow).at("band"), jvalue{"noRange"} ) << "motorRpm has no EURange";
		EXPECT_TRUE( member(answer, state).at("templateNode").is_null() ) << "added by hand";
		EXPECT_TRUE( member(answer, state).at("path").is_null() );

		//`update` is the table's right:  enforced with the suite's user granted nothing on it, the overrides are refused, and it says so.
		auto open = EnforceGroupNodes();
		EXPECT_FALSE( Json::AsBool(thresholds(groupId), "update") );
		EXPECT_THROW( Mutate("updateHistGroupNode( id:$id, stepped:false )", {{"id", rpmRow}}), std::exception );
		std::move( open ).Invoke();
		EXPECT_THROW( thresholds(999999), std::exception ) << "a group the gateway doesn't host";
	}

	constexpr sv Ns0Uri{ "http://opcfoundation.org/UA/" };
	//A node of namespace 0, as a column spells it.
	Ω ns0( UA_UInt32 i )ι->string{ return serialize( jobject{{"nsu", Ns0Uri}, {"i", i}} ); }
	//A path's text as Describe writes it, each segment's name in `uri`, each parent's with its node's id there.
	Ω pathText( sv uri, std::initializer_list<std::pair<sv,UA_UInt32>> parents, sv name )ι->string{
		vector<HistPathSegment> y;
		for( let& [parent, id] : parents ){
			ExNodeId node{ id };
			node.namespaceUri = AllocUAString( uri );
			y.push_back( {string{uri}, string{parent}, move(node)} );
		}
		y.push_back( {string{uri}, string{name}} );
		return HistPathText( y );
	}
	//A served path's parents carry their node's id (servers spec *Namespaces*):  spelled without its URI where the browse name's is the
	//same, and read back with it;  another URI is kept.
	TEST( HistPathTests, AParentsIdRoundTrips ){
		ExNodeId same{ Pump1 }; same.namespaceUri = AllocUAString( PumpsUri );
		ExNodeId other{ UA_NS0ID_SERVER }; other.namespaceUri = AllocUAString( Ns0Uri );
		const vector<HistPathSegment> path{ {string{PumpsUri}, "pump1", same}, {string{PumpsUri}, "server", other}, {string{PumpsUri}, "motorRpm"} };
		let text = HistPathText( path );
		let segments = Json::ParseValue( text ).as_array();
		EXPECT_FALSE( segments[0].as_object().at("id").as_object().contains("nsu") ) << text;
		EXPECT_EQ( Json::FindSV(segments[1].as_object().at("id").as_object(), "nsu"), Ns0Uri ) << text;
		EXPECT_FALSE( segments[2].as_object().contains("id") ) << text;
		EXPECT_EQ( ParseHistPath(text, SRCE_CUR), path ) << text;
	}
	//A node by its ExpandedNodeId's UA spelling, `nsu=urn:jde:pumps;i=5001` (#457):  what ExNodeId::ToString writes, a flow's
	//`topic` among it, is read back as the node it was written from, beside the json and a NodeId's own spelling.
	TEST( HistNodeTests, AnExpandedNodesSpellingIsRead ){
		let json = serialize( jobject{{"nsu", PumpsUri}, {"i", Pump1}} );
		let text = Ƒ( "nsu={};i={}", PumpsUri, Pump1 );
		let node = ParseHistNode( sv{json}, SRCE_CUR );
		EXPECT_EQ( ParseHistNode(sv{text}, SRCE_CUR), node );
		EXPECT_EQ( ParseHistNode(jvalue{text}, SRCE_CUR), node ) << "as a flow's prop holds it";
		EXPECT_EQ( HistNodeText(ParseHistNode(sv{text}, SRCE_CUR)), json ) << "the column's spelling";
		const std::array<sv,7> written{ R"({"nsu":"urn:x","s":"Pump1.Rpm"})", R"({"nsu":"urn:x","s":"a=b;c d"})", R"({"nsu":"urn:x","serverindex":2,"i":5})", R"({"serverindex":2,"ns":3,"i":5})", R"({"ns":3,"s":"tag"})",
			R"({"nsu":"urn:acme:line 1","i":5})", R"({"nsu":"urn:a;b%c","s":"tag"})" };//a URI ToString percent-escapes (reviews-issue/457-flows-demo-help.md #1)
		for( let each : written ){
			const ExNodeId from{ Json::ParseValue(each) };
			EXPECT_EQ( ParseHistNode(sv{from.ToString()}, SRCE_CUR), from ) << from.ToString();
		}
		EXPECT_EQ( ParseHistNode(sv{"ns=5;i=6012"}, SRCE_CUR).NsIndex(), 5 ) << "an index is the connection's to resolve, as before";
		EXPECT_EQ( ParseHistNode(sv{Ƒ(" {} ", text)}, SRCE_CUR), node ) << "trimmed, as the editor reads it (#4)";
		const std::array<sv,4> refused{ "nsu=urn:x", "nsu=urn:x;q=1", "svr=x;i=1", "nsu=;i=5" };
		for( let each : refused ){
			try{
				ParseHistNode( each, SRCE_CUR );
				ADD_FAILURE() << each;
			}
			catch( const Exception& e ){
				EXPECT_TRUE( sv{e.what()}.contains("is not a node id") ) << e.what();
			}
		}
	}
	//Servers 0.2 (#379):  what the server says of each member - the attributes a served variable carries, its EURange and
	//EngineeringUnits properties, the DataType served and its browse path from the Objects folder - lands on its hist_group_nodes row
	//once the collector has its item (HistGroupHost::Describe), which histGroupNodes serves and the QL never writes.
	TEST_F( HistGroupTests, MembersAreDescribedOntoTheirRows ){
		let templateId = CreateTemplate( "describe" );
		absl::Cleanup purgeTemplate = [=]{ Purge( "HistTemplate", templateId ); };
		CreateMember( templateId, "motorRpm" );
		CreateMember( templateId, "status" );
		let groupId = Id( CreateGroup("pump3-described", templateId, Pump3) );
		absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
		auto host = HistHost::Instance().Find( groupId );
		ASSERT_TRUE( host );
		let rpm3 = Row( groupId, Rpm3 ), status3 = Row( groupId, Status3 );
		ASSERT_TRUE( rpm3 && status3 ) << serialize( GroupNodes(groupId) );
		//Added by hand:  pump1's motorRpm, which has a Description, and ServerStatus.State, an enumeration of namespace 0, three deep under Objects.
		let rpm1 = AddNode( groupId, Rpm1 );
		let state = Id( Mutate("createHistGroupNode( histGroupId:$g, node:$node ){ id }", {{"g", groupId}, {"node", ns0(UA_NS0ID_SERVER_SERVERSTATUS_STATE)}}) );
		ASSERT_NO_THROW( WaitSubscribed(host, 4) );
		let rows = [&]()->flat_map<uint32,jobject>{
			flat_map<uint32,jobject> y;
			for( let& row : Rows("histGroupNodes( histGroupId:$g ){ id displayName description dataType valueRank arrayDimensions accessLevel euRange engineeringUnits path }", {{"g", groupId}}) )
				y.emplace( Id(row.as_object()), row.as_object() );
			return y;
		};
		//The columns land after the describe the create's ack starts:  waited for, every row.
		flat_map<uint32,jobject> described;
		let landed = WaitUntil( [&]{ described = rows(); return described.size()==4 && std::ranges::all_of( described, []( let& r ){ return !r.second.at("displayName").is_null() && !r.second.at("path").is_null(); } ); }, 15s );
		jarray all;
		for( let& r : described )
			all.push_back( r.second );
		ASSERT_TRUE( landed ) << serialize( all );
		let number = []( const jobject& o, sv name )->optional<double>{ let& v = o.at( name ); return v.is_null() ? nullopt : optional<double>{ v.to_number<double>() }; };
		let& r3 = described.at( Id(*rpm3) );
		EXPECT_EQ( Json::AsSV(r3, "displayName"), "motorRpm" );
		EXPECT_TRUE( r3.at("description").is_null() ) << serialize( r3 );
		EXPECT_EQ( Json::AsSV(r3, "dataType"), ns0(UA_NS0ID_DOUBLE) );
		EXPECT_EQ( number(r3, "valueRank"), -1 );
		EXPECT_TRUE( r3.at("arrayDimensions").is_null() ) << "a scalar";
		EXPECT_EQ( number(r3, "accessLevel"), 15 ) << "the nodeset's CurrentRead | CurrentWrite, with the HistoryRead | HistoryWrite the server adds to a historizing node";
		ASSERT_FALSE( r3.at("euRange").is_null() ) << serialize( r3 );
		let range = Json::Parse( Json::AsString(r3, "euRange"), SRCE_CUR );
		EXPECT_EQ( Json::AsNumber<double>(range, "low"), 0 );
		EXPECT_EQ( Json::AsNumber<double>(range, "high"), 3000 ) << "pump3's EURange, not its InstrumentRange";
		EXPECT_TRUE( r3.at("engineeringUnits").is_null() ) << "the nodeset gives none";
		EXPECT_EQ( Json::AsSV(r3, "path"), pathText(PumpsUri, {{"pump3", Pump3}}, "motorRpm") ) << "from Objects, not from the group's root";
		let& s3 = described.at( Id(*status3) );
		EXPECT_EQ( Json::AsSV(s3, "displayName"), "status" );
		EXPECT_EQ( Json::AsSV(s3, "dataType"), ns0(UA_NS0ID_BOOLEAN) );
		EXPECT_TRUE( s3.at("euRange").is_null() );
		EXPECT_EQ( Json::AsSV(s3, "path"), pathText(PumpsUri, {{"pump3", Pump3}}, "status") );
		let& r1 = described.at( rpm1 );
		EXPECT_EQ( Json::AsSV(r1, "description"), "Measured motor speed, rpm." );
		EXPECT_EQ( Json::AsSV(r1, "path"), pathText(PumpsUri, {{"pump1", Pump1}}, "motorRpm") );
		let& st = described.at( state );
		EXPECT_EQ( Json::AsSV(st, "displayName"), "State" );
		EXPECT_EQ( Json::AsSV(st, "dataType"), ns0(UA_NS0ID_SERVERSTATE) ) << "an enumeration of namespace 0 is served as the source's type";
		EXPECT_EQ( number(st, "accessLevel"), 1 ) << "CurrentRead";
		EXPECT_EQ( Json::AsSV(st, "path"), pathText(Ns0Uri, {{"Server", UA_NS0ID_SERVER}, {"ServerStatus", UA_NS0ID_SERVER_SERVERSTATUS}}, "State") );
		//The host carries what it wrote, for the mirror.
		let attributes = host->Attributes( Id(*rpm3) );
		ASSERT_TRUE( attributes );
		EXPECT_EQ( attributes->DisplayName, "motorRpm" );
		ASSERT_TRUE( attributes->DataType && attributes->EURange && attributes->Path );
		EXPECT_EQ( HistNodeText(*attributes->DataType), ns0(UA_NS0ID_DOUBLE) );
		EXPECT_EQ( attributes->EURange->High, 3000 );
		EXPECT_EQ( HistPathText(*attributes->Path), pathText(PumpsUri, {{"pump3", Pump3}}, "motorRpm") );
		//The server's word, not a caller's:  a create or an update naming a column is refused, as the QL refuses any column its meta
		//marks neither insertable nor updateable.
		for( let ql : {"updateHistGroupNode( id:$id, displayName:\"x\" )", "updateHistGroupNode( id:$id, path:\"[]\" )"} ){
			try{
				Mutate( ql, {{"id", rpm1}} );
				ADD_FAILURE() << ql;
			}
			catch( const Exception& e ){
				EXPECT_EQ( e.HttpStatus(), EHttpStatus::BadRequest ) << e.what();
				EXPECT_NE( string{e.what()}.find("isn't updateable"), string::npos ) << e.what();
			}
		}
		try{
			Mutate( "createHistGroupNode( histGroupId:$g, node:$node, accessLevel:3 ){ id }", {{"g", groupId}, {"node", Column(Rpm4)}} );
			ADD_FAILURE() << "a create naming accessLevel";
		}
		catch( const Exception& e ){
			EXPECT_EQ( e.HttpStatus(), EHttpStatus::BadRequest ) << e.what();
			EXPECT_NE( string{e.what()}.find("isn't insertable"), string::npos ) << e.what();
		}
		EXPECT_EQ( Json::AsSV(rows().at(rpm1), "displayName"), "motorRpm" ) << "the refusals wrote nothing";
	}

	//A restart with the server down serves the attributes from the rows (spec *Open questions* #7):  a group on a connection nothing
	//answers at, its member's columns written as the collector writes them, then the group deleted and restored - the load a restart
	//makes - and the host carries them before, and without, any item;  histGroupNodes serves them the while.
	TEST_F( HistGroupTests, ARestartWithTheServerDownReadsTheColumnsBack ){
		let connection = GetConnection( "dead-0-2", "opc.tcp://127.0.0.1:4863", "urn:jde:dead-0-2" ).Id;//a port nothing listens on, beside the throwaway servers' 4855-4861.
		absl::Cleanup purgeConnection = [=]{ PurgeServerCnnctn( connection ); };
		let groupId = Id( Mutate("createHistGroup( name:$name, slug:$slug, serverConnectionId:$connection ){ id }", {{"name", "Dead 0.2"}, {"slug", "dead-0-2"}, {"connection", connection}}) );
		absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
		let index = Id( Mutate("createHistGroupNode( histGroupId:$g, node:$node ){ id }", {{"g", groupId}, {"node", Column(Rpm3)}}) );//by URI:  spelled without the server.
		auto host = HistHost::Instance().Find( groupId );
		ASSERT_TRUE( host );
		ASSERT_TRUE( host->Attributes(index) );
		EXPECT_FALSE( host->Attributes(index)->DisplayName ) << "nothing has described it";
		HistNodeAttributes written;
		written.DisplayName = "motorRpm";
		written.Description = "Measured motor speed, rpm.";
		written.DataType = ExNodeId{ jvalue{jobject{{"nsu", Ns0Uri}, {"i", UA_NS0ID_DOUBLE}}} };
		written.ValueRank = -1;
		written.ArrayDimensions = vector<uint32>{ 4, 2 };
		written.AccessLevel = 3;
		written.EURange = Opc::Hist::Range{ 0, 3000 };
		written.EngineeringUnits = HistEngineeringUnits{ "http://www.opcfoundation.org/UA/units/un/cefact", 4404, "rpm", "revolutions per minute" };
		written.Path = vector<HistPathSegment>{ {string{PumpsUri}, "pump3"}, {string{PumpsUri}, "motorRpm"} };
		DS()->ExecuteSync( UpdateHistNodeAttributesSql(index, written) );

		Mutate( "deleteHistGroup( id:$id )", {{"id", groupId}} );
		EXPECT_FALSE( HistHost::Instance().Find(groupId) );
		Mutate( "restoreHistGroup( id:$id )", {{"id", groupId}} );
		host = HistHost::Instance().Find( groupId );
		ASSERT_TRUE( host );
		EXPECT_EQ( host->Subscribed(), 0u ) << "the server is down";
		let a = host->Attributes( index );
		ASSERT_TRUE( a );
		EXPECT_EQ( a->DisplayName, written.DisplayName );
		EXPECT_EQ( a->Description, written.Description );
		ASSERT_TRUE( a->DataType && a->ArrayDimensions && a->EURange && a->EngineeringUnits && a->Path );
		EXPECT_EQ( *a->DataType, *written.DataType );
		EXPECT_EQ( a->ValueRank, -1 );
		EXPECT_EQ( *a->ArrayDimensions, (vector<uint32>{4, 2}) );
		EXPECT_EQ( a->AccessLevel, 3 );
		EXPECT_EQ( a->EURange->Low, 0 ); EXPECT_EQ( a->EURange->High, 3000 );
		EXPECT_EQ( a->EngineeringUnits->NamespaceUri, written.EngineeringUnits->NamespaceUri );
		EXPECT_EQ( a->EngineeringUnits->UnitId, 4404 );
		EXPECT_EQ( a->EngineeringUnits->DisplayName, "rpm" );
		EXPECT_EQ( a->EngineeringUnits->Description, "revolutions per minute" );
		EXPECT_EQ( HistPathText(*a->Path), HistPathText(*written.Path) );
		let rows = Rows( "histGroupNodes( histGroupId:$g ){ id displayName dataType valueRank arrayDimensions accessLevel euRange engineeringUnits path }", {{"g", groupId}} );
		ASSERT_EQ( rows.size(), 1u );
		let& row = rows[0].as_object();
		EXPECT_EQ( Json::AsSV(row, "displayName"), "motorRpm" );
		EXPECT_EQ( Json::AsSV(row, "dataType"), ns0(UA_NS0ID_DOUBLE) );
		EXPECT_EQ( Json::AsSV(row, "arrayDimensions"), "[4,2]" );
		EXPECT_EQ( Json::AsSV(row, "path"), HistPathText(*written.Path) );
		EXPECT_EQ( Json::AsNumber<int>(Json::Parse(Json::AsString(row, "engineeringUnits"), SRCE_CUR), "unitId"), 4404 );
	}
	//A source's unknown range, {NaN, NaN}, reads back as written, in Part 6's spelling;  and a cell that doesn't parse is none,
	//not a select that fails - the startup load's among them, which stopped the gateway (reviews-issue/servers-0.2-node-columns.md #1).
	TEST_F( HistGroupTests, ANonFiniteRangeAndAnUnreadableCellReadBack ){
		let connection = GetConnection( "dead-0-2-nan", "opc.tcp://127.0.0.1:4863", "urn:jde:dead-0-2-nan" ).Id;//nothing listens, as above.
		absl::Cleanup purgeConnection = [=]{ PurgeServerCnnctn( connection ); };
		let groupId = Id( Mutate("createHistGroup( name:$name, slug:$slug, serverConnectionId:$connection ){ id }", {{"name", "Dead NaN"}, {"slug", "dead-0-2-nan"}, {"connection", connection}}) );
		absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
		let index = Id( Mutate("createHistGroupNode( histGroupId:$g, node:$node ){ id }", {{"g", groupId}, {"node", Column(Rpm3)}}) );
		let selected = [=]{//the row, as the host's load selects it.
			auto rows = BlockAwait<HistRowsAwait<HistGroupNodeRow>,vector<HistGroupNodeRow>>( SelectHistGroupNodes({.Id=index}) );
			THROW_IF( rows.size()!=1, "{} rows for {}.", rows.size(), index );
			return move( rows.front().Attributes );
		};
		HistNodeAttributes written;
		written.DisplayName = "motorRpm";
		written.EURange = Opc::Hist::Range{ std::numeric_limits<double>::quiet_NaN(), -std::numeric_limits<double>::infinity() };
		DS()->ExecuteSync( UpdateHistNodeAttributesSql(index, written) );
		let range = selected().EURange;
		ASSERT_TRUE( range );
		EXPECT_TRUE( std::isnan(range->Low) );
		EXPECT_EQ( range->High, -std::numeric_limits<double>::infinity() );
		let rows = Rows( "histGroupNodes( histGroupId:$g ){ id euRange }", {{"g", groupId}} );
		ASSERT_EQ( rows.size(), 1u );
		EXPECT_EQ( Json::AsSV(rows[0].as_object(), "euRange"), R"({"low":"NaN","high":"-Infinity"})" );

		auto unreadable = UpdateHistNodeAttributesSql( index, written );
		unreadable.Params[6] = DB::Value{ string{R"({"low":null,"high":1})"} };//eu_range, a NaN as Boost.JSON spells it.
		unreadable.Params[8] = DB::Value{ string{R"([{"nsu":"urn:x","name":""}])"} };//path, a segment ParseHistPath refuses.
		DS()->ExecuteSync( move(unreadable) );
		HistNodeAttributes a;
		ASSERT_NO_THROW( a = selected() ) << "the select holds";
		EXPECT_FALSE( a.EURange );
		EXPECT_FALSE( a.Path );
		EXPECT_EQ( a.DisplayName, "motorRpm" ) << "the row's other cells still read";
	}
	//A browse name that makes no segment - an empty name, which a server may give outside namespace 0 - ends the walk with no path,
	//since ParseHistPath would refuse the row (reviews-issue/servers-0.2-node-columns.md #2):  the node's own, and an ancestor's.
	TEST_F( HistGroupTests, ABrowseNameWithoutANameEndsThePath ){
		constexpr UA_UInt32 Unnamed{ 9030 }, Under{ 9031 }, Folder{ 9032 };//added here:  Objects/"" a variable, Objects/""/under a folder's.
		auto& ua = *Server::GetUAServer().Ptr();
		ASSERT_EQ( UA_Server_addObjectNode(&ua, Node(Folder), UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER), UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
			UA_QUALIFIEDNAME(_ns, (char*)""), UA_NODEID_NUMERIC(0, UA_NS0ID_FOLDERTYPE), UA_ObjectAttributes_default, nullptr, nullptr), UA_STATUSCODE_GOOD );
		absl::Cleanup remove = [=]{
			for( let id : {Unnamed, Under, Folder} )
				UA_Server_deleteNode( Server::GetUAServer().Ptr(), Node(id), true );
		};
		for( let& [id, parent, name, displayName] : {std::tuple{Unnamed, NodeId::ObjectsFolder(), "", "unnamed"}, std::tuple{Under, Node(Folder), "under", "under"}} ){
			auto attributes = UA_VariableAttributes_default;
			UA_Int32 zero{};
			UA_Variant_setScalar( &attributes.value, &zero, &UA_TYPES[UA_TYPES_INT32] );
			attributes.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
			attributes.accessLevel = UA_ACCESSLEVELMASK_READ;
			attributes.displayName = UA_LOCALIZEDTEXT( (char*)"", (char*)displayName );//one of its own:  an empty one is null, as unread.
			ASSERT_EQ( UA_Server_addVariableNode(&ua, Node(id), parent, UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES), UA_QUALIFIEDNAME(_ns, (char*)name),
				UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE), attributes, nullptr, nullptr), UA_STATUSCODE_GOOD ) << displayName;
		}
		let groupId = Id( CreateGroup("unnamed-paths", nullopt, nullopt) );
		absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
		AddNode( groupId, Unnamed );
		AddNode( groupId, Under );
		auto host = HistHost::Instance().Find( groupId );
		ASSERT_TRUE( host );
		ASSERT_NO_THROW( WaitSubscribed(host, 2) );
		jarray rows;
		let described = WaitUntil( [&]{
			rows = Rows( "histGroupNodes( histGroupId:$g ){ id displayName path }", {{"g", groupId}} );
			return rows.size()==2 && std::ranges::all_of( rows, []( let& r ){ return !r.as_object().at("displayName").is_null(); } );
		}, 15s );
		ASSERT_TRUE( described ) << serialize( rows );
		for( let& row : rows ){
			let& o = row.as_object();
			EXPECT_TRUE( o.at("path").is_null() ) << serialize( o );
			let attributes = host->Attributes( Id(o) );
			ASSERT_TRUE( attributes );
			EXPECT_FALSE( attributes->Path ) << HistPathText( *attributes->Path );
		}
	}
	//A server whose operation limits refuse a whole group's requests (reviews-issue/servers-0.2-node-columns.md #3):  Describe asks of
	//fewer nodes at a time until it takes them, and the members, which share their pumps, get their paths with each pump browsed
	//once (#9).  Six members, 36 attribute reads, against limits that take three nodes' worth.
	TEST_F( HistGroupTests, ALimitedServerIsDescribedInBatches ){
		auto& config = *UA_Server_getConfig( Server::GetUAServer().Ptr() );
		let limits = std::tuple{ config.maxNodesPerRead, config.maxNodesPerBrowse, config.maxNodesPerTranslateBrowsePathsToNodeIds };
		config.maxNodesPerRead = 18; config.maxNodesPerBrowse = 3; config.maxNodesPerTranslateBrowsePathsToNodeIds = 9;
		absl::Cleanup restore = [&]{ std::tie( config.maxNodesPerRead, config.maxNodesPerBrowse, config.maxNodesPerTranslateBrowsePathsToNodeIds ) = limits; };
		let groupId = Id( CreateGroup("limited", nullopt, nullopt) );
		absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
		vector<std::tuple<uint32,sv,UA_UInt32,sv>> expected;//row, pump, its id, browse name.
		for( let& [node, pump, pumpId, name] : {std::tuple{Status1, "pump1", Pump1, "status"}, std::tuple{Rpm1, "pump1", Pump1, "motorRpm"}, std::tuple{Status2, "pump2", Pump2, "status"}, std::tuple{Rpm2, "pump2", Pump2, "motorRpm"}, std::tuple{Status3, "pump3", Pump3, "status"}, std::tuple{Rpm3, "pump3", Pump3, "motorRpm"}} )
			expected.emplace_back( AddNode(groupId, node), pump, pumpId, name );
		auto host = HistHost::Instance().Find( groupId );
		ASSERT_TRUE( host );
		ASSERT_NO_THROW( WaitSubscribed(host, 6) );
		jarray rows;
		let described = WaitUntil( [&]{
			rows = Rows( "histGroupNodes( histGroupId:$g ){ id displayName path euRange }", {{"g", groupId}} );
			return rows.size()==6 && std::ranges::all_of( rows, []( let& r ){ return !r.as_object().at("displayName").is_null() && !r.as_object().at("path").is_null(); } );
		}, 15s );
		ASSERT_TRUE( described ) << serialize( rows );
		flat_map<uint32,jobject> byId;
		for( let& r : rows )
			byId.emplace( Id(r), r.as_object() );
		for( let& [id, pump, pumpId, name] : expected ){
			let row = byId.find( id );
			ASSERT_NE( row, byId.end() ) << id;
			EXPECT_EQ( Json::AsSV(row->second, "path"), pathText(PumpsUri, {{pump, pumpId}}, name) ) << id;
		}
		EXPECT_FALSE( byId.at(std::get<0>(expected.back())).at("euRange").is_null() ) << "pump3's motorRpm:  the ranges were read under the limits too";
	}
	//A describe that finds a member's attributes as its row holds them writes nothing (reviews-issue/servers-0.2-node-columns.md #8):  a
	//reconnect of a large group made a round trip a member that changed nothing.  Two statuses described with their ranges refused, so
	//the watch asks again, one a batch;  meanwhile status1's row is marked, and status2 renamed on the server.  The second describe
	//writes status2's row and not status1's, whose pass came first.
	TEST_F( HistGroupTests, AnUnchangedRowIsNotWrittenAgain ){
		auto& ua = *Server::GetUAServer().Ptr();
		auto& config = *UA_Server_getConfig( &ua );
		let limit = config.maxNodesPerTranslateBrowsePathsToNodeIds;
		config.maxNodesPerTranslateBrowsePathsToNodeIds = 1;//a node's three range paths too many:  each is Undescribed, and one a batch.
		absl::Cleanup restore = [&]{ config.maxNodesPerTranslateBrowsePathsToNodeIds = limit; };
		UA_LocalizedText name;
		ASSERT_EQ( UA_Server_readDisplayName(&ua, Node(Status2), &name), UA_STATUSCODE_GOOD );
		absl::Cleanup rename = [&]{ UA_Server_writeDisplayName( &ua, Node(Status2), name ); UA_LocalizedText_clear( &name ); };
		let groupId = Id( CreateGroup("unchanged", nullopt, nullopt) );
		absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
		let status1 = AddNode( groupId, Status1 ), status2 = AddNode( groupId, Status2 );
		auto host = HistHost::Instance().Find( groupId );
		ASSERT_TRUE( host );
		ASSERT_NO_THROW( WaitSubscribed(host, 2) );
		let displayName = [&]( uint32 index )->optional<string>{//the row's.
			for( let& r : Rows("histGroupNodes( histGroupId:$g ){ id displayName }", {{"g", groupId}}) ){
				if( Id(r)==index )
					return r.as_object().at( "displayName" ).is_null() ? nullopt : optional<string>{ string{Json::AsSV(r.as_object(), "displayName")} };
			}
			return nullopt;
		};
		ASSERT_TRUE( WaitUntil([&]{ return displayName(status1) && displayName(status2); }, 15s) );
		auto marked = *host->Attributes( status1 );
		marked.DisplayName = "marked";
		DS()->ExecuteSync( UpdateHistNodeAttributesSql(status1, marked) );
		ASSERT_EQ( UA_Server_writeDisplayName(&ua, Node(Status2), UA_LocalizedText{name.locale, UA_STRING((char*)"renamed")}), UA_STATUSCODE_GOOD );//in its own locale:  another would be a second text, not this one renamed.
		config.maxNodesPerTranslateBrowsePathsToNodeIds = limit;
		host->Redescribe();
		ASSERT_TRUE( WaitUntil([&]{ return displayName(status2)=="renamed"; }, 15s) ) << displayName( status2 ).value_or( "null" );
		EXPECT_EQ( displayName(status1), "marked" ) << "status1's describe found what its node had, and wrote nothing";
		EXPECT_EQ( host->Attributes(status1)->DisplayName, "status" );
	}
	//One Describe at a time (reviews-issue/servers-0.2-node-columns.md #6), so two can't write a node's row out of order:  a member
	//created while another's describe is out waits for it, and is described after.  Status1's ranges are refused, so the watch's
	//Redescribe of it is a describe of several round trips, and status2 joins while it is out.
	TEST_F( HistGroupTests, ADescribeAskedForWhileOneIsOutFollowsIt ){
		auto& config = *UA_Server_getConfig( Server::GetUAServer().Ptr() );
		let limit = config.maxNodesPerTranslateBrowsePathsToNodeIds;
		config.maxNodesPerTranslateBrowsePathsToNodeIds = 1;
		absl::Cleanup restore = [&]{ config.maxNodesPerTranslateBrowsePathsToNodeIds = limit; };
		let groupId = Id( CreateGroup("one-describe", nullopt, nullopt) );
		absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
		let status1 = AddNode( groupId, Status1 );
		auto host = HistHost::Instance().Find( groupId );
		ASSERT_TRUE( host );
		ASSERT_NO_THROW( WaitSubscribed(host, 1) );
		let described = [&]( uint32 index ){
			for( let& r : Rows("histGroupNodes( histGroupId:$g ){ id displayName path }", {{"g", groupId}}) ){
				if( Id(r)==index )
					return !r.as_object().at( "displayName" ).is_null() && !r.as_object().at( "path" ).is_null();
			}
			return false;
		};
		ASSERT_TRUE( WaitUntil([&]{ return described(status1); }, 15s) );
		config.maxNodesPerTranslateBrowsePathsToNodeIds = limit;
		host->Redescribe();
		let status2 = AddNode( groupId, Status2 );
		ASSERT_NO_THROW( WaitSubscribed(host, 2) );
		ASSERT_TRUE( WaitUntil([&]{ return described(status2); }, 15s) ) << "status2's describe waited, and ran";
		ASSERT_NO_THROW( WaitDescribed(host, status1) ) << "the Redescribe's ranges";
		ASSERT_NO_THROW( WaitDescribed(host, status2) );
	}
	//An empty DisplayName is the server's answer, stored as such, not as the null of a node never read
	//(reviews-issue/servers-0.2-node-columns.md #7).
	TEST_F( HistGroupTests, AnEmptyDisplayNameIsStored ){
		constexpr UA_UInt32 Blank{ 9034 };//added here, its DisplayName written empty after the add, which fills one from the browse name.
		auto& ua = *Server::GetUAServer().Ptr();
		auto attributes = UA_VariableAttributes_default;
		UA_Int32 zero{};
		UA_Variant_setScalar( &attributes.value, &zero, &UA_TYPES[UA_TYPES_INT32] );
		attributes.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
		attributes.accessLevel = UA_ACCESSLEVELMASK_READ;
		ASSERT_EQ( UA_Server_addVariableNode(&ua, Node(Blank), UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER), UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES), UA_QUALIFIEDNAME(_ns, (char*)"blank"),
			UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE), attributes, nullptr, nullptr), UA_STATUSCODE_GOOD );
		absl::Cleanup remove = [=]{ UA_Server_deleteNode( Server::GetUAServer().Ptr(), Node(Blank), true ); };
		UA_LocalizedText name;
		ASSERT_EQ( UA_Server_readDisplayName(&ua, Node(Blank), &name), UA_STATUSCODE_GOOD );
		ASSERT_EQ( UA_Server_writeDisplayName(&ua, Node(Blank), UA_LocalizedText{name.locale, UA_STRING_NULL}), UA_STATUSCODE_GOOD );
		UA_LocalizedText_clear( &name );
		ASSERT_EQ( UA_Server_readDisplayName(&ua, Node(Blank), &name), UA_STATUSCODE_GOOD );
		let empty = !name.text.length;
		UA_LocalizedText_clear( &name );
		ASSERT_TRUE( empty ) << "the server keeps an empty DisplayName";
		let groupId = Id( CreateGroup("blank-name", nullopt, nullopt) );
		absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
		let index = AddNode( groupId, Blank );
		auto host = HistHost::Instance().Find( groupId );
		ASSERT_TRUE( host );
		ASSERT_NO_THROW( WaitSubscribed(host, 1) );
		jobject row;
		ASSERT_TRUE( WaitUntil([&]{ row = Rows( "histGroupNodes( histGroupId:$g ){ id displayName path }", {{"g", groupId}} ).at( 0 ).as_object(); return !row.at("path").is_null(); }, 15s) ) << serialize( row );
		ASSERT_FALSE( row.at("displayName").is_null() ) << "described:  its path is";
		EXPECT_EQ( Json::AsSV(row, "displayName"), "" );
		let carried = host->Attributes( index );
		ASSERT_TRUE( carried );
		EXPECT_EQ( carried->DisplayName, "" );
	}
	//One walk up to the Objects folder for a member's row and its node page (ParentPathsAwait, reviews-issue/servers-0.2-node-columns.md
	//#10), to the page's depth:  a member 33 folders down has a path on its row, where the row's own walk stopped at 32.  A level a
	//round trip, which on this suite's client is half a second;  BrowseTests.PathFromId has the page's side.
	TEST_F( HistGroupTests, ADeepMemberHasItsPath ){
		constexpr UA_UInt32 FirstFolder{ 9100 }, Depth{ 33 }, Deep{ FirstFolder+Depth };//added here:  Objects/d0/…/d32/deep.
		auto& ua = *Server::GetUAServer().Ptr();
		absl::Cleanup remove = [=]{
			for( UA_UInt32 id=FirstFolder; id<=Deep; ++id )
				UA_Server_deleteNode( Server::GetUAServer().Ptr(), Node(id), true );
		};
		vector<string> names;
		for( UA_UInt32 d=0; d<Depth; ++d ){
			names.push_back( Ƒ("d{}", d) );
			ASSERT_EQ( UA_Server_addObjectNode(&ua, Node(FirstFolder+d), d ? Node(FirstFolder+d-1) : NodeId::ObjectsFolder(), UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES),
				UA_QUALIFIEDNAME(_ns, names.back().data()), UA_NODEID_NUMERIC(0, UA_NS0ID_FOLDERTYPE), UA_ObjectAttributes_default, nullptr, nullptr), UA_STATUSCODE_GOOD ) << d;
		}
		names.push_back( "deep" );
		auto attributes = UA_VariableAttributes_default;
		UA_Int32 zero{};
		UA_Variant_setScalar( &attributes.value, &zero, &UA_TYPES[UA_TYPES_INT32] );
		attributes.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
		attributes.accessLevel = UA_ACCESSLEVELMASK_READ;
		ASSERT_EQ( UA_Server_addVariableNode(&ua, Node(Deep), Node(FirstFolder+Depth-1), UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES), UA_QUALIFIEDNAME(_ns, (char*)"deep"),
			UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE), attributes, nullptr, nullptr), UA_STATUSCODE_GOOD );
		let groupId = Id( CreateGroup("deep", nullopt, nullopt) );
		absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
		AddNode( groupId, Deep );
		auto host = HistHost::Instance().Find( groupId );
		ASSERT_TRUE( host );
		ASSERT_NO_THROW( WaitSubscribed(host, 1) );
		jobject row;
		ASSERT_TRUE( WaitUntil([&]{ row = Rows( "histGroupNodes( histGroupId:$g ){ id path }", {{"g", groupId}} ).at( 0 ).as_object(); return !row.at("path").is_null(); }, 45s) ) << serialize( row );
		let path = ParseHistPath( Json::AsSV(row, "path"), SRCE_CUR );
		ASSERT_EQ( path.size(), names.size() );
		for( uint i=0; i<names.size(); ++i ){
			EXPECT_EQ( path[i].Name, names[i] ) << i;
			EXPECT_EQ( path[i].Uri, PumpsUri ) << i;
		}
	}
	//A server's text longer than its column (reviews-issue/servers-0.2-node-columns.md #4) fails the row's whole update on mysql and
	//SQL Server, while sqlite, these suites' database, takes any length:  so each written length is held to the meta's here.
	TEST_F( HistGroupTests, OverLongTextsFitTheirColumns ){
		let view = GetViewPtr( HistTable::GroupNodes );
		let length = [&]( sv column )->uint { return view->GetColumnPtr( column )->MaxLength.value_or( 0 ); };
		constexpr UA_UInt32 Long{ 9033 };//added here, its DisplayName and Description past their columns.
		let displayName = string( length("display_name")+44, 'n' ), description = string( length("description")+952, 'd' );
		auto& ua = *Server::GetUAServer().Ptr();
		auto attributes = UA_VariableAttributes_default;
		UA_Int32 zero{};
		UA_Variant_setScalar( &attributes.value, &zero, &UA_TYPES[UA_TYPES_INT32] );
		attributes.dataType = UA_TYPES[UA_TYPES_INT32].typeId;
		attributes.accessLevel = UA_ACCESSLEVELMASK_READ;
		attributes.displayName = UA_LOCALIZEDTEXT( (char*)"", (char*)displayName.c_str() );
		attributes.description = UA_LOCALIZEDTEXT( (char*)"", (char*)description.c_str() );
		ASSERT_EQ( UA_Server_addVariableNode(&ua, Node(Long), UA_NODEID_NUMERIC(0, UA_NS0ID_OBJECTSFOLDER), UA_NODEID_NUMERIC(0, UA_NS0ID_ORGANIZES), UA_QUALIFIEDNAME(_ns, (char*)"long"),
			UA_NODEID_NUMERIC(0, UA_NS0ID_BASEDATAVARIABLETYPE), attributes, nullptr, nullptr), UA_STATUSCODE_GOOD );
		absl::Cleanup remove = [=]{ UA_Server_deleteNode( Server::GetUAServer().Ptr(), Node(Long), true ); };
		let groupId = Id( CreateGroup("long-texts", nullopt, nullopt) );
		absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
		let index = AddNode( groupId, Long );
		auto host = HistHost::Instance().Find( groupId );
		ASSERT_TRUE( host );
		ASSERT_NO_THROW( WaitSubscribed(host, 1) );
		let row = [&]{ return Rows( "histGroupNodes( histGroupId:$g ){ id displayName description arrayDimensions engineeringUnits path }", {{"g", groupId}} ).at( 0 ).as_object(); };
		jobject described;
		ASSERT_TRUE( WaitUntil([&]{ described = row(); return !described.at("displayName").is_null(); }, 15s) ) << serialize( described );
		EXPECT_EQ( Json::AsSV(described, "displayName"), displayName.substr(0, length("display_name")) );
		EXPECT_EQ( Json::AsSV(described, "description"), description.substr(0, length("description")) );
		let carried = host->Attributes( index );
		ASSERT_TRUE( carried && carried->Description );
		EXPECT_EQ( carried->Description->size(), length("description") ) << "the host carries what its row holds";

		//What no nodeset here gives:  a cut through a character, units, dimensions and a path past theirs.
		HistNodeAttributes a;
		a.DisplayName = string( length("display_name")-1, 'n' )+"é";//its two bytes straddle the length.
		a.ArrayDimensions = vector<uint32>( 40, std::numeric_limits<uint32>::max() );
		a.EngineeringUnits = HistEngineeringUnits{ "http://www.opcfoundation.org/UA/units/un/cefact", 4404, "rpm", string(length("engineering_units"), 'u') };
		a.Path = vector<HistPathSegment>( 64, {string{PumpsUri}, string(100, 'p')} );
		a.FitColumns();
		EXPECT_EQ( a.DisplayName, string(length("display_name")-1, 'n') ) << "cut before the é, not through it";
		EXPECT_FALSE( a.ArrayDimensions );
		ASSERT_TRUE( a.EngineeringUnits );
		EXPECT_EQ( a.EngineeringUnits->DisplayName, "rpm" ) << "the description gives way first";
		EXPECT_FALSE( a.Path );
		DS()->ExecuteSync( UpdateHistNodeAttributesSql(index, a) );
		let fitted = row();
		EXPECT_EQ( Json::AsSV(fitted, "engineeringUnits").size(), length("engineering_units") ) << "the description cut to fit, exactly";
		EXPECT_TRUE( fitted.at("arrayDimensions").is_null() && fitted.at("path").is_null() ) << serialize( fitted );
	}

	//#727:  a group's own retention reaches the historian at its create and at every edit, a deleted group's too, "" clears it,
	//and a purge forgets it, so the group's files take hist.retention.
	TEST_F( HistGroupTests, RetentionReachesTheHistorian ){
		let created = Mutate( "createHistGroup( name:$name, slug:$slug, serverConnectionId:$connection, retention:$retention ){ id guid }",
			{{"name", "Group retained"}, {"slug", "retained"}, {"connection", _connection}, {"retention", "P90D"}} );
		let groupId = Id( created );
		absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
		let guid = Json::AsString( Json::AsObject(created), "guid" );
		let historian = HistHost::Instance().Historian();
		ASSERT_TRUE( historian );
		let retained = [&]{ return historian->Retained( guid ); };
		let update = [&]( jvalue retention ){ Mutate( "updateHistGroup( id:$id, retention:$retention )", {{"id", groupId}, {"retention", move(retention)}} ); };
		EXPECT_EQ( retained(), (Chrono::Period{.Days=days{90}}) );

		update( "P1Y6M" );
		EXPECT_EQ( retained(), (Chrono::Period{.Months=months{18}}) );
		EXPECT_EQ( Json::AsSV(Rows("histGroups( id:$id ){ retention }", {{"id", groupId}})[0].as_object(), "retention"), "P1Y6M" );
		Mutate( "deleteHistGroup( id:$id )", {{"id", groupId}} );
		EXPECT_EQ( retained(), (Chrono::Period{.Months=months{18}}) ) << "a delete keeps it";
		update( "P30D" );
		EXPECT_EQ( retained(), (Chrono::Period{.Days=days{30}}) ) << "a deleted group's edit takes";
		update( "" );
		EXPECT_FALSE( retained() ) << "\"\" is none";
		update( "P30D" );
		Mutate( "purgeHistGroup( id:$id )", {{"id", groupId}} );
		std::move( purgeGroup ).Cancel();
		EXPECT_FALSE( retained() ) << "a purge forgets it";
	}
	//An age the historian can't read, one under P2D, or text past the column's 16 characters is a BadRequest naming it, so the row
	//never holds one.
	TEST_F( HistGroupTests, RetentionRefusals ){
		for( let& retention : {jvalue{"P1D"}, jvalue{"90 days"}, jvalue{"P000000000000090D"}, jvalue{90}} ){
			try{
				Mutate( "createHistGroup( name:$name, slug:$slug, serverConnectionId:$connection, retention:$retention ){ id }",
					{{"name", "Bad retention"}, {"slug", "bad-retention"}, {"connection", _connection}, {"retention", retention}} );
				ADD_FAILURE() << "retention " << serialize( retention ) << " was taken.";
			}
			catch( const Exception& e ){
				EXPECT_EQ( e.HttpStatus(), EHttpStatus::BadRequest ) << serialize( retention ) << ":  " << e.what();
				EXPECT_TRUE( sv{e.what()}.contains("retention") ) << e.what();
			}
		}
		EXPECT_TRUE( Rows("histGroups( slug:$slug ){ id }", {{"slug", "bad-retention"}}).empty() );

		let groupId = Id( CreateGroup("retention-refusals", nullopt, nullopt) );
		absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
		try{
			Mutate( "updateHistGroup( id:$id, retention:\"P1D\" )", {{"id", groupId}} );
			ADD_FAILURE() << "P1D was taken.";
		}
		catch( const Exception& e ){
			EXPECT_EQ( e.HttpStatus(), EHttpStatus::BadRequest ) << e.what();
		}
		EXPECT_TRUE( Rows("histGroups( id:$id ){ retention }", {{"id", groupId}})[0].as_object().at("retention").is_null() );
	}
	//A retention removes the group's days past it, so an update that names it needs Delete on the group as well as Update.
	TEST_F( HistGroupTests, ARetentionEditNeedsDelete ){
		let created = CreateGroup( "retention-delete", nullopt, nullopt );
		let groupId = Id( created );
		absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
		let guid = Json::AsString( Json::AsObject(created), "guid" );
		auto open = EnforcedHistGroups();
		ScopeHistGroup( groupId, Access::ERights::Update );
		absl::Cleanup unscope = [&]{ try{ UnscopeHistGroup( groupId ); }catch( const std::exception& e ){ ADD_FAILURE() << "the group's resource wasn't deleted:  " << e.what(); } };
		for( let& retention : {jvalue{"P30D"}, jvalue{}} ){
			try{
				Mutate( "updateHistGroup( id:$id, retention:$retention )", {{"id", groupId}, {"retention", retention}} );
				ADD_FAILURE() << serialize( retention ) << " was taken without Delete.";
			}
			catch( const Exception& e ){
				EXPECT_EQ( e.HttpStatus(), EHttpStatus::Forbidden ) << serialize( retention ) << ":  " << e.what();
			}
		}
		//By another key the stock update would find the row by its name, and Delete would be asked of the row the slug names, here
		//the table's:  refused, whatever the caller holds.
		for( sv key : {"name:\"Group retention-delete\", slug:\"retention-moved\"", "slug:\"retention-delete\"", "name:\"Group retention-delete\""} ){
			try{
				Mutate( Ƒ("updateHistGroup( {}, retention:\"P30D\" )", key) );
				ADD_FAILURE() << key << " set a retention.";
			}
			catch( const Exception& e ){
				EXPECT_EQ( e.HttpStatus(), EHttpStatus::BadRequest ) << key << ":  " << e.what();
			}
		}
		let row = Rows( "histGroups( id:$id ){ slug retention }", {{"id", groupId}} )[0].as_object();
		EXPECT_EQ( Json::AsSV(row, "slug"), "retention-delete" );
		EXPECT_TRUE( row.at("retention").is_null() ) << serialize( row );
		EXPECT_FALSE( HistHost::Instance().Historian()->Retained(guid) );
		EXPECT_NO_THROW( Mutate("updateHistGroup( id:$id, description:\"no retention named\" )", {{"id", groupId}}) );
	}
	//Two edits' rows are read in either order:  the figure of the later read stands, whichever is handed in last.
	TEST_F( HistGroupTests, AnOlderReadsRetentionIsDropped ){
		let created = CreateGroup( "retention-order", nullopt, nullopt );
		let groupId = Id( created );
		absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
		let guid = Json::AsString( Json::AsObject(created), "guid" );
		auto& host = HistHost::Instance();
		auto rows = BlockAwait<HistRowsAwait<HistGroupRow>,vector<HistGroupRow>>( SelectHistGroups({.Key=DB::Key{(uint)groupId}}) );
		ASSERT_EQ( rows.size(), 1u );
		auto& row = rows.front();
		let older = host.NextRead(), newer = host.NextRead();
		row.Retention = "P2Y";
		host.Retain( row, newer );
		row.Retention = "P30D";
		host.Retain( row, older );
		EXPECT_EQ( host.Historian()->Retained(guid), (Chrono::Period{.Months=years{2}}) );
		row.Retention = nullopt;
		host.Retain( row, older );
		EXPECT_EQ( host.Historian()->Retained(guid), (Chrono::Period{.Months=years{2}}) ) << "nor does an older read clear it";
		Mutate( "updateHistGroup( id:$id, retention:\"P90D\" )", {{"id", groupId}} );
		EXPECT_EQ( host.Historian()->Retained(guid), (Chrono::Period{.Days=days{90}}) ) << "an edit since reads later";
	}
	//A row edited by hand to a retention the historian can't read keeps every day, the longest age, with an Error:
	//hist.retention's could remove days the row meant to keep.
	TEST_F( HistGroupTests, AnUnreadableRetentionKeepsEveryDay ){
		let created = CreateGroup( "retention-unread", nullopt, nullopt );
		let groupId = Id( created );
		absl::Cleanup purgeGroup = [=]{ Purge( "HistGroup", groupId ); };
		let guid = Json::AsString( Json::AsObject(created), "guid" );
		DS()->ExecuteSync( DB::Sql{Ƒ("update {} set retention=? where hist_group_id=?", GetViewPtr(HistTable::Groups)->DBName), {DB::Value{string{"P1D"}}, DB::Value{(uint)groupId}}} );
		Mutate( "updateHistGroup( id:$id, description:\"edited\" )", {{"id", groupId}} );
		EXPECT_EQ( HistHost::Instance().Historian()->Retained(guid), (Chrono::Period{.Months=years{9'999}}) );
	}
}