#include <jde/opc/server/UAHistory.h>
#include <absl/synchronization/notification.h>
#include <open62541/plugin/nodestore.h>
#include <jde/opc/uatypes/DateTime.h>
#include <jde/opc/uatypes/opcHelpers.h>
#include <jde/opc/server/UAAccess.h>
#include <jde/opc/server/UASettings.h>

#define let const auto
namespace Jde::Opc::Server{
	constexpr ELogTags _tags = ( ELogTags )EOpcLogTags::Opc;

	//A callback this long is said:  every client waits on the service lock meanwhile.
	constexpr steady_clock::duration SlowRead{ 100ms };

	Ω setValue( UA_Server* server, void* context, const UA_NodeId* /*sessionId*/, void* /*sessionContext*/, const UA_NodeId* nodeId, UA_Boolean historizing, const UA_DataValue* value )ι->void{
		if( historizing && nodeId && value )
			static_cast<UAHistory*>( context )->Collect( *server, *nodeId, *value );
	}
	//The service's answer to timestamps a mode can't return, with no results (Part 4 §5.11.3, Part 11 §4.5):  Neither, or
	//a value that isn't one, and for a computed value, which has no server timestamp, Server alone (Part 13 §5.4.3.1).
	//open62541 checks none and has allocated the results.
	Ω refused( UA_HistoryReadResponse& response, UA_TimestampsToReturn timestamps, bool computed )ι->bool{
		if( timestamps==UA_TIMESTAMPSTORETURN_SOURCE || timestamps==UA_TIMESTAMPSTORETURN_BOTH || (timestamps==UA_TIMESTAMPSTORETURN_SERVER && !computed) )
			return false;
		UA_Array_delete( response.results, response.resultsSize, &UA_TYPES[UA_TYPES_HISTORYREADRESULT] );
		response.results = nullptr;
		response.resultsSize = 0;
		response.responseHeader.serviceResult = UA_STATUSCODE_BADTIMESTAMPSTORETURNINVALID;
		return true;
	}
	//A read mode's callback:  its details and data types, the member that serves it, and whether its values are computed.
	template<class TDetails, class TData, auto Member, bool Computed=false>
	Ω historyRead( UA_Server* server, void* context, const UA_NodeId* sessionId, void* sessionContext, const UA_RequestHeader* /*header*/, const TDetails* details,
		UA_TimestampsToReturn timestamps, UA_Boolean release, uint count, const UA_HistoryReadValueId* nodes, UA_HistoryReadResponse* response, TData* const* const data )ι->void{
		if( !refused(*response, timestamps, Computed) )
			(static_cast<UAHistory*>( context )->*Member)( *server, sessionId, sessionContext, *details, timestamps, release, {nodes, count}, response->results, data );
	}
	//No event history here (clients spec *Events*):  every node answers Bad_HistoryOperationUnsupported, as a node this keeps no
	//history of does, where a hook left unset has the service refuse the whole read, Bad_NotSupported.
	Ω readEvent( UA_Server*, void*, const UA_NodeId*, void*, const UA_RequestHeader*, const UA_ReadEventDetails*, UA_TimestampsToReturn, UA_Boolean, uint count, const UA_HistoryReadValueId*, UA_HistoryReadResponse* response, UA_HistoryEvent* const* const )ι->void{
		for( uint i=0; i<count && i<response->resultsSize; ++i )
			response->results[i].statusCode = UA_STATUSCODE_BADHISTORYOPERATIONUNSUPPORTED;
	}
	Ω updateData( UA_Server* server, void* context, const UA_NodeId* sessionId, void* sessionContext, const UA_RequestHeader* /*header*/, const UA_UpdateDataDetails* details, UA_HistoryUpdateResult* result )ι->void{
		static_cast<UAHistory*>( context )->UpdateData( *server, sessionId, sessionContext, *details, *result );
	}
	Ω deleteRawModified( UA_Server* server, void* context, const UA_NodeId* sessionId, void* sessionContext, const UA_RequestHeader* /*header*/, const UA_DeleteRawModifiedDetails* details, UA_HistoryUpdateResult* result )ι->void{
		static_cast<UAHistory*>( context )->DeleteRawModified( *server, sessionId, sessionContext, *details, *result );
	}

	Ω instantiated( UA_Server* server, const UA_NodeId* /*sessionId*/, void* /*sessionContext*/, const UA_NodeId* source, const UA_NodeId* parent, const UA_NodeId* /*referenceType*/, UA_NodeId* /*target*/ )ι->UA_StatusCode{
		const UA_NodeId stepped = UA_NODEID_NUMERIC( 0, UA_NS0ID_HISTORICALDATACONFIGURATIONTYPE_STEPPED );
		if( source && parent && UA_NodeId_equal(source, &stepped) )
			static_cast<UAHistory*>( UA_Server_getConfig(server)->historyDatabase.context )->Instantiated( *parent );
		return UA_STATUSCODE_GOOD;//the id is the server's to give.
	}
	//A record as HistoryRead returns it:  the timestamps asked for, and the part of an array the index range names.
	Ω toUA( const Hist::Proto::DataValue& stored, UA_TimestampsToReturn timestamps, const UA_NumericRange* range )ι->UA_DataValue{
		Value value{ (StatusCode)UA_STATUSCODE_BADDECODINGERROR };
		try{
			value = Hist::ToUA( stored );
		}
		catch( const Exception& ){//a value this build can't decode, with the times it was stored by.
			if( (value.hasSourceTimestamp = stored.has_source_ts()) )
				value.sourceTimestamp = stored.source_ts();
			if( (value.hasServerTimestamp = stored.has_server_ts()) )
				value.serverTimestamp = stored.server_ts();
		}
		if( timestamps==UA_TIMESTAMPSTORETURN_SOURCE ){
			value.hasServerTimestamp = value.hasServerPicoseconds = false;
			value.serverTimestamp = value.serverPicoseconds = 0;
		}
		else if( timestamps==UA_TIMESTAMPSTORETURN_SERVER ){
			value.hasSourceTimestamp = value.hasSourcePicoseconds = false;
			value.sourceTimestamp = value.sourcePicoseconds = 0;
		}
		if( range && value.hasValue ){
			UA_Variant part; UA_Variant_init( &part );
			let sc = UA_Variant_copyRange( &value.value, &part, *range );
			UA_Variant_clear( &value.value );
			value.value = part;
			if( sc ){
				value.hasValue = false;
				value.status = sc;
				value.hasStatus = true;
			}
		}
		UA_DataValue y = value;
		UA_DataValue_init( &value );
		return y;
	}

