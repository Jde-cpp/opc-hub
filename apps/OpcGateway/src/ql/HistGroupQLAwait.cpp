#include "HistGroupQLAwait.h"
#include <boost/uuid/random_generator.hpp>
#include <jde/fwk/str.h>
#include <jde/access/Authorize.h>
#include <jde/db/meta/Table.h>
#include <jde/ql/ops/MutationAwait.h>
#include "../flows/FlowHost.h"
#include "../GatewayAppClient.h"
#include "../hist/HistHost.h"

#define let const auto
namespace Jde::Opc::Gateway{
	using QL::EMutationQL;
	using namespace HistTable;

	Ω histTable( const QL::MutationQL& m )ι->bool{
		let table = m.TableName();
		return table==Groups || table==GroupNodes || table==Templates || table==TemplateNodes;
	}
	α HistGroupMAwait::IsApplicable( const QL::MutationQL& m )ι->bool{
		using enum EMutationQL;
		return m.CommandName==ResolveCommand || ( histTable(m) && (m.Type==Create || m.Type==Update || m.Type==Delete || m.Type==Restore || m.Type==Purge) );
	}
	α HistGroupMAwait::Test( QL::MutationQL& m, QL::Creds executer, SL sl )->up<TAwait<jvalue>>{
		return IsApplicable( m ) ? mu<HistGroupMAwait>( move(m), move(executer), sl ) : nullptr;
	}

	[[noreturn]] Ω refuse( string what, SL sl )ε->void{ throw Exception{ sl, ExceptionArgs{EHttpStatus::BadRequest}, "{}", move(what) }; }
	//Whether `by` may read the group its guid keys (spec *Authorization*), as historyGroups asks before it lists one
	//(HistGroupInfoQLAwait):  a refusal or an answer names the group that holds a node only to a caller who may read it.  The rest
	//learn its id, which says nothing of the group.
	Ω mayRead( str guid, UserPK by, SL sl )ε->bool{
		return AppClient()->Acl()->Check( "gateway", "histGroups", guid, Access::ERights::Read, by, sl ).has_value();
	}

