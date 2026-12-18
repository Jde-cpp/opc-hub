#include "HistHost.h"
#include <jde/fwk/co/BlockAwait.h>
#include <jde/fwk/settings.h>
#include <jde/fwk/co/AllAwait.h>
#include <jde/access/Authorize.h>
#include <jde/db/IDataSource.h>
#include <jde/db/meta/Table.h>
#include <jde/ql/LocalQL.h>
#include <jde/opc/UAException.h>
#include "../async/ConnectAwait.h"
#include "../async/NamespacesAwait.h"
#include "../async/Subscriptions.h"
#include "../async/TranslateBrowsePathsAwait.h"
#include "../GatewayAppClient.h"
#include "../ql/GatewayQL.h"
#include "../types/ServerCnnctn.h"
#include "../UAClient.h"

#define let const auto
namespace Jde::Opc::Gateway{
	constexpr ELogTags _tags{ (ELogTags)EOpcLogTags::Opc };
	using Opc::Hist::Thresholds;

	α HistResolveAwait::Suspend()ι->void{ HistHost::Instance().Resolving( *this ); }

	α HistHost::Instance()ι->HistHost&{
		static HistHost instance;
		return instance;
	}
	α HistHost::Start()ε->void{
		let hist = Settings::FindObject( "/gateway/hist" );
		if( !hist ){
			INFO( "No '/gateway/hist':  this gateway keeps no history of its own." );
			return;
		}
		auto historian = ms<Opc::Hist::Historian>( Opc::Hist::Settings{*hist, Process::AppDataFolder()/"logs"/"hist"/"opc-gateway"}, Opc::Hist::SystemClock(), true );//the groups' retention comes from the load.
		{
			lg _{ _retainMutex };
			_retained.clear();//an earlier historian's.
		}
		{
			lg _{ _mutex };
			_historian = historian;
		}
		if( !historian->Enabled() )//the library said why, as Critical.
			return;
		struct LoadAwait final : AnyVoidAwait{
			LoadAwait( HistHost& host )ι:_host{ host }{}
			α Suspend()ι->void override{ _host.Loading( *this ); }
			HistHost& _host;
		};
		BlockAwait( LoadAwait{*this} );
	}
	α HistHost::Stop()ι->void{
		vector<sp<HistGroupHost>> hosts;
		sp<Opc::Hist::Historian> historian;
		{
			lg _{ _mutex };
			_stopped = true;
			for( auto&& [_,host] : _groups )
				hosts.push_back( host );
			_groups.clear();
			historian = move( _historian );
		}
		for( auto& host : hosts )
			host->Close();
	}
	α HistHost::TestEnabled( SL sl )Ε->void{
		sp<Opc::Hist::Historian> historian; bool stopped;
		{
			lg _{ _mutex };
			historian = _historian;
			stopped = _stopped;
		}
		if( historian && historian->Enabled() )
			return;
		const ExceptionArgs args{ EHttpStatus::ServiceUnavailable };//at Debug:  the configuration's, which the start logged, not a fault.
		if( stopped )
			throw Exception{ sl, args, "The gateway's historian has stopped." };
		if( !historian )
			throw Exception{ sl, args, "This gateway keeps no history of its own:  it has no /gateway/hist block." };
		throw Exception{ sl, args, "This gateway runs without its historian:  another process holds the lock on '{}', or it can't be made.", historian->Config().Path.string() };
	}
	α HistHost::Find( HistGroupPK id )Ι->sp<HistGroupHost>{
		lg _{ _mutex };
		auto p = _groups.find( id );
		return p==_groups.end() ? nullptr : p->second;
	}
	α HistHost::Groups()Ι->vector<sp<HistGroupHost>>{
		lg _{ _mutex };
		auto y = Reserve<sp<HistGroupHost>>( _groups.size() );
		for( let& [_,host] : _groups )
			y.push_back( host );
		return y;
	}
	α HistHost::Gate( HistGroupPK id, Access::ERights rights, bool enforced, UserPK by, SL sl )ε->sp<HistGroupHost>{
		auto host = Find( id );
		let criteria = host ? host->Guid() : string{};//none names the table's row, as Test falls back to it for a group with no row of its own.
		let acl = AppClient()->Acl();
		if( enforced )
			acl->TestEnforced( "gateway", "histGroups", criteria, rights, by, sl );
		else
			acl->Test( "gateway", "histGroups", criteria, rights, by, sl );
		TestEnabled( sl );
		if( !host )
			throw Exception{ sl, ExceptionArgs{EHttpStatus::NotFound}, "Group {} isn't one this gateway historizes.", id };
		return host;
	}
	α HistHost::Collector( const ServerCnnctnNK& slug )Ι->Credential{
		Credential cred{ Crypto::PublicKey{} };
		if( let credentials = Settings::FindObject(Ƒ("/gateway/hist/credentials/{}", slug)); credentials ){
			if( let user = Json::FindSV(*credentials, "user"); user )
				cred = Credential{ User{string{*user}, string{Json::FindDefaultSV(*credentials, "password")}} };
		}
		return Credential::Collector( move(cred) );
	}
	α HistHost::Writer( UserPK by )Ι->Opc::Hist::Writer{
		let acl = AppClient()->Acl();
		return { by, acl ? acl->UserName( by ) : std::to_string( by.Value ) };
	}