	namespace{
		struct IndexRange final{
			~IndexRange(){ UA_free( Value.dimensions ); }
			UA_NumericRange Value{};
		};
		//A page's values into HistoryRead's result, as toUA has them, then in the server's namespaces by the host's remap of the
		//page:  the dataValues a raw and a modified read both have.
		struct Served final{ const UA_NodeId& Node; IHistoryHost& Host; };
		Ω dataValues( UA_DataValue*& values, uint& valuesSize, const Hist::ReadResult& page, UA_TimestampsToReturn timestamps, const UA_NumericRange* range, const Served& served )ι->UA_StatusCode{
			let size = page.Values.size();
			if( !size )
				return UA_STATUSCODE_GOOD;
			values = (UA_DataValue*)UA_Array_new( size, &UA_TYPES[UA_TYPES_DATAVALUE] );
			if( !values )
				return UA_STATUSCODE_BADOUTOFMEMORY;
			valuesSize = size;
			for( uint i=0; i<size; ++i )
				values[i] = toUA( page.Values[i].Value, timestamps, range );
			served.Host.Remap( served.Node, {values, size} );
			return UA_STATUSCODE_GOOD;
		}
		Ω fill( UA_HistoryData& data, const Hist::ReadResult& page, UA_TimestampsToReturn timestamps, const UA_NumericRange* range, const Served& served )ι->UA_StatusCode{
			return dataValues( data.dataValues, data.dataValuesSize, page, timestamps, range, served );
		}
		//A modified read's, each value with its ModificationInfo:  the record's type is Part 11's HistoryUpdateType.
		static_assert( (int)Hist::Proto::UPDATE_TYPE_INSERT==UA_HISTORYUPDATETYPE_INSERT && (int)Hist::Proto::UPDATE_TYPE_REPLACE==UA_HISTORYUPDATETYPE_REPLACE
			&& (int)Hist::Proto::UPDATE_TYPE_UPDATE==UA_HISTORYUPDATETYPE_UPDATE && (int)Hist::Proto::UPDATE_TYPE_DELETE==UA_HISTORYUPDATETYPE_DELETE );
		Ω fill( UA_HistoryModifiedData& data, const Hist::ReadResult& page, UA_TimestampsToReturn timestamps, const UA_NumericRange* range, const Served& served )ι->UA_StatusCode{
			if( let sc = dataValues(data.dataValues, data.dataValuesSize, page, timestamps, range, served); sc || !data.dataValuesSize )
				return sc;
			let size = page.Values.size();
			data.modificationInfos = (UA_ModificationInfo*)UA_Array_new( size, &UA_TYPES[UA_TYPES_MODIFICATIONINFO] );
			if( !data.modificationInfos )
				return UA_STATUSCODE_BADOUTOFMEMORY;
			data.modificationInfosSize = size;
			for( uint i=0; i<size; ++i ){
				let& v = page.Values[i];
				ASSERT( v.Modification );//a modified read's values each carry one.
				if( !v.Modification )
					continue;
				auto& info = data.modificationInfos[i];
				info.modificationTime = v.Modification->Time;
				info.updateType = (UA_HistoryUpdateType)v.Modification->Type;
				info.userName = UA_String_fromChars( v.Modification->UserName.c_str() );
			}
			return UA_STATUSCODE_GOOD;
		}
		//Whether a value may be a variable's, as open62541 lets a Write of it:  of the DataType's built-in kind, which takes
		//a UtcTime's DateTime, or an enumeration's Int32 for it, any enumeration for the abstract Enumeration, and with the
		//dimensions the ValueRank allows.  An abstract or structured DataType's values are left as they come, open62541's
		//subtype check being internal.
		Ω typed( const UA_DataValue& value, const UA_DataType* type, UA_Int32 rank )ι->bool{
			let& v = value.value;
			if( !value.hasValue || UA_Variant_isEmpty(&v) )
				return true;
			if( type && type!=&UA_TYPES[UA_TYPES_VARIANT] && type!=&UA_TYPES[UA_TYPES_EXTENSIONOBJECT] ){
				let ofKind = type->typeKind==UA_DATATYPEKIND_ENUM
					? v.type==type || v.type==&UA_TYPES[UA_TYPES_INT32] || (type==&UA_TYPES[UA_TYPES_ENUMERATION] && v.type->typeKind==UA_DATATYPEKIND_ENUM)
					: type->typeKind>UA_DATATYPEKIND_DIAGNOSTICINFO || v.type->typeKind==type->typeKind;
				if( !ofKind )
					return false;
			}
			if( !v.data || rank<UA_VALUERANK_SCALAR_OR_ONE_DIMENSION || rank==UA_VALUERANK_ANY )
				return true;
			let dimensions = UA_Variant_isScalar( &v ) ? 0 : std::max<uint>( v.arrayDimensionsSize, 1 );
			return rank==UA_VALUERANK_SCALAR_OR_ONE_DIMENSION ? dimensions<=1
				: rank==UA_VALUERANK_SCALAR ? dimensions==0
				: rank==UA_VALUERANK_ONE_OR_MORE_DIMENSIONS ? dimensions>=1
				: dimensions==(uint)rank;
		}
		//Why a node the group doesn't hold has no history to read or edit:  it isn't there, or it isn't historized.
		Ω unhistorized( UA_Server& ua, const UA_NodeId& node )ι->UA_StatusCode{
			UA_NodeClass nodeClass;
			return UA_Server_readNodeClass( &ua, node, &nodeClass ) ? UA_STATUSCODE_BADNODEIDUNKNOWN : UA_STATUSCODE_BADHISTORYOPERATIONUNSUPPORTED;
		}
		//A node's page in any mode, from the library, its continuation into the result's:  the status the read answers,
		//the library's own for a request it refuses, and Bad_InternalError for a file that can't be read, said where it
		//was found.
		Ω paged( absl::FunctionRef<Hist::ReadResult()> read, UA_ByteString& continuation, Hist::ReadResult& page )ι->UA_StatusCode{
			try{
				page = read();
				if( page.Continuation.size() ){
					if( let sc = UA_ByteString_allocBuffer(&continuation, page.Continuation.size()) )
						return sc;
					memcpy( continuation.data, page.Continuation.data(), page.Continuation.size() );
				}
				return page.NoData ? UA_STATUSCODE_GOODNODATA : UA_STATUSCODE_GOOD;
			}
			catch( const UAException& e ){
				return (UA_StatusCode)e.Code();
			}
			catch( const std::exception& ){
				return UA_STATUSCODE_BADINTERNALERROR;
			}
		}
		//HistoryServerCapabilities' AggregateFunctions folder organizes what is served, and so does ServerCapabilities',
		//which lists every aggregate a server supports (Part 5 §6.3.2):  Part 13's objects, which namespace 0 holds
		//unreferenced, and Median, added as an AggregateFunctionType object of the server's own namespace.
		Ω publishAggregates( UA_Server& ua )ε->void{
			const UA_NodeId history = UA_NODEID_NUMERIC( 0, UA_NS0ID_HISTORYSERVERCAPABILITIES_AGGREGATEFUNCTIONS ), server = UA_NODEID_NUMERIC( 0, UA_NS0ID_SERVER_SERVERCAPABILITIES_AGGREGATEFUNCTIONS );
			const UA_NodeId organizes = UA_NODEID_NUMERIC( 0, UA_NS0ID_ORGANIZES );
			for( let& folder : {history, server} ){
				for( let& aggregate : Hist::Aggregates ){
					if( aggregate.Function )
						UAε( UA_Server_addReference(&ua, folder, organizes, UA_EXPANDEDNODEID_NUMERIC(0, aggregate.Function), true) );
				}
			}
			UA_ObjectAttributes attributes = UA_ObjectAttributes_default;
			attributes.displayName = UA_LOCALIZEDTEXT( (char*)"", (char*)"Median" );
			attributes.description = UA_LOCALIZEDTEXT( (char*)"en", (char*)"The median of the Good values in each interval, which Part 13 doesn't define:  Uncertain where a value that isn't Good was left out." );
			let median = UAHistory::Median();
			UAε( UA_Server_addObjectNode(&ua, median, history, organizes, UA_QUALIFIEDNAME(1, (char*)"Median"), UA_NODEID_NUMERIC(0, UA_NS0ID_AGGREGATEFUNCTIONTYPE), attributes, nullptr, nullptr) );
			UAε( UA_Server_addReference(&ua, server, organizes, UA_ExpandedNodeId{.nodeId=median}, true) );
		}
		//An edit's answer, shared with the coroutine that awaits it, which a wait that gave up leaves behind.
		struct Edited final{
			absl::Notification Done;
			optional<Hist::EditResult> Result;//none when the edit failed.
		};
		Ω edit( sp<Hist::Group> group, Hist::EditDetails details, Hist::Writer by, sp<Edited> edited )ι->VoidTask{
			try{
				auto results = co_await group->Edit( {move(details)}, move(by) );
				edited->Result = move( results.at(0) );//one per entry.
			}
			catch( const std::exception& )//the group removed or stopped, or the historian ended before the edit was written:  said where it was found.
			{}
			edited->Done.Notify();
		}
	}