	//What the library or the tables would refuse, before anything is written.
	Ω check( const QL::MutationQL& m, SL sl )ε->void{
		using enum EMutationQL;
		if( m.Type!=Create && m.Type!=Update )
			return;
		let table = m.TableName();
		let args = m.ExtrapolateVariables();
		HistThresholdColumns::FromJson( args, sl ).Check( sl );
		//A group's own age, as hist.retention spells one, which the host reads at every start:  null and "" are none.
		if( let p = table==Groups ? args.if_contains("retention") : nullptr; p && !p->is_null() ){
			if( !p->is_string() )
				refuse( Ƒ("retention must be an age's text, P90D or P1Y6M, not {}.", serialize(*p)), sl );
			if( let text = p->get_string(); text.size() ){
				if( text.size()>16 )
					refuse( Ƒ("retention '{}' is longer than its column's 16 characters.", text), sl );
				try{
					Chrono::ToAge( text, sl );
				}
				catch( const Exception& e ){
					e.SetLevel( ELogLevel::Debug );//said by the refusal.
					refuse( Ƒ("retention is not an age:  {}", e.what()), sl );
				}
			}
		}
		if( m.Type==Create ){
			let require = [&]( sv name ){
				if( let p = args.if_contains(name); !p || p->is_null() )
					refuse( Ƒ("{} is required.", name), sl );
			};
			let requireId = [&]( sv name ){
				require( name );
				if( let& id = args.at(name); !id.try_to_number<uint32>() )
					refuse( Ƒ("{} is a row's id, not {}.", name, serialize(id)), sl );
			};
			if( table==Groups )
				requireId( "serverConnectionId" );
			else if( table==GroupNodes ){
				requireId( "histGroupId" );
				require( "node" );
			}
			else if( table==TemplateNodes ){
				require( "path" );
				ParseHistPath( Json::AsSV(args, "path"), sl );
			}
		}
		else{
			vector<sv> fixed;
			if( table==Groups )
				fixed = { "guid", "serverConnectionId", "histTemplateId", "root" };
			else if( table==GroupNodes )
				fixed = { "node", "histGroupId", "serverConnectionId", "histTemplateNodeId" };
			else if( table==TemplateNodes )
				fixed = { "path", "histTemplateId" };
			for( let name : fixed ){
				if( args.contains(name) )
					refuse( Ƒ("{} can't change:  purge the row and create it again.", name), sl );
			}
		}
	}
	//A purge's live side, which runs before the statement:  the row's children and its group's files go first.  guid:  a group's,
	//read while its row is here, for after.
	Ω before( const QL::MutationQL& m, UserPK by, string& guid, SL sl )ε->optional<AnyVoidTask>{
		if( m.Type!=EMutationQL::Purge )
			return nullopt;
		auto& host = HistHost::Instance();
		let table = m.TableName();
		let pk = MutationRowId( m, sl );
		if( table==Groups )
			return host.GroupPurging( pk, by, guid );
		if( table==GroupNodes )
			return host.NodePurging( pk, by );
		if( table==TemplateNodes )
			return host.TemplateNodePurging( pk, by );
		return host.TemplatePurging( pk, by, sl );
	}
	//The live side of a row written:  result is the stock op's, an insert's new id among it;  guid, a purged group's (before);
	//retained, the group whose retention an update named (Query), for a row GroupEdited then can't read.
	Ω after( const QL::MutationQL& m, const jvalue& result, UserPK by, str guid, string retained, SL sl )ε->optional<AnyVoidTask>{
		using enum EMutationQL;
		auto& host = HistHost::Instance();
		let table = m.TableName();
		if( m.Type==Purge ){
			if( table==Groups && guid.size() )
				return host.GroupPurged( guid );
		}
		else if( m.Type==Create ){
			let row = result.is_array() && result.get_array().size() ? result.get_array()[0].if_object() : nullptr;
			let pk = row ? Json::FindNumber<uint32>( *row, "id" ).value_or( 0 ) : 0;
			THROW_IFSL( !pk && table!=Templates, "'{}' answered no id:  {}", m.CommandName, serialize(result) );
			if( table==Groups )
				return host.GroupCreated( pk, by );
			if( table==GroupNodes )
				return host.NodeCreated( pk, by );
			if( table==TemplateNodes )
				return host.TemplateNodeCreated( pk, by );
		}
		else if( table==Groups ){
			auto key = m.GetKey( sl );
			if( m.Type==Update )
				return host.GroupEdited( key, move(retained) );
			if( m.Type==Delete )
				return host.GroupDeleted( key, by );
			if( m.Type==Restore )
				return host.GroupRestored( key, by );
		}
		else if( m.Type==Update && table==GroupNodes ){
			let pk = MutationRowId( m, sl );
			return host.NodeEdited( pk );
		}
		else if( m.Type==Update && table==TemplateNodes ){
			let pk = MutationRowId( m, sl );
			return host.TemplateNodeEdited( pk );
		}
		return nullopt;
	}

	Ω toJson( const optional<QL::TableQL>& request, const vector<HistResolved>& resolved )ι->jvalue{
		jobject y;
		if( let nodesQL = request ? request->FindTable("nodes") : nullptr; nodesQL ){
			let wantMember = nodesQL->FindColumn( "templateNode" ), wantPath = nodesQL->FindColumn( "path" ), wantStatus = nodesQL->FindColumn( "status" );
			let wantNode = nodesQL->FindColumn( "node" ) || nodesQL->FindTable( "node" );
			let holderQL = nodesQL->FindTable( "holder" );
			let wantHolder = holderQL || nodesQL->FindColumn( "holder" );
			jarray rows; rows.reserve( resolved.size() );
			for( let& r : resolved ){
				jobject row;
				if( wantMember )
					row["templateNode"] = r.TemplateNode;
				if( wantPath )
					row["path"] = r.Path;
				if( wantNode )
					row["node"] = r.Node ? jvalue{ r.Node->ToJson() } : jvalue{};
				if( wantStatus )
					row["status"] = r.Status;
				if( wantHolder ){
					jvalue holder;
					if( r.Holder ){
						jobject h;
						if( !holderQL || holderQL->FindColumn("id") )
							h["id"] = *r.Holder;
						if( !holderQL || holderQL->FindColumn("name") )
							h["name"] = r.HolderName.size() ? jvalue{ r.HolderName } : jvalue{};
						holder = move( h );
					}
					row["holder"] = move( holder );
				}
				rows.push_back( move(row) );
			}
			y["nodes"] = move( rows );
		}
		return y;
	}