	α SlugAwait::Execute()ι->VoidTask{
		try{
			auto connections = co_await Any( ServerCnnctnAwait{DB::Key{(uint)_connection}, true} );
			if( connections.empty() )
				throw Exception{ _sl, ExceptionArgs{EHttpStatus::NotFound}, "Connection {} not found.", _connection };
			Resume( move(connections.front().Slug) );
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}
	α SpellAwait::Execute()ι->VoidTask{
		try{
			let slug = co_await SlugAwait{ _connection, _sl };
			ConnectAwait connect{ string{slug}, HistHost::Instance().Collector(slug) };//an lvalue:  ConnectAwait is neither copied nor moved.
			auto client = co_await Any( connect );
			let namespaces = co_await Any( NamespacesAwait{client} );
			let expanded = namespaces.ToExNodeId( _node.nodeId );
			if( !expanded )
				throw Exception{ _sl, ExceptionArgs{EHttpStatus::BadRequest}, "'{}' names namespace index {}, which '{}' doesn't have.", _node.ToString(), _node.NsIndex(), slug };
			Resume( HistNodeText(*expanded) );
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}
	Ω memberOf( const flat_map<HistTemplateNodePK,HistTemplateNodeRow>& members, optional<HistTemplateNodePK> id )ι->const HistThresholdColumns*{
		let row = FindHistTemplateNode( members, id );
		return row ? &row->Thresholds : nullptr;
	}

	α HistHost::Load( const HistGroupRow& row, const vector<HistGroupNodeRow>& nodes, const flat_map<HistTemplateNodePK,HistTemplateNodeRow>& members, str slug, SL sl )ε->sp<HistGroupHost>{
		sp<Opc::Hist::Historian> historian;
		{
			lg _{ _mutex };
			THROW_IFSL( _stopped || !_historian, "The historian has stopped." );
			historian = _historian;
		}
		auto initial = Reserve<Opc::Hist::Member>( nodes.size() );
		auto hostMembers = Reserve<HistMember>( nodes.size() );
		for( let& node : nodes ){
			let thresholds = ResolveThresholds( node.Thresholds, memberOf(members, node.TemplateNode), row.Thresholds );
			initial.push_back( {node.Node, HistGroupHost::ForGroup(thresholds), node.Id} );
			hostMembers.push_back( {node.Id, node.Node, thresholds, node.Attributes} );
		}
		auto group = historian->AddGroup( {.Name=row.Guid, .Indexes=Opc::Hist::EIndexes::Host, .PublishingInterval=_publishingInterval}, move(initial), sl );//what the create asks for;  the host hears the server's revised one with its first request (RunsAt).
		auto host = ms<HistGroupHost>( row, slug, move(group), move(hostMembers), Collector(slug), historian->Time() );
		{
			lg _{ _mutex };
			THROW_IFSL( _stopped, "The historian has stopped." );//during AddGroup:  the group goes with the historian when this lets go of it.
			_groups.insert_or_assign( row.Id, host );
			host->Listen( _listener.lock() );
		}
		if( auto listener = Listener(); listener )
			listener->GroupLoaded( *host );
		return host;
	}
	α HistHost::Listen( wp<IHistListener> listener )ι->void{
		lg _{ _mutex };
		_listener = move( listener );
		let strong = _listener.lock();
		for( let& [_, host] : _groups )
			host->Listen( strong );
	}
	α HistHost::Remove( HistGroupPK id, optional<Opc::Hist::Writer> by, SL sl )ι->sp<HistGroupHost>{
		sp<HistGroupHost> host; sp<Opc::Hist::Historian> historian;
		{
			lg _{ _mutex };
			if( auto p = _groups.find(id); p!=_groups.end() ){
				host = move( p->second );
				_groups.erase( p );
			}
			historian = _historian;//set while _groups holds anything:  Stop clears both under this lock.
		}
		if( !host )
			return host;
		if( auto listener = Listener(); listener )
			listener->GroupRemoved( id );
		try{
			historian->RemoveGroup( host->Guid(), move(by), sl );
		}
		catch( const runtime_error& e ){
			ERR( "[{}]Could not remove the group:  {}", host->Guid(), e.what() );
		}
		host->Close();
		return host;
	}

	Ω everyDay()ι->Chrono::Period{ return { .Months=years{9'999} }; }
	//A row's retention, its own age:  one it can't read, a row edited by hand, keeps every day, as the longest age.  hist.retention's
	//could remove days the row meant to keep.
	Ω retention( const HistGroupRow& row )ι->optional<Chrono::Period>{
		if( !row.Retention )
			return nullopt;
		try{
			return Chrono::ToAge( *row.Retention );
		}
		catch( const Exception& e ){
			e.SetLevel( ELogLevel::Debug );//said here, with the row.
			ERR( "[{}]Group '{}' ({}) keeps every day:  its retention, '{}', is not an age.  {}", row.Guid, row.Name, row.Id, *row.Retention, e.what() );
			return everyDay();
		}
	}
	α HistHost::Retain( const HistGroupRow& row, uint read )ι->void{ Retain( row.Guid, retention(row), read ); }
	α HistHost::Retain( str guid, optional<Chrono::Period> age, uint read )ι->void{
		auto historian = Historian();
		if( !historian )
			return;
		lg _{ _retainMutex };
		auto& last = _retained.try_emplace( guid ).first->second;
		if( read<last )
			return;
		last = read;
		historian->Retain( guid, age );
	}

	α HistHost::Loading( AnyVoidAwait& await )ι->VoidTask{
		try{
			auto [groups, nodes, memberRows, connections] = co_await All( SelectHistGroups({.IncludeDeleted=true}), SelectHistGroupNodes(), SelectHistTemplateNodes(), ServerCnnctnAwait{nullopt, true} );//at once (#345):  none needs another's rows.
			//Every row's retention, a deleted group's too, before a group is loaded:  the library sets no sweep until it has them, so one
			//that fails here removes nothing.  But a group's that an edit has handed in:  it read the row after the select above did.
			if( auto historian = Historian(); historian ){
				flat_map<string,Chrono::Period,std::less<>> figures;
				lg _{ _retainMutex };
				for( let& group : groups ){
					if( _retained.contains(group.Guid) )
						continue;
					if( let age = retention(group); age )
						figures.emplace( group.Guid, *age );
				}
				historian->Retain( move(figures) );
			}
			auto members = HistTemplateNodesById( move(memberRows) );
			flat_map<ServerCnnctnPK,string> slugs;
			for( auto& connection : connections )
				slugs.emplace( connection.Id, move(connection.Slug) );
			uint loaded{}, live{};
			for( let& group : groups ){
				if( group.Deleted )
					continue;
				++live;
				vector<HistGroupNodeRow> own;
				for( let& node : nodes ){
					if( node.Group==group.Id )
						own.push_back( node );
				}
				let slug = slugs.find( group.Connection );
				if( slug==slugs.end() ){
					ERR( "[{}]Group '{}' names connection {}, which doesn't exist - not loaded.", group.Guid, group.Name, group.Connection );
					continue;
				}
				try{
					Load( group, own, members, slug->second, SRCE_CUR )->Subscribe();
					++loaded;
				}
				catch( const runtime_error& e ){
					ERR( "[{}]Group '{}' could not be loaded:  {}", group.Guid, group.Name, e.what() );
				}
			}
			INFO( "Historian:  {} of {} groups loaded, {} nodes.", loaded, live, nodes.size() );
			await.Resume();
		}
		catch( runtime_error& e ){
			await.ResumeExp( move(e) );
		}
	}

	α HistHost::Resolving( HistResolveAwait& await )ι->VoidTask{
		try{
			vector<HistResolved> y;
			auto groups = co_await Any( SelectHistGroups({.Key=DB::Key{(uint)await.Group}, .IncludeDeleted=true}) );
			if( groups.empty() )
				throw Exception{ await.Source(), ExceptionArgs{EHttpStatus::NotFound}, "Group {} not found.", await.Group };
			let& group = groups.front();
			if( !group.Template ){
				await.Resume( move(y) );
				co_return;
			}
			auto members = co_await Any( SelectHistTemplateNodes({.Template=group.Template}) );
			auto existing = co_await Any( SelectHistGroupNodes({.Group=group.Id}) );
			flat_map<HistTemplateNodePK,const HistGroupNodeRow*> resolved;
			for( let& row : existing ){
				if( row.TemplateNode )
					resolved.emplace( *row.TemplateNode, &row );
			}
			vector<uint> pending;
			y.reserve( members.size() );
			for( uint i=0; i<members.size(); ++i ){
				let& member = members[i];
				if( auto p = resolved.find(member.Id); p!=resolved.end() )
					y.push_back( {member.Id, member.Path, p->second->Node, UA_STATUSCODE_GOOD} );
				else{
					y.push_back( {member.Id, member.Path, nullopt, UA_STATUSCODE_BADNOMATCH} );
					pending.push_back( i );
				}
			}
			if( pending.size() ){
				let slug = co_await SlugAwait{ group.Connection };
				sp<UAClient> client; Namespaces namespaces;
				try{
					ConnectAwait connect{ string{slug}, Collector(slug) };//an lvalue:  ConnectAwait is neither copied nor moved.
					client = co_await Any( connect );
					namespaces = co_await Any( NamespacesAwait{client} );
				}
				catch( const runtime_error& e ){
					let ua = dynamic_cast<const UAException*>( &e );
					let status = ua && ua->HasCode() ? (StatusCode)ua->Code() : (StatusCode)UA_STATUSCODE_BADSERVERNOTCONNECTED;
					WARN( "[{}]{} members of template {} can't be resolved on '{}':  {}", group.Guid, pending.size(), *group.Template, slug, e.what() );
					for( let i : pending )
						y[i].Status = status;
					await.Resume( move(y) );
					co_return;
				}
				let root = group.Root ? namespaces.ToNodeId( *group.Root ) : optional<NodeId>{ NodeId::ObjectsFolder() };
				if( !root )
					WARN( "[{}]The root '{}' names a namespace '{}' doesn't have.", group.Guid, group.Root->ToString(), slug );
				vector<UABrowsePath> paths; vector<uint> pathMembers;
				for( let i : pending ){
					auto& result = y[i];
					if( !root ){
						result.Status = UA_STATUSCODE_BADNODEIDUNKNOWN;
						continue;
					}
					vector<BrowseSegment> segments; bool spelled{ true };
					for( let& segment : ParseHistPath(result.Path, SRCE_CUR) ){
						let ns = namespaces.Index( segment.Uri );
						if( !ns ){
							WARN( "[{}]Template member {} names namespace '{}', which '{}' doesn't have.", group.Guid, result.TemplateNode, segment.Uri, slug );
							spelled = false;
							break;
						}
						segments.push_back( {*ns, segment.Name} );
					}
					if( !spelled ){
						result.Status = UA_STATUSCODE_BADNOMATCH;
						continue;
					}
					paths.emplace_back( segments, *root );
					pathMembers.push_back( i );
				}
				if( paths.size() ){
					TranslateBrowsePathsAwait translate{ move(paths), client };
					auto answers = co_await Any( translate );
					for( uint k=0; k<answers.size(); ++k ){
						auto& result = y[pathMembers[k]];
						let& answer = answers[k];
						if( !answer ){
							result.Status = answer.error();
							INFO( "[{}]Template member {} {} doesn't resolve from '{}':  {}.", group.Guid, result.TemplateNode, result.Path, root->ToString(), UAException::Message(answer.error()) );
							continue;
						}
						auto node = answer->namespaceUri.length ? optional<ExNodeId>{ answer.value() } : namespaces.ToExNodeId( answer->nodeId );
						if( !node ){
							result.Status = UA_STATUSCODE_BADNODEIDUNKNOWN;
							continue;
						}
						let text = HistNodeText( *node );
						optional<string> conflict;//the create's error, for the row that holds the node to explain:  no co_await in a handler.
						try{
							auto create = QL().Query( "createHistGroupNode( histGroupId:$group, serverConnectionId:$connection, node:$node, histTemplateNodeId:$member ){ id }",
								jobject{ {"group", group.Id}, {"connection", group.Connection}, {"node", text}, {"member", result.TemplateNode} }, await.By );
							co_await Any( *create );
							result.Node = move( *node );
							result.Status = UA_STATUSCODE_GOOD;
						}
						catch( const runtime_error& e ){//the member's status, not the resolve's:  a group create's row is already written.
							let p = dynamic_cast<const Exception*>( &e );
							let http = p ? p->HttpStatus() : EHttpStatus::InternalServerError;//HttpStatus, not _statusCode:  a DBException derives its 409.
							if( http==EHttpStatus::Conflict )
								conflict = e.what();
							else{
								result.Status = http==EHttpStatus::Unauthorized || http==EHttpStatus::Forbidden ? UA_STATUSCODE_BADUSERACCESSDENIED : UA_STATUSCODE_BADINTERNALERROR;
								WARN( "[{}]Template member {} resolved to '{}', and createHistGroupNode failed:  {}", group.Guid, result.TemplateNode, node->ToString(), e.what() );
							}
						}
						//A Conflict is the unique index, a foreign key - the group or member purged meanwhile - or another constraint, and the
						//index can be this group's own:  another member, an ad hoc row, or a concurrent resolve of this one.
						if( conflict ){
							using enum NodeHolder::EKind;
							let holder = co_await SelectNodeHolder( group, text, result.TemplateNode );
							if( holder.Kind==None ){
								result.Status = UA_STATUSCODE_BADINTERNALERROR;
								WARN( "[{}]Template member {} resolved to '{}', and createHistGroupNode failed:  {}", group.Guid, result.TemplateNode, node->ToString(), *conflict );
							}
							else if( holder.Kind==OtherGroup ){
								result.Status = UA_STATUSCODE_BADNODEIDEXISTS;
								result.Holder = holder.Row->Group;
								WARN( "[{}]Template member {} resolved to '{}', which group {} holds.", group.Guid, result.TemplateNode, node->ToString(), holder.Row->Group );
							}
							else if( holder.Kind==SameMember ){//a concurrent resolve made the row.
								result.Node = move( *node );
								result.Status = UA_STATUSCODE_GOOD;
							}
							else{
								result.Status = UA_STATUSCODE_BADNODEIDEXISTS;
								result.Holder = group.Id;
								WARN( "[{}]Template member {} resolved to '{}', which this group holds as {}.", group.Guid, result.TemplateNode, node->ToString(), holder.Row->TemplateNode ? Ƒ("member {}", *holder.Row->TemplateNode) : string{"an ad hoc node"} );
							}
						}
					}
				}
			}
			//The holders' names and guids, deleted groups among them:  a deleted group keeps its rows.  This group's are its row's;
			//another's are asked once, by its id, rather than every group on the gateway read for one or two.
			flat_map<HistGroupPK,std::pair<string,string>> holderRows{ {group.Id, {group.Name, group.Guid}} };
			for( auto& r : y ){
				if( !r.Holder )
					continue;
				auto holder = holderRows.find( *r.Holder );
				if( holder==holderRows.end() ){
					auto holders = co_await Any( SelectHistGroups({.Key=DB::Key{(uint)*r.Holder}, .IncludeDeleted=true}) );
					holder = holderRows.emplace( *r.Holder, holders.size() ? std::pair{holders.front().Name, holders.front().Guid} : std::pair<string,string>{} ).first;
				}
				r.HolderName = holder->second.first;
				r.HolderGuid = holder->second.second;
			}
			await.Resume( move(y) );
		}
		catch( runtime_error& e ){
			await.ResumeExp( move(e) );
		}
	}

	Ω summarize( sv guid, const vector<HistResolved>& resolved )ι->void{
		let good = std::ranges::count_if( resolved, []( let& r ){ return r.Status==UA_STATUSCODE_GOOD; } );
		if( resolved.size() )
			INFO( "[{}]{} of {} template members resolved.", guid, good, resolved.size() );
	}
	α HistHost::GroupCreated( HistGroupPK id, UserPK by )ι->AnyVoidTask{
		string guid;
		if( Enabled() ){
			let read = NextRead();
			auto rows = co_await Any( SelectHistGroups({.Key=DB::Key{(uint)id}}) );
			THROW_IF( rows.empty(), "hist_groups row {} not found.", id );
			let& row = rows.front();
			Retain( row, read );
			let slug = co_await SlugAwait{ row.Connection };
			Load( row, {}, {}, slug, SRCE_CUR );
			guid = row.Guid;
			INFO( "[{}]Group '{}' created on '{}'.", row.Guid, row.Name, slug );
		}
		summarize( guid, co_await Resolve(id, by) );
	}
	α HistHost::GroupEdited( DB::Key key, string retained )ι->AnyVoidTask{
		let read = NextRead();
		vector<HistGroupRow> rows;
		try{
			rows = co_await Any( SelectHistGroups({.Key=key, .IncludeDeleted=true}) );
		}
		catch( const runtime_error& e ){
			if( retained.size() ){//the row holds a figure this didn't learn, and the one the library has could remove days it keeps.
				ERR( "[{}]The group keeps every day until its row is read:  its retention was edited, and the row couldn't be read after.  {}", retained, e.what() );
				Retain( retained, everyDay(), read );
			}
			throw;
		}
		if( rows.size() )
			Retain( rows.front(), read );
		auto host = rows.size() ? Find( rows.front().Id ) : nullptr;
		if( host ){
			let& row = rows.front();
			host->SetName( row.Name );
			host->SetColumns( row.Thresholds );
			auto nodes = co_await Any( SelectHistGroupNodes({.Group=row.Id}) );
			auto members = co_await SelectHistTemplateMembers( {.Template=row.Template} );
			auto thresholds = Reserve<std::pair<HistGroupNodePK,Thresholds>>( nodes.size() );
			for( let& node : nodes )
				thresholds.emplace_back( node.Id, ResolveThresholds(node.Thresholds, memberOf(members, node.TemplateNode), row.Thresholds) );
			host->SetNodeThresholds( thresholds, SRCE_CUR );
		}
	}
	α HistHost::GroupDeleted( DB::Key key, UserPK by )ι->AnyVoidTask{
		auto rows = co_await Any( SelectHistGroups({.Key=key, .IncludeDeleted=true}) );
		if( auto host = rows.size() ? Remove( rows.front().Id, Writer(by), SRCE_CUR ) : nullptr; host ){
			co_await host->Group()->Settled();//its last flush, so a restore can add the group again.
			INFO( "[{}]Group '{}' deleted.", host->Guid(), rows.front().Name );
		}
	}
	α HistHost::GroupRestored( DB::Key key, UserPK by )ι->AnyVoidTask{
		auto rows = co_await Any( SelectHistGroups({.Key=key}) );
		THROW_IF( rows.empty(), "hist_groups row '{}' not found.", key.IsPK() ? std::to_string(key.PK()) : key.NK() );
		let& row = rows.front();
		if( Enabled() ){
			auto nodes = co_await Any( SelectHistGroupNodes({.Group=row.Id}) );
			auto members = co_await SelectHistTemplateMembers( {.Template=row.Template} );
			let slug = co_await SlugAwait{ row.Connection };
			auto host = Load( row, nodes, members, slug, SRCE_CUR );
			host->Subscribe();
			INFO( "[{}]Group '{}' restored with {} nodes.", row.Guid, row.Name, nodes.size() );
		}
		summarize( row.Guid, co_await Resolve(row.Id, by) );//members its template gained while it was deleted:  TemplateNodeCreated resolves live groups only.
	}
	α HistHost::GroupPurging( HistGroupPK id, UserPK by, string& guid )ι->AnyVoidTask{
		//The key of its access row, which GroupPurged purges once the row is gone.  A deleted group is purged too, so the row's, not a host's.
		auto rows = co_await Any( SelectHistGroups({.Key=DB::Key{(uint)id}, .IncludeDeleted=true}) );
		if( rows.size() )
			guid = rows.front().Guid;
		if( auto host = Remove(id, Writer(by), SRCE_CUR); host ){
			co_await host->Group()->Settled();
		}
		let view = GetViewPtr( HistTable::GroupNodes );
		co_await Any( DS()->Execute(DB::Sql{Ƒ("delete from {} where hist_group_id=?", view->SqlName()), {DB::Value{(uint)id}}}) );
	}
	α HistHost::GroupPurged( string guid )ι->AnyVoidTask{
		Retain( guid, nullopt, NextRead() );//its files, which stay, take hist.retention.
		//Its own access row and the grants on it, through the AppServer as the resource sync writes its rows (#357):  keyed by the guid,
		//nothing else would ever purge them - the Resources page lists no criteria row.  After the group's purge has landed, so a local
		//failure leaves the group its row, and best effort:  a refusal - the gateway's login not administering an enforced `gateway`
		//root - or an AppServer out of reach leaves the row, inert, since no later group takes its guid.  Most groups have no row of
		//their own, which the AppServer answers NotFound.  The purge is published, so every subscribed authorizer drops the row and its
		//grants as it lands (Authorize::PurgeResource, #364).
		try{
			co_await Any( *AppClient()->Query<jvalue>("purgeResource( schemaName:\"gateway\", slug:\"histGroups\", criteria:$criteria )", {{"criteria", guid}}) );
			INFO( "[{}]The group's access row purged with it.", guid );
		}
		catch( const runtime_error& e ){
			if( let p = dynamic_cast<const Exception*>(&e); !p || p->HttpStatus()!=EHttpStatus::NotFound )
				WARN( "[{}]The group's access row wasn't purged with it, and stays, inert:  {}", guid, e.what() );
		}
	}
	α HistHost::NodeCreated( HistGroupNodePK id, UserPK by )ι->AnyVoidTask{
		auto rows = co_await Any( SelectHistGroupNodes({.Id=id}) );
		THROW_IF( rows.empty(), "hist_group_nodes row {} not found.", id );
		let& row = rows.front();
		if( auto host = Find(row.Group); host ){
			auto members = co_await SelectHistTemplateMembers( {.Id=row.TemplateNode} );
			let thresholds = ResolveThresholds( row.Thresholds, memberOf(members, row.TemplateNode), host->Columns() );
			host->Join( row, thresholds, Writer(by), SRCE_CUR );
		}
	}
	α HistHost::NodeEdited( HistGroupNodePK id )ι->AnyVoidTask{
		auto rows = co_await Any( SelectHistGroupNodes({.Id=id}) );
		if( auto host = rows.size() ? Find( rows.front().Group ) : nullptr; host ){
			let& row = rows.front();
			auto members = co_await SelectHistTemplateMembers( {.Id=row.TemplateNode} );
			let thresholds = ResolveThresholds( row.Thresholds, memberOf(members, row.TemplateNode), host->Columns() );
			host->SetNodeThresholds( {{row.Id, thresholds}}, SRCE_CUR );
		}
	}
	α HistHost::NodePurging( HistGroupNodePK id, UserPK by )ι->AnyVoidTask{
		auto rows = co_await Any( SelectHistGroupNodes({.Id=id}) );
		if( auto host = rows.size() ? Find( rows.front().Group ) : nullptr; host ){
			host->Leave( id, Writer(by), SRCE_CUR );
		}
	}
	α HistHost::TemplateNodeCreated( HistTemplateNodePK id, UserPK by )ι->AnyVoidTask{
		auto rows = co_await Any( SelectHistTemplateNodes({.Id=id}) );
		THROW_IF( rows.empty(), "hist_template_nodes row {} not found.", id );
		auto groups = co_await Any( SelectHistGroups({.Template=rows.front().Template}) );
		for( let& group : groups )
			summarize( group.Guid, co_await Resolve(group.Id, by) );
	}
	α HistHost::TemplateNodeEdited( HistTemplateNodePK id )ι->AnyVoidTask{
		auto members = co_await SelectHistTemplateMembers( {.Id=id} );
		auto nodes = co_await Any( SelectHistGroupNodes({.TemplateNode=id}) );
		flat_map<sp<HistGroupHost>,vector<std::pair<HistGroupNodePK,Thresholds>>> byHost;//one modify per group.
		for( let& node : nodes ){
			if( auto host = Find(node.Group); host )
				byHost[host].emplace_back( node.Id, ResolveThresholds(node.Thresholds, memberOf(members, node.TemplateNode), host->Columns()) );
		}
		for( auto&& [host,thresholds] : byHost ){
			host->SetNodeThresholds( thresholds, SRCE_CUR );
		}
	}
	α HistHost::TemplateNodePurging( HistTemplateNodePK id, UserPK by )ι->AnyVoidTask{
		auto nodes = co_await Any( SelectHistGroupNodes({.TemplateNode=id}) );
		for( let& node : nodes ){
			auto purge = QL().Query( "purgeHistGroupNode( id:$id )", jobject{{"id", node.Id}}, by );
			co_await Any( *purge );
		}
	}
	α HistHost::TemplatePurging( HistTemplatePK id, UserPK by, SL sl )ι->AnyVoidTask{
		auto groups = co_await Any( SelectHistGroups({.Template=id, .IncludeDeleted=true}) );
		if( groups.size() )
			throw Exception{ sl, ExceptionArgs{EHttpStatus::Conflict}, "Template {} is used by {} group{} - purge them first.", id, groups.size(), groups.size()==1 ? "" : "s" };
		auto members = co_await Any( SelectHistTemplateNodes({.Template=id}) );
		for( let& member : members ){
			auto purge = QL().Query( "purgeHistTemplateNode( id:$id )", jobject{{"id", member.Id}}, by );
			co_await Any( *purge );
		}
	}
}