	α UAHistory::Timer::Add( steady_clock::duration elapsed )ι->void{
		_count.fetch_add( 1, std::memory_order_relaxed );
		_total.fetch_add( elapsed.count(), std::memory_order_relaxed );
		for( auto longest = _longest.load(std::memory_order_relaxed); elapsed.count()>longest && !_longest.compare_exchange_weak(longest, elapsed.count(), std::memory_order_relaxed); )
		{}
	}
	α UAHistory::Timer::Get()Ι->Timing{ return { _count.load(), steady_clock::duration{_total.load()}, steady_clock::duration{_longest.load()} }; }

	UAHistory::UAHistory( const UASettings& settings, sp<IHistoryHost> host )ε:
		_host{ move(host) },
		_historian{ _host ? _host->Historian() : nullptr },
		_editTimeout{ settings.EditTimeout },
		_scanLimit{ _historian ? _historian->Config().ScanLimit : Hist::Settings::DefaultScanLimit }
	{}
	UAHistory::~UAHistory(){
		Stop();
		let said = []( sv what, const Timing& t ){
			if( t.Count )
				INFO( "History {}:  {} callbacks held the service lock {} µs in all, the longest {} µs.", what, t.Count, duration_cast<microseconds>(t.Total).count(), duration_cast<microseconds>(t.Longest).count() );
		};
		said( "reads", Reads() );
		said( "edits", Edits() );
		said( "collection", Collections() );
		_historian = nullptr;
		_host = nullptr;
	}