	α HistGroupMAwait::Query()ι->TAwait<jvalue>::Task{
		try{
			jvalue y;
			if( _query.CommandName==ResolveCommand ){
				let group = _query.AsNumber<HistGroupPK>( "group", _sl );
				//The gate, as HistHost::Gate keys it, by the row rather than a host:  a deleted group resolves too, as does one without the
				//historian.  A group that doesn't exist is gated by the table's row, as one with no row of its own is, and Resolve then refuses it.
				auto groups = co_await Any( SelectHistGroups({.Key=DB::Key{(uint)group}, .IncludeDeleted=true}) );
				AppClient()->Acl()->Test( "gateway", "histGroups", groups.empty() ? string{} : groups.front().Guid, Access::ERights::Update, UserPK(), _sl );
				auto resolved = co_await HistHost::Instance().Resolve( group, UserPK(), _sl );
				FlowHost::Instance().GroupChanged( group );//a member may have resolved to a node a flow reads or writes.
				for( auto& r : resolved ){
					if( r.Holder && !mayRead(r.HolderGuid, UserPK(), _sl) )
						r.HolderName.clear();
				}
				y = toJson( _query.ResultRequest, resolved );
			}
			else{
				_query.DBTable->Authorize( QL::StockRights(_query.Type), UserPK(), _sl );//asked first:  a create spells its node through the server, and a purge's live side runs before the statement.
				check( _query, _sl );
				string retained;//the guid of a group whose retention an update names.
				if( _query.Type==EMutationQL::Update && _query.TableName()==Groups && _query.Args.contains("retention") ){
					//A figure removes the group's days past it, so it needs Delete as well, on the group's own row as Gate keys it, and
					//plainly, as a table edit's right is:  an unenforced resource passes.  By its id alone:  the stock update finds its row by
					//a name before a slug, so another key could test one group's row and write another's.
					let id = _query.FindId<uint>();
					if( !id )
						refuse( "An update that names retention needs the group's id:  its Delete right is asked by the row.", _sl );
					auto groups = co_await Any( SelectHistGroups({.Key=DB::Key{*id}, .IncludeDeleted=true}) );
					if( groups.size() )
						retained = groups.front().Guid;
					AppClient()->Acl()->Test( "gateway", "histGroups", retained, Access::ERights::Delete, UserPK(), _sl );
				}
				jobject spelled;//the columns spelled here, which the result carries over what the caller sent.
				optional<HistGroupRow> nodeGroup;//a hist_group_nodes create's group, for a refusal to say which group holds the node.
				if( _query.Type==EMutationQL::Create && _query.TableName()==Groups ){
					let connection = _query.AsNumber<ServerCnnctnPK>( "serverConnectionId", _sl );
					spelled["guid"] = Jde::ToString( boost::uuids::random_generator{}() );
					if( let root = _query.FindPtr("root"); root && !root->is_null() ){
						auto node = ParseHistNode( *root, _sl );
						spelled["root"] = node.namespaceUri.length ? HistNodeText( node ) : co_await SpellAwait{ move(node), connection, _sl };
					}
				}
				else if( _query.Type==EMutationQL::Create && _query.TableName()==GroupNodes ){
					let groupId = _query.AsNumber<HistGroupPK>( "histGroupId", _sl );
					auto groups = co_await Any( SelectHistGroups({.Key=DB::Key{(uint)groupId}, .IncludeDeleted=true}) );
					if( groups.empty() )
						throw Exception{ _sl, ExceptionArgs{EHttpStatus::NotFound}, "Group {} not found.", groupId };
					let& group = groups.front();
					if( let connection = _query.TryNumber<ServerCnnctnPK>("serverConnectionId"); connection && *connection!=group.Connection )
						refuse( Ƒ("serverConnectionId {} isn't group {}'s, {}:  a group never spans servers.", *connection, groupId, group.Connection), _sl );
					spelled["serverConnectionId"] = group.Connection;
					auto node = ParseHistNode( _query.As<jvalue>("node", _sl), _sl );
					spelled["node"] = node.namespaceUri.length ? HistNodeText( node ) : co_await SpellAwait{ move(node), group.Connection, _sl };
					nodeGroup = group;
				}
				else if( _query.Type==EMutationQL::Create && _query.TableName()==TemplateNodes ){//one spelling, so (hist_template_id, path) is the member's key.
					auto path = ParseHistPath( _query.As<jstring>("path", _sl), _sl );
					for( auto& segment : path )
						segment.Id = nullopt;//browse names from the root:  no node's id.
					spelled["path"] = HistPathText( path );
				}
				for( let& [key,value] : spelled )
					_query.Args[key] = value;

				string purgedGuid;
				if( auto work = before(_query, UserPK(), purgedGuid, _sl); work )
					co_await *work;
				std::exception_ptr conflict;//a hist_group_nodes create's 409, for the row that holds the node to explain:  no co_await in a handler.
				try{
					y = co_await QL::MutationAwait{ QL::MutationQL{_query}, _creds, nullptr, _sl };//the stock op:  no QL, so nothing routes it back here.
				}
				catch( const runtime_error& e ){
					let p = dynamic_cast<const Exception*>( &e );
					if( !nodeGroup || !p || p->HttpStatus()!=EHttpStatus::Conflict )//HttpStatus, not _statusCode:  a DBException derives its 409.
						throw;
					conflict = std::current_exception();
				}
				//The unique (connection, node) index, asked once it has refused the row, so the refusal names the group that holds the node
				//(spec *Templates*) where the database's names the index - a create that succeeds asks nothing, and one that lost a race to a
				//concurrent create is explained too.  A Conflict no row explains, a foreign key or another constraint, is the database's.
				if( conflict ){
					let& group = *nodeGroup;
					let text = Json::AsSV( spelled, "node" );
					let found = co_await SelectNodeHolder( group, string{text} );
					if( found.Kind==NodeHolder::EKind::None )
						std::rethrow_exception( conflict );
					let& holder = *found.Row;
					if( found.Kind!=NodeHolder::EKind::OtherGroup )
						throw Exception{ _sl, {EHttpStatus::Conflict}, "'{}' is already in this group{} ({}), as {} (row {}).", text, mayRead(group.Guid, UserPK(), _sl) ? Ƒ(", '{}'", group.Name) : string{}, group.Id, holder.TemplateNode ? Ƒ("template member {}", *holder.TemplateNode) : string{"an ad hoc node"}, holder.Id };
					auto holderGroups = co_await Any( SelectHistGroups({.Key=DB::Key{(uint)holder.Group}, .IncludeDeleted=true}) );//its guid keys its access row;  one purged meanwhile has no row, and no name to give.
					if( holderGroups.empty() || !mayRead(holderGroups.front().Guid, UserPK(), _sl) )
						throw Exception{ _sl, {EHttpStatus::Conflict}, "'{}' is already in group {} on this connection:  a node belongs to one group per server.", text, holder.Group };
					throw Exception{ _sl, {EHttpStatus::Conflict}, "'{}' is already in group '{}' ({}) on this connection:  a node belongs to one group per server.{}", text, holderGroups.front().Name, holder.Group, holderGroups.front().Deleted ? "  That group is deleted:  restore it, or purge it to free its nodes." : "" };
				}
				if( auto work = after(_query, y, UserPK(), purgedGuid, move(retained), _sl); work )
					co_await *work;
				//A flow's node is admitted by the group that holds it (flows spec *Rights*), which no access event reports:  a node that
				//joined or left, a group deleted, restored or purged.  The group where the mutation names it, else 0:  a member's purge.
				if( let table = _query.TableName(); table==Groups || table==GroupNodes )
					FlowHost::Instance().GroupChanged( table==GroupNodes ? _query.TryNumber<HistGroupPK>("histGroupId").value_or(0) : _query.FindId<HistGroupPK>().value_or(0) );
				if( auto row = spelled.size() && y.is_array() && y.get_array().size() ? y.get_array()[0].if_object() : nullptr; row ){
					for( let& [key,value] : spelled )
						(*row)[key] = value;
				}
			}
			Resume( move(y) );
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}
}
namespace Jde::Opc{
	α Gateway::MutationRowId( const QL::MutationQL& m, SL sl )ε->uint32{
		let id = m.FindId<uint32>();
		if( !id )
			refuse( Ƒ("'{}' needs the row's id.", m.CommandName), sl );
		return *id;
	}
}