	α UAHistory::Database()ι->UA_HistoryDatabase{
		UA_HistoryDatabase y{};
		y.context = this;
		y.setValue = _host->Collects() ? setValue : nullptr;//open62541 skips a null one.
		y.readRaw = historyRead<UA_ReadRawModifiedDetails, UA_HistoryData, &UAHistory::ReadRawModified<UA_HistoryData>>;
		y.readModified = historyRead<UA_ReadRawModifiedDetails, UA_HistoryModifiedData, &UAHistory::ReadRawModified<UA_HistoryModifiedData>>;
		y.readAtTime = historyRead<UA_ReadAtTimeDetails, UA_HistoryData, &UAHistory::ReadAtTime, true>;
		y.readProcessed = historyRead<UA_ReadProcessedDetails, UA_HistoryData, &UAHistory::ReadProcessed, true>;
		y.readEvent = readEvent;
		y.updateData = updateData;
		y.deleteRawModified = deleteRawModified;
		return y;
	}
	α UAHistory::Lifecycle()ι->UA_GlobalNodeLifecycle*{
		static UA_GlobalNodeLifecycle lifecycle{ .generateChildNodeId=instantiated };
		return &lifecycle;
	}
	α UAHistory::Instantiated( const UA_NodeId& configuration )ι->void{
		if( !_started )
			_typeStepped.emplace( configuration );
	}
	α UAHistory::TypeStepped( const UA_NodeId& configuration )Ι->bool{ return _typeStepped.contains( configuration ); }
	α UAHistory::ReadLimit()Ι->UA_UInt32{
		return _historian ? (UA_UInt32)std::min<uint>( _historian->Config().ReadLimit, std::numeric_limits<UA_UInt32>::max() ) : 0;
	}
	α UAHistory::Median()ι->NodeId{
		static const NodeId median{ UA_NODEID_STRING_ALLOC(1, "_Median") };//no slug starts with '_', so no gateway folder (FolderId) takes it.
		return median;
	}
	α UAHistory::Aggregate( const UA_NodeId& function )ι->optional<Hist::EAggregate>{
		if( function.namespaceIndex==0 && function.identifierType==UA_NODEIDTYPE_NUMERIC ){
			for( let& aggregate : Hist::Aggregates ){
				if( aggregate.Function && aggregate.Function==function.identifier.numeric )
					return aggregate.Aggregate;
			}
		}
		let median = Median();
		return UA_NodeId_equal( &function, &median ) ? optional<Hist::EAggregate>{ Hist::EAggregate::Median } : optional<Hist::EAggregate>{};
	}

	α UAHistory::Start( UA_Server& ua )ε->void{
		THROW_IF( !Enabled(), "The server keeps no history to start." );
		_typeStepped.clear();
		_started = true;
		publishAggregates( ua );
		{
			ul _{ _publishing->Mutex };
			_publishing->Ua = &ua;
			PublishArchive();
			ScheduleMidnight();
		}
		{
			ul _{ _publishing->SweptMutex };
			_publishing->Hearing = true;
		}
		//Retention took an archive's first days.  Heard inside a group's flush, which an edit holding the service lock may
		//wait for, where a write waits for that lock under Mutex:  so the listener takes neither, and the write goes on a turn
		//of the clock's own, as midnight's.
		_historian->OnSwept( [this, publishing=_publishing]{
			ul _{ publishing->SweptMutex };
			if( !publishing->Hearing || publishing->Swept )
				return;//stopped, and this may be gone, or one is due.
			_publishing->SweptMutex.AssertHeld();//the same mutex, which the analysis can't tell.
			_publishing->Swept = _historian->Time().Schedule( Duration::zero(), [this, publishing]{
				{
					ul _{ publishing->SweptMutex };
					publishing->Swept = 0;
				}
				ul _{ publishing->Mutex };
				if( !publishing->Ua )
					return;
				_publishing->Mutex.AssertHeld();
				PublishArchive();
			});
		});
	}
	α UAHistory::Stop()ι->void{
		Hist::IClock::TimerId timer, swept;
		{
			ul _{ _publishing->Mutex };
			_publishing->Ua = nullptr;
			timer = std::exchange( _publishing->Midnight, 0 );
		}
		{
			ul _{ _publishing->SweptMutex };
			_publishing->Hearing = false;
			swept = std::exchange( _publishing->Swept, 0 );
		}
		if( timer )
			_historian->Time().Cancel( timer );
		if( swept )
			_historian->Time().Cancel( swept );
		if( _historian )
			_historian->OnSwept( {} );
	}
	α UAHistory::Publish( std::span<const IHistoryHost::ArchiveStart> starts )ι->void{
		ul _{ _publishing->Mutex };
		if( _publishing->Ua )
			Write( starts );
	}

	//Each historized node's StartOfArchive and StartOfOnlineArchive, the same since every file is online:  the start of
	//the earliest day that holds a file of its group, so a client can tell a purged range from one with no data.  Before
	//a group's first flush there is no file, and nothing is older than today.
	α UAHistory::PublishArchive()ι->void{ Write( _host->ArchiveStarts() ); }
	α UAHistory::Write( std::span<const IHistoryHost::ArchiveStart> archiveStarts )ι->void{
		let& tz = *_historian->Config().TimeZone;
		let today = Chrono::DayStart( Chrono::LocalYMD(_historian->Time().Now(), tz), tz );
		flat_map<Hist::Group*,UA_UtcTime> starts;//each group's, asked once.
		for( let& [property, group] : archiveStarts ){
			auto p = starts.find( group.get() );
			if( p==starts.end() ){
				optional<TimePoint> earliest;
				try{
					earliest = group->Earliest();
				}
				catch( const Exception& )
				{}
				p = starts.emplace( group.get(), UADateTime{earliest.value_or(today)}.UA() ).first;
			}
			UA_Variant value; UA_Variant_setScalar( &value, &p->second, &UA_TYPES[UA_TYPES_UTCTIME] );
			if( let sc = UA_Server_writeValue(_publishing->Ua, property, value) )
				WARN( "Could not write the start of the archive to '{}':  {}", property.ToString(), UAException::Message(sc) );
		}
	}
	α UAHistory::ScheduleMidnight()ι->void{
		let due = Chrono::NextDayStart( _historian->Time().Now(), *_historian->Config().TimeZone )+_historian->Config().Delay;//with the group's rewrite of the day.
		_publishing->Midnight = _historian->Time().Schedule( due, [this, publishing=_publishing]{
			ul _{ publishing->Mutex };
			if( !publishing->Ua )
				return;//stopped:  this may be gone.
			_publishing->Mutex.AssertHeld();//the same mutex, which the analysis can't tell.
			PublishArchive();
			ScheduleMidnight();
		});
	}

	α UAHistory::Collect( UA_Server& ua, const UA_NodeId& node, const UA_DataValue& value )ι->void{
		let start = steady_clock::now();
		if( let kept = _host->Find(node) ){//the group stamps a missing server time:  this is the server.
			ASSERT( kept->Group );
			//A write with an IndexRange passes only the part it wrote, which open62541 has already written into the node,
			//in place:  the node holds the whole value.  A data source's value is behind its read callback.
			auto nodestore = UA_Server_getConfig( &ua )->nodestore;
			let stored = nodestore->getNode( nodestore, &node, UA_NODEATTRIBUTESMASK_VALUE, UA_REFERENCETYPESET_NONE, UA_BROWSEDIRECTION_INVALID );
			UA_DataValue whole = value;
			if( stored && stored->head.nodeClass==UA_NODECLASS_VARIABLE && value.hasValue ){
				let& variable = stored->variableNode;
				const UA_DataValue* current = variable.valueSourceType==UA_VALUESOURCETYPE_INTERNAL ? &variable.valueSource.internal.value
					: variable.valueSourceType==UA_VALUESOURCETYPE_EXTERNAL && variable.valueSource.external.value ? *variable.valueSource.external.value : nullptr;
				if( current && current->hasValue )
					whole.value = current->value;
			}
			kept->Group->Enqueue( kept->Index, whole );
			if( stored )
				nodestore->releaseNode( nodestore, stored );
		}
		_collections.Add( steady_clock::now()-start );
	}

	Ŧ UAHistory::ReadRawModified( UA_Server& ua, const UA_NodeId* sessionId, void* sessionContext, const UA_ReadRawModifiedDetails& details, UA_TimestampsToReturn timestamps, bool release,
		std::span<const UA_HistoryReadValueId> nodes, UA_HistoryReadResult* results, T* const* data )ι->void{
		Serve( ua, sessionId, sessionContext, release, nodes, results, std::same_as<T,UA_HistoryModifiedData> ? "modified" : "raw",
			[&]( uint, const Node& node, const UA_HistoryReadValueId& id, UA_ByteString& continuation, Hist::ReadResult& page, Hist::ScanBudget& budget ){ return Read( node, details, id, continuation, page, budget ); },
			[&]( uint i, const Hist::ReadResult& page, const UA_NumericRange* range ){ return fill( *data[i], page, timestamps, range, {nodes[i].nodeId, *_host} ); } );
	}
	template α UAHistory::ReadRawModified( UA_Server&, const UA_NodeId*, void*, const UA_ReadRawModifiedDetails&, UA_TimestampsToReturn, bool,
		std::span<const UA_HistoryReadValueId>, UA_HistoryReadResult*, UA_HistoryData* const* )ι->void;//HistoryTests calls it.
	α UAHistory::ReadAtTime( UA_Server& ua, const UA_NodeId* sessionId, void* sessionContext, const UA_ReadAtTimeDetails& details, UA_TimestampsToReturn timestamps, bool release,
		std::span<const UA_HistoryReadValueId> nodes, UA_HistoryReadResult* results, UA_HistoryData* const* data )ι->void{
		Serve( ua, sessionId, sessionContext, release, nodes, results, "at-time",
			[&]( uint, const Node& node, const UA_HistoryReadValueId& id, UA_ByteString& continuation, Hist::ReadResult& page, Hist::ScanBudget& budget ){ return AtTime( node, details, id, continuation, page, budget ); },
			[&]( uint i, const Hist::ReadResult& page, const UA_NumericRange* range ){ return fill( *data[i], page, timestamps, range, {nodes[i].nodeId, *_host} ); } );
	}
	α UAHistory::ReadProcessed( UA_Server& ua, const UA_NodeId* sessionId, void* sessionContext, const UA_ReadProcessedDetails& details, UA_TimestampsToReturn timestamps, bool release,
		std::span<const UA_HistoryReadValueId> nodes, UA_HistoryReadResult* results, UA_HistoryData* const* data )ι->void{
		let mismatch = details.aggregateTypeSize!=nodes.size();//one aggregate per node, a node read with two named twice (Part 11 §6.5.4.2).
		Serve( ua, sessionId, sessionContext, release, nodes, results, "processed",
			[&]( uint i, const Node& node, const UA_HistoryReadValueId& id, UA_ByteString& continuation, Hist::ReadResult& page, Hist::ScanBudget& budget ){
				return mismatch ? UA_STATUSCODE_BADAGGREGATELISTMISMATCH : Processed( node, details, details.aggregateType[i], id, continuation, page, budget );
			},
			[&]( uint i, const Hist::ReadResult& page, const UA_NumericRange* range ){ return fill( *data[i], page, timestamps, range, {nodes[i].nodeId, *_host} ); } );
	}
	α UAHistory::Serve( UA_Server& ua, const UA_NodeId* sessionId, void* sessionContext, bool release,
		std::span<const UA_HistoryReadValueId> nodes, UA_HistoryReadResult* results, sv what,
		absl::FunctionRef<UA_StatusCode( uint, const Node&, const UA_HistoryReadValueId&, UA_ByteString&, Hist::ReadResult&, Hist::ScanBudget& )> read,
		absl::FunctionRef<UA_StatusCode( uint, const Hist::ReadResult&, const UA_NumericRange* )> fill )ι->void{
		let start = steady_clock::now();
		uint values{}, scanned{};
		//Each node's share of what the callback may scan:  what is left over the nodes left, and what one doesn't take goes to
		//the rest.  A page reads on past its share through the records at the time it stops at, which the rest don't pay
		//for, so every node moves on each call.  A read that held takes what it read, so the nodes after it may have none,
		//and wait for the next call.
		uint left = _scanLimit.load( std::memory_order_relaxed );
		for( uint i=0; i<nodes.size(); ++i ){
			auto& result = results[i];
			if( release ){//A continuation point is the read's own state, so releasing one frees nothing.
				result.statusCode = UA_STATUSCODE_GOOD;
				continue;
			}
			IndexRange range;
			let kept = Admit( ua, sessionId, sessionContext, nodes[i], range.Value, result.statusCode );
			if( !kept )
				continue;
			Hist::ReadResult page;
			Hist::ScanBudget budget{ left/(nodes.size()-i) };
			result.statusCode = read( i, *kept, nodes[i], result.continuationPoint, page, budget );
			left -= std::min( left, budget.Held ? budget.Taken : std::min(budget.Taken, budget.Limit) );
			scanned += budget.Taken;
			if( UA_StatusCode_isBad(result.statusCode) )
				continue;
			if( let sc = fill(i, page, nodes[i].indexRange.length ? &range.Value : nullptr) )
				result.statusCode = sc;
			values += page.Values.size();
		}
		let elapsed = steady_clock::now()-start;
		_reads.Add( elapsed );
		_returned.fetch_add( values, std::memory_order_relaxed );
		LOG( elapsed>=SlowRead ? ELogLevel::Warning : ELogLevel::Trace, _tags, "A history read of {} nodes held the service lock for {} ms, scanning {} records and returning {} {} values.", nodes.size(), duration_cast<milliseconds>(elapsed).count(), scanned, values, what );
	}
	α UAHistory::Admit( UA_Server& ua, const UA_NodeId* sessionId, void* sessionContext, const UA_HistoryReadValueId& node, UA_NumericRange& range, UA_StatusCode& status )Ι->optional<Node>{
		status = UA_STATUSCODE_GOOD;
		if( !(UAAccess::GetUserAccessLevel(&ua, nullptr, sessionId, sessionContext, &node.nodeId, nullptr) & UA_ACCESSLEVELMASK_HISTORYREAD) )
			status = UA_STATUSCODE_BADUSERACCESSDENIED;
		else if( node.indexRange.length )
			status = UA_NumericRange_parse( &range, node.indexRange );
		if( status )
			return nullopt;
		auto kept = _host->Find( node.nodeId );
		ASSERT( !kept || kept->Group );
		if( !kept )
			status = unhistorized( ua, node.nodeId );
		return kept;
	}

	α UAHistory::Read( const Node& node, const UA_ReadRawModifiedDetails& details, const UA_HistoryReadValueId& id, UA_ByteString& continuation, Hist::ReadResult& page, Hist::ScanBudget& budget )ι->UA_StatusCode{
		//DateTime's MinValue, 0 on the wire, is a time that isn't given, and two of the three bound a read (Part 11 §6.5.3).
		let hasStart = details.startTime>0, hasEnd = details.endTime>0;
		if( hasStart+hasEnd+(details.numValuesPerNode!=0)<2 )
			return UA_STATUSCODE_BADHISTORYOPERATIONINVALID;
		Hist::ReadRequest request{ .Nodes={node.Index}, .Bounds=details.returnBounds, .Modified=details.isReadModified, .Limit=details.numValuesPerNode, .Continuation=ToString(id.continuationPoint), .OneDay=true, .Budget=&budget };
		if( hasStart )
			request.Start = details.startTime;
		if( hasEnd ){
			//Part 11's range holds its start and not its end, whichever way it flows, where the historian's holds both:  a
			//value at the end is only ever its bound.
			let open = hasStart && !details.returnBounds && details.startTime!=details.endTime;
			request.End = details.endTime+( !open ? 0 : details.startTime<details.endTime ? -1 : 1 );
		}
		return paged( [&]{ return node.Group->Read( request ); }, continuation, page );
	}
	α UAHistory::AtTime( const Node& node, const UA_ReadAtTimeDetails& details, const UA_HistoryReadValueId& id, UA_ByteString& continuation, Hist::ReadResult& page, Hist::ScanBudget& budget )ι->UA_StatusCode{
		if( !details.reqTimesSize )
			return UA_STATUSCODE_BADHISTORYOPERATIONINVALID;
		//Every node's AggregateConfiguration is Part 13's defaults, which Historized::Load publishes over the nodeset's.
		const Hist::AtTimeRequest request{ .Nodes={node.Index}, .Times={details.reqTimes, details.reqTimes+details.reqTimesSize}, .SimpleBounds=details.useSimpleBounds!=0, .Configuration={}, .Continuation=ToString(id.continuationPoint), .OneDay=true, .Budget=&budget };
		return paged( [&]{ return node.Group->ReadAtTime( request ); }, continuation, page );
	}
	α UAHistory::Processed( const Node& node, const UA_ReadProcessedDetails& details, const UA_NodeId& function, const UA_HistoryReadValueId& id, UA_ByteString& continuation, Hist::ReadResult& page, Hist::ScanBudget& budget )ι->UA_StatusCode{
		let aggregate = Aggregate( function );
		if( !aggregate )
			return UA_STATUSCODE_BADAGGREGATENOTSUPPORTED;
		if( details.startTime<=0 || details.endTime<=0 )//all three shall be specified (Part 11 §6.5.4.2), a time of 0 isn't.
			return UA_STATUSCODE_BADHISTORYOPERATIONINVALID;
		let interval = Hist::ToDuration( details.processingInterval );
		if( !interval )
			return UA_STATUSCODE_BADINVALIDARGUMENT;
		let& c = details.aggregateConfiguration;//or, with useServerCapabilitiesDefaults, the node's:  Part 13's, as AtTime's.
		const Hist::ProcessedRequest request{ .Nodes={node.Index}, .Start=details.startTime, .End=details.endTime, .Interval=*interval,
			.Aggregate=*aggregate, .Configuration=c.useServerCapabilitiesDefaults ? Hist::AggregateConfiguration{} : Hist::AggregateConfiguration{ c.treatUncertainAsBad!=0, c.percentDataBad, c.percentDataGood, c.useSlopedExtrapolation!=0 },
			.Continuation=ToString(id.continuationPoint), .OneDay=true, .Budget=&budget };
		return paged( [&]{ return node.Group->ReadProcessed( request ); }, continuation, page );
	}

	α UAHistory::Edit( UA_Server& ua, const UA_NodeId* sessionId, void* sessionContext, const UA_NodeId& node, UA_HistoryUpdateResult& result, absl::FunctionRef<optional<Hist::EditDetails>( Hist::NodeIndex )> make )ι->optional<Hist::EditResult>{
		//HistoryWrite is the edit rights' bit (INodeAccess::UserRights):  none for an unprotected node, or no session.
		if( !(UAAccess::GetUserAccessLevel(&ua, nullptr, sessionId, sessionContext, &node, nullptr) & UA_ACCESSLEVELMASK_HISTORYWRITE) ){
			result.statusCode = UA_STATUSCODE_BADUSERACCESSDENIED;
			return nullopt;
		}
		let kept = _host->Find( node );
		if( !kept ){
			result.statusCode = unhistorized( ua, node );
			return nullopt;
		}
		ASSERT( kept->Group );
		//And the node's own, which a nodeset that gave it HistoryRead alone left out (the OpcServer's Historized::load):
		//the default plugin masks the user's level by it.
		UA_Byte accessLevel{};
		if( UA_Server_readAccessLevel(&ua, node, &accessLevel) || !(accessLevel & UA_ACCESSLEVELMASK_HISTORYWRITE) ){
			result.statusCode = UA_STATUSCODE_BADUSERACCESSDENIED;
			return nullopt;
		}
		auto details = make( kept->Index );
		if( !details )
			return nullopt;
		//The session's user, by the lookup UAAccess made at activation, and the name the host's acl holds for it:  no round trip.
		let& ctx = *static_cast<UAAccess::SessionContext*>( sessionContext );//the access check above refused a session without one.
		auto edited = ms<Edited>();
		edit( kept->Group, move(*details), Hist::Writer{ctx.UserPK, UAAccess::UserName(ua, ctx.UserPK)}, edited );
		//Runs in the group's next flush and answers once its records are durable:  the server's thread waits, holding the
		//service lock, since nothing else may answer the client before then.  The flush's writes resume on the executor,
		//where the midnight StartOfArchive write and a re-mapping of node rights wait on that lock, so with every executor
		//thread waiting the flush never would:  the wait ends at editTimeout, and the edit, still queued, may yet be written.
		if( !edited->Done.WaitForNotificationWithTimeout(absl::FromChrono(_editTimeout)) ){
			ERR( "A history edit wasn't written within {} ms:  answered Bad_Timeout, it may still be written.", duration_cast<milliseconds>(_editTimeout).count() );
			result.statusCode = UA_STATUSCODE_BADTIMEOUT;
			return nullopt;
		}
		if( !edited->Result )
			result.statusCode = UA_STATUSCODE_BADINTERNALERROR;
		return move( edited->Result );
	}
	struct UAHistory::EditTimer final{
		EditTimer( Timer& edits, string what, const UA_HistoryUpdateResult& result )ι: _edits{edits}, _what{move(what)}, _result{result}{}
		~EditTimer(){
			let elapsed = steady_clock::now()-_start;
			_edits.Add( elapsed );
			DBG( "A history {} held the service lock for {} µs:  {}.", _what, duration_cast<microseconds>(elapsed).count(), UAException::Message(_result.statusCode) );
		}
	private:
		Timer& _edits;
		string _what;
		const UA_HistoryUpdateResult& _result;
		const steady_clock::time_point _start{ steady_clock::now() };
	};
	α UAHistory::UpdateData( UA_Server& ua, const UA_NodeId* sessionId, void* sessionContext, const UA_UpdateDataDetails& details, UA_HistoryUpdateResult& result )ι->void{
		const std::span<const UA_DataValue> values{ details.updateValues, details.updateValuesSize };
		EditTimer timer{ _edits, Ƒ("update of {} values", values.size()), result };
		vector<uint> allowed;//each value the session's user may write, by its position.
		let make = [&]( Hist::NodeIndex index )->optional<Hist::EditDetails> {
			result.operationResults = (UA_StatusCode*)UA_Array_new( values.size(), &UA_TYPES[UA_TYPES_STATUSCODE] );
			if( !result.operationResults ){
				result.statusCode = UA_STATUSCODE_BADOUTOFMEMORY;
				return nullopt;
			}
			result.operationResultsSize = values.size();
			auto& ac = UA_Server_getConfig( &ua )->accessControl;
			NodeId dataType;
			UA_Int32 rank{ UA_VALUERANK_ANY };
			let type = UA_Server_readDataType( &ua, details.nodeId, &dataType ) ? nullptr : UA_Server_findDataType( &ua, &dataType );
			UA_Server_readValueRank( &ua, details.nodeId, &rank );
			Hist::UpdateData update{ index, details.performInsertReplace, {} };
			for( uint i=0; i<values.size(); ++i ){
				if( ac.allowHistoryUpdateUpdateData && !ac.allowHistoryUpdateUpdateData(&ua, &ac, sessionId, sessionContext, &details.nodeId, details.performInsertReplace, &values[i]) ){
					result.operationResults[i] = UA_STATUSCODE_BADUSERACCESSDENIED;
					continue;
				}
				if( !typed(values[i], type, rank) ){
					result.operationResults[i] = UA_STATUSCODE_BADTYPEMISMATCH;
					continue;
				}
				Value value{ values[i] };
				if( _host->Unmap(details.nodeId, value.value) ){//stored as the source's would be, or not at all (IHistoryHost::Unmap).
					result.operationResults[i] = UA_STATUSCODE_BADNODEIDINVALID;
					continue;
				}
				allowed.push_back( i );
				update.Values.push_back( move(value) );
			}
			return allowed.empty() ? nullopt : optional<Hist::EditDetails>{ move(update) };
		};
		if( let r = Edit(ua, sessionId, sessionContext, details.nodeId, result, make) ){
			result.statusCode = r->Status;
			for( uint i=0; i<allowed.size() && i<r->Results.size(); ++i )
				result.operationResults[allowed[i]] = r->Results[i];
		}
		//An entry refused whole wrote none of its values, and each says so, for a client that reads only theirs.
		if( UA_StatusCode_isBad(result.statusCode) ){
			for( let i : allowed )
				result.operationResults[i] = result.statusCode;
		}
	}
	α UAHistory::DeleteRawModified( UA_Server& ua, const UA_NodeId* sessionId, void* sessionContext, const UA_DeleteRawModifiedDetails& details, UA_HistoryUpdateResult& result )ι->void{
		if( details.isDeleteModified ){//the modifications are the audit trail.
			result.statusCode = UA_STATUSCODE_BADHISTORYOPERATIONUNSUPPORTED;
			return;
		}
		EditTimer timer{ _edits, "delete", result };
		let make = [&]( Hist::NodeIndex index )->optional<Hist::EditDetails> {
			//DateTime's MinValue, 0 on the wire, is a time that isn't given, as a read takes it, and a delete needs both:  the
			//library would take 0 as 1601.
			if( details.startTime<=0 || details.endTime<=0 ){
				result.statusCode = UA_STATUSCODE_BADHISTORYOPERATIONINVALID;
				return nullopt;
			}
			auto& ac = UA_Server_getConfig( &ua )->accessControl;
			if( ac.allowHistoryUpdateDeleteRawModified && !ac.allowHistoryUpdateDeleteRawModified(&ua, &ac, sessionId, sessionContext, &details.nodeId, details.startTime, details.endTime, details.isDeleteModified) ){
				result.statusCode = UA_STATUSCODE_BADUSERACCESSDENIED;
				return nullopt;
			}
			//Part 11's range holds its start and not its end, as a read's does, where the historian's holds both.
			return Hist::DeleteRaw{ index, details.startTime, details.endTime-( details.startTime<details.endTime ? 1 : 0 ) };
		};
		if( let r = Edit(ua, sessionId, sessionContext, details.nodeId, result, make) )
			result.statusCode = r->Status;
	}
}