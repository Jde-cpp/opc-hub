//Demo phase 3 (#480):  the floor's two tables (docs/demo/spec.md *The floor*) over the pumps rig - a floor on an area over two
//lines, pump1's and pump2's, a shape of each kind made through the QL and read back, each refusal of the rules a BadRequest, a
//deleted machine's shape, one a member's purge strands, the purges and the unique index.
#include "utils/OeeFixture.h"

namespace Jde::Opc::Gateway::Tests{
	struct OeeFloorTests : OeeFixture{
		Ω CreateFloor( uint32 line, jobject args={} )ε->jobject{
			string ql{ "createOeeFloor( oeeLineId:$line" };
			jobject vars{ {"line", line} };
			for( let& [key,value] : args ){
				ql += Ƒ( ", {}:${}", key, key );
				vars[key] = value;
			}
			return Mutate( ql+" ){ id width height grid }", move(vars) ).as_object();
		}
		Ω CreateShape( uint32 floor, sv kind, jvalue points, jobject args={} )ε->uint32{
			string ql{ "createOeeFloorShape( oeeFloorId:$floor, kind:$kind, points:$points" };
			jobject vars{ {"floor", floor}, {"kind", kind}, {"points", move(points)} };
			for( let& [key,value] : args ){
				ql += Ƒ( ", {}:${}", key, key );
				vars[key] = value;
			}
			return Id( Mutate(ql+" ){ id }", move(vars)) );
		}
		Ω Count( sv table, sv column, uint32 id )ε->uint{
			let rows = DS()->Select( {Ƒ("select count(*) from {} where {}=?", GetViewPtr(table)->SqlName(), column), {DB::Value{(uint)id}}} );
			return rows.front().Get<uint>( 0 );
		}
		Ω Shapes( uint32 floor )ε->uint{ return Count( OeeTable::FloorShapes, "oee_floor_id", floor ); }
		Ω Floors( uint32 line )ε->uint{ return Count( OeeTable::Floors, "oee_line_id", line ); }
		Ω Box( double x, double y, double w, double h )ι->jarray{ return { jarray{x, y}, jarray{x+w, y}, jarray{x+w, y+h}, jarray{x, y+h} }; }
	};

	//The two tables synced;  the plant's floor, its refusals first, then a shape of each kind read back;  each refusal of the
	//shapes' rules;  an update's kind refused by the stock update;  no new shape for a deleted machine or line, or through a
	//deleted line;  a deleted machine's shape read and updated;  a shape a member's purge strands kept, updated and purged;  a
	//machine's purge taking its shape and leaving the floor, a line's taking its floor with its shapes and its Line shape, a
	//floor's taking its shapes;  and a second floor on a line refused by the index.
	TEST_F( OeeFloorTests, TheFloorAndItsShapes ){
		for( sv table : {"oeeFloors", "oeeFloorShapes"} )
			EXPECT_NO_THROW( Mutate(Ƒ("{}{{ id }}", table)) ) << table;
		let from = floor<seconds>( Now() )-5s;
		Pump1Machine pump1{ "oeeFloor1", from-2s };
		Pump1Machine pump2{ "oeeFloor2", from-2s, true, 100, 5, Pump2Nodes };
		let m1 = pump1.Create( from, {} );
		let m2 = pump2.Create( from, {} );
		Lines lines;
		let plant = lines.Create( "oeeFloorPlant", "Area" );
		let bottling = lines.Create( "oeeFloorBottling", "Line" );
		let packing = lines.Create( "oeeFloorPacking", "Line" );
		AddLine( plant, bottling, 1 );
		AddLine( plant, packing, 2 );
		AddMachine( bottling, m1 );
		let packerMember = AddMachine( packing, m2 );

		EXPECT_EQ( Status([&]{ CreateFloor( 999'999, {{"width", 40}, {"height", 20}} ); }), EHttpStatus::NotFound );
		EXPECT_NE( Refused([&]{ CreateFloor( plant, {{"height", 20}} ); }).find("width is metres"), string::npos ) << "required";
		EXPECT_NE( Refused([&]{ CreateFloor( plant, {{"width", 0}, {"height", 20}} ); }).find("width must be above zero"), string::npos );
		EXPECT_NE( Refused([&]{ CreateFloor( plant, {{"width", 40}, {"height", "20"}} ); }).find("height is metres"), string::npos );
		EXPECT_NE( Refused([&]{ CreateFloor( plant, {{"width", 40}, {"height", 20}, {"grid", 0}} ); }).find("grid must be above zero"), string::npos );
		Mutate( "deleteOeeLine( id:$id )", {{"id", packing}} );
		EXPECT_NE( Refused([&]{ CreateFloor( packing, {{"width", 40}, {"height", 20}} ); }).find("deleted"), string::npos );
		Mutate( "restoreOeeLine( id:$id )", {{"id", packing}} );
		EXPECT_EQ( Floors(plant), 0u ) << "a refused create made no floor";
		let hall = CreateFloor( plant, {{"width", 40}, {"height", 20}} );
		let floorId = Json::AsNumber<uint32>( hall, "id" );
		EXPECT_EQ( Number(hall, "width"), 40 );
		EXPECT_NE( Refused([&]{ CreateFloor( plant, {{"width", 10}, {"height", 10}} ); }).find("has a floor"), string::npos );
		EXPECT_ANY_THROW( DS()->ExecuteSync({Ƒ("insert into {}( oee_line_id, width, height, grid ) values( ?, 1, 1, 1 )", GetViewPtr(OeeTable::Floors)->SqlName()), {DB::Value{(uint)plant}}}) ) << "the unique index, the backstop";
		EXPECT_EQ( Floors(plant), 1u );
		EXPECT_NE( Refused([&]{ Mutate( "deleteOeeFloor( id:$id )", {{"id", floorId}} ); }).find("purge"), string::npos );
		EXPECT_EQ( Status([&]{ Mutate( "updateOeeFloor( id:$id, grid:1 )", {{"id", 999'999}} ); }), EHttpStatus::NotFound );

		//A shape of each kind, the wall's points as text, the rest as lists, read back as the column holds them.
		let filler = CreateShape( floorId, "Machine", Box(3, 3, 6, 4), {{"oeeMachineId", m1}} );
		let bottlingShape = CreateShape( floorId, "Line", Box(1, 1, 19, 8), {{"memberLineId", bottling}, {"label", "Bottling"}} );
		let conveyor = CreateShape( floorId, "Zone", Box(9, 4.5, 4, 1), {{"label", "Conveyor"}} );
		let wall = CreateShape( floorId, "Wall", "[[0,0],[40,0],[40,20],[0,20],[0,0]]" );
		let aisle = CreateShape( floorId, "Aisle", jarray{jarray{0, 10}, jarray{40, 10}} );
		let dock = CreateShape( floorId, "Label", jarray{jarray{38, 15}}, {{"label", "Dock"}, {"sort", 2}} );
		let rows = Mutate( "oeeFloorShapes( oeeFloorId:$floor ){ id kind oeeMachineId memberLineId points label sort }", {{"floor", floorId}} ).as_array();
		ASSERT_EQ( rows.size(), 6u ) << serialize( rows );
		let shape = [&]( uint32 id )->const jobject&{
			let p = std::ranges::find_if( rows, [id]( const jvalue& v ){ return Json::AsNumber<uint32>(v.as_object(), "id")==id; } );
			THROW_IF( p==rows.end(), "Shape {} wasn't read back.", id );
			return p->as_object();
		};
		EXPECT_EQ( Json::AsSV(shape(filler), "kind"), "Machine" );
		EXPECT_EQ( Json::AsNumber<uint32>(shape(filler), "oeeMachineId"), m1 );
		EXPECT_TRUE( shape(filler).at("memberLineId").is_null() );
		EXPECT_EQ( Json::AsSV(shape(filler), "points"), "[[3,3],[9,3],[9,7],[3,7]]" ) << "a list sent is spelled as text";
		EXPECT_TRUE( shape(filler).at("label").is_null() );
		EXPECT_EQ( Number(shape(filler), "sort"), 0 );
		EXPECT_EQ( Json::AsNumber<uint32>(shape(bottlingShape), "memberLineId"), bottling );
		EXPECT_EQ( Json::AsSV(shape(bottlingShape), "label"), "Bottling" );
		EXPECT_EQ( Json::AsSV(shape(conveyor), "points"), "[[9,4.5],[13,4.5],[13,5.5],[9,5.5]]" );
		EXPECT_EQ( Json::AsSV(shape(wall), "points"), "[[0,0],[40,0],[40,20],[0,20],[0,0]]" ) << "text sent is kept";
		EXPECT_EQ( Json::AsSV(shape(aisle), "kind"), "Aisle" );
		EXPECT_EQ( Json::AsSV(shape(dock), "label"), "Dock" );
		EXPECT_EQ( Number(shape(dock), "sort"), 2 );
		let read = Mutate( "oeeFloors( id:$id ){ id oeeLineId width height grid }", {{"id", floorId}} ).as_array();
		ASSERT_EQ( read.size(), 1u );
		EXPECT_EQ( Json::AsNumber<uint32>(read[0].as_object(), "oeeLineId"), plant );
		EXPECT_EQ( Number(read[0].as_object(), "grid"), 0.5 ) << "the default";

		//The shapes' refusals, each a BadRequest that writes nothing.
		let bottlingHall = CreateFloor( bottling, {{"width", 20}, {"height", 10}} );
		let bottlingFloor = Json::AsNumber<uint32>( bottlingHall, "id" );
		EXPECT_NE( Refused([&]{ CreateShape( bottlingFloor, "Machine", Box(1, 1, 2, 2), {{"oeeMachineId", m2}} ); }).find("isn't one line 'oeeFloorBottling' reaches"), string::npos ) << "a machine the line does not reach";
		EXPECT_NE( Refused([&]{ CreateShape( bottlingFloor, "Line", Box(1, 1, 2, 2), {{"memberLineId", packing}} ); }).find("isn't one line 'oeeFloorBottling' reaches"), string::npos );
		EXPECT_EQ( Status([&]{ CreateShape( bottlingFloor, "Machine", Box(1, 1, 2, 2), {{"oeeMachineId", 999'999}} ); }), EHttpStatus::NotFound );
		EXPECT_EQ( Status([&]{ CreateShape( bottlingFloor, "Line", Box(1, 1, 2, 2), {{"memberLineId", 999'999}} ); }), EHttpStatus::NotFound );
		EXPECT_EQ( Status([&]{ CreateShape( 999'999, "Label", jarray{jarray{1, 1}} ); }), EHttpStatus::NotFound );
		EXPECT_NE( Refused([&]{ CreateShape( floorId, "Machine", Box(20, 3, 6, 4), {{"oeeMachineId", m1}} ); }).find("is on the floor already"), string::npos ) << "a second shape for one machine";
		EXPECT_NE( Refused([&]{ CreateShape( floorId, "Line", Box(20, 3, 6, 4), {{"memberLineId", bottling}} ); }).find("is on the floor already"), string::npos );
		EXPECT_NE( Refused([&]{ CreateShape( floorId, "Zone", Box(39, 19, 2, 2) ); }).find("[41, 19] is outside the floor, 40 by 20"), string::npos ) << "a point outside the floor";
		EXPECT_NE( Refused([&]{ CreateShape( floorId, "Machine", jarray{jarray{20, 3}, jarray{26, 7}}, {{"oeeMachineId", m2}} ); }).find("closed polygon of three points or more, not 2"), string::npos ) << "a Machine shape of two points";
		EXPECT_NE( Refused([&]{ CreateShape( floorId, "Label", jarray{jarray{20, 3}, jarray{26, 7}} ); }).find("A Label is one point, not 2"), string::npos ) << "a Label of two";
		EXPECT_NE( Refused([&]{ CreateShape( floorId, "Wall", jarray{jarray{20, 3}} ); }).find("polyline of two points or more, not 1"), string::npos );
		EXPECT_NE( Refused([&]{ CreateShape( floorId, "Line", Box(20, 3, 6, 4), {{"memberLineId", plant}} ); }).find("is the floor's own"), string::npos ) << "the floor's own line as a Line shape";
		EXPECT_NE( Refused([&]{ CreateShape( floorId, "Box", Box(20, 3, 6, 4) ); }).find("kind is Machine, Line, Zone, Wall, Aisle or Label, not \"Box\""), string::npos ) << "a kind outside the six";
		EXPECT_NE( Refused([&]{ CreateShape( floorId, "Machine", Box(20, 3, 6, 4), {{"oeeMachineId", m2}, {"memberLineId", packing}} ); }).find("not a line"), string::npos ) << "memberLineId on the wrong kind";
		EXPECT_NE( Refused([&]{ CreateShape( floorId, "Zone", Box(20, 3, 6, 4), {{"oeeMachineId", m2}} ); }).find("names no machine or line"), string::npos ) << "oeeMachineId on the wrong kind";
		EXPECT_NE( Refused([&]{ CreateShape( floorId, "Line", Box(20, 3, 6, 4) ); }).find("memberLineId is required"), string::npos );
		EXPECT_NE( Refused([&]{ CreateShape( floorId, "Label", "not json" ); }).find("points must be"), string::npos );
		EXPECT_NE( Refused([&]{ Mutate( "createOeeFloorShape( oeeFloorId:$floor, kind:\"Label\" ){ id }", {{"floor", floorId}} ); }).find("points"), string::npos ) << "required";
		EXPECT_EQ( Shapes(floorId), 6u ) << "nothing was written";
		EXPECT_EQ( Shapes(bottlingFloor), 0u );
		//An update:  the points it moves to are held to the floor, a floor shrinks no further than its shapes, and a shape has no deleted.
		EXPECT_NE( Refused([&]{ Mutate( "updateOeeFloorShape( id:$id, points:$points )", {{"id", dock}, {"points", jarray{jarray{38, 21}}}} ); }).find("outside"), string::npos );
		EXPECT_NO_THROW( Mutate("updateOeeFloorShape( id:$id, points:$points, label:$label )", {{"id", dock}, {"points", jarray{jarray{39, 16}}}, {"label", "Loading dock"}}) );
		EXPECT_EQ( Json::AsSV(Mutate("oeeFloorShapes( id:$id ){ points label }", {{"id", dock}}).as_array()[0].as_object(), "points"), "[[39,16]]" );
		EXPECT_NE( Refused([&]{ Mutate( "updateOeeFloor( id:$id, width:8 )", {{"id", floorId}} ); }).find("[9, 3] is outside the floor, 8 by 20"), string::npos );
		EXPECT_NO_THROW( Mutate("updateOeeFloor( id:$id, grid:1 )", {{"id", floorId}}) );
		EXPECT_EQ( Number(Mutate("oeeFloors( id:$id ){ grid }", {{"id", floorId}}).as_array()[0].as_object(), "grid"), 1 );
		EXPECT_NE( Refused([&]{ Mutate( "deleteOeeFloorShape( id:$id )", {{"id", dock}} ); }).find("purge"), string::npos );
		EXPECT_EQ( Status([&]{ Mutate( "purgeOeeFloorShape( id:$id )", {{"id", 999'999}} ); }), EHttpStatus::NotFound );
		//An update's kind and keys are the stock update's to refuse, not the rules' to check as though written.
		EXPECT_NE( Refused([&]{ Mutate( "updateOeeFloorShape( id:$id, kind:$kind )", {{"id", dock}, {"kind", "Zone"}} ); }).find("'kind' can't be updated"), string::npos ) << "not a Zone's point count";
		EXPECT_NE( Refused([&]{ Mutate( "updateOeeFloorShape( id:$id, oeeMachineId:$machine )", {{"id", filler}, {"machine", m2}} ); }).find("can't be updated"), string::npos );

		//A new shape stands:  none through a deleted line, or for one.
		Mutate( "deleteOeeLine( id:$id )", {{"id", packing}} );
		EXPECT_NE( Refused([&]{ CreateShape( floorId, "Machine", Box(13, 13, 4, 4), {{"oeeMachineId", m2}} ); }).find("isn't one line 'oeeFloorPlant' reaches"), string::npos ) << "reached only through a deleted line";
		EXPECT_NE( Refused([&]{ CreateShape( floorId, "Line", Box(13, 13, 4, 4), {{"memberLineId", packing}} ); }).find("Line 'oeeFloorPacking' is deleted"), string::npos );
		Mutate( "restoreOeeLine( id:$id )", {{"id", packing}} );

		//A deleted machine keeps its shape, which reads and updates;  a new one for it is refused.
		let packer = CreateShape( floorId, "Machine", Box(13, 13, 4, 4), {{"oeeMachineId", m2}} );
		Mutate( "deleteOeeMachine( id:$id )", {{"id", m2}} );
		EXPECT_EQ( Count(OeeTable::FloorShapes, "oee_machine_id", m2), 1u );
		EXPECT_EQ( Mutate("oeeFloorShapes( id:$id ){ id }", {{"id", packer}}).as_array().size(), 1u );
		EXPECT_NO_THROW( Mutate("updateOeeFloorShape( id:$id, label:$label )", {{"id", packer}, {"label", "Packer"}}) );
		EXPECT_NE( Refused([&]{ CreateShape( floorId, "Machine", Box(20, 13, 4, 4), {{"oeeMachineId", m2}} ); }).find("is deleted:  restore it"), string::npos );
		Mutate( "restoreOeeMachine( id:$id )", {{"id", m2}} );

		//A member's purge strands the packer's shape:  Plant no longer reaches it.  The shape is kept, its points still held to the
		//floor, and purged as any;  a new one is refused.
		Mutate( "purgeOeeLineMember( id:$id )", {{"id", packerMember}} );
		EXPECT_EQ( Count(OeeTable::FloorShapes, "oee_machine_id", m2), 1u ) << "kept";
		EXPECT_NO_THROW( Mutate("updateOeeFloorShape( id:$id, points:$points )", {{"id", packer}, {"points", Box(14, 13, 4, 4)}}) ) << "its points alone";
		EXPECT_NE( Refused([&]{ Mutate( "updateOeeFloorShape( id:$id, points:$points )", {{"id", packer}, {"points", Box(38, 13, 4, 4)}} ); }).find("outside"), string::npos );
		EXPECT_NE( Refused([&]{ CreateShape( floorId, "Machine", Box(20, 13, 4, 4), {{"oeeMachineId", m2}} ); }).find("isn't one line 'oeeFloorPlant' reaches"), string::npos );
		Mutate( "purgeOeeFloorShape( id:$id )", {{"id", packer}} );
		EXPECT_EQ( Count(OeeTable::FloorShapes, "oee_machine_id", m2), 0u );

		//A machine's purge takes its shape and leaves the floor;  a line's takes its floor with its shapes, and its shape on the
		//floor above;  a floor's takes its shapes.
		CreateShape( bottlingFloor, "Label", jarray{jarray{1, 1}}, {{"label", "Filler"}} );
		Mutate( "purgeOeeMachine( id:$id )", {{"id", m1}} );
		pump1.Id = 0;
		EXPECT_EQ( Count(OeeTable::FloorShapes, "oee_machine_id", m1), 0u );
		EXPECT_EQ( Shapes(floorId), 5u );
		EXPECT_EQ( Floors(plant), 1u );
		Mutate( "purgeOeeLine( id:$id )", {{"id", bottling}} );
		std::erase( lines.Ids, bottling );
		EXPECT_EQ( Floors(bottling), 0u );
		EXPECT_EQ( Shapes(bottlingFloor), 0u );
		EXPECT_EQ( Count(OeeTable::FloorShapes, "member_line_id", bottling), 0u );
		EXPECT_EQ( Shapes(floorId), 4u ) << "the zone, the wall, the aisle and the dock";
		Mutate( "purgeOeeFloor( id:$id )", {{"id", floorId}} );
		EXPECT_EQ( Shapes(floorId), 0u );
		EXPECT_EQ( Floors(plant), 0u );
		EXPECT_EQ( Status([&]{ Mutate( "purgeOeeFloor( id:$id )", {{"id", floorId}} ); }), EHttpStatus::NotFound );
		EXPECT_TRUE( Mutate("oeeFloorShapes( oeeFloorId:$floor ){ id }", {{"floor", floorId}}).as_array().empty() );
	}

	//The floor's version (#666):  up by one with each write of its size or of a shape, and a mutation that names the one it read
	//is refused, a 409 writing nothing, where the floor has been written since - by another caller, or by the same request sent
	//before, whose answer was lost.
	TEST_F( OeeFloorTests, AFloorsVersion ){
		Lines lines;
		let plant = lines.Create( "oeeVersionPlant", "Area" );
		let floorId = Json::AsNumber<uint32>( CreateFloor(plant, {{"width", 40}, {"height", 20}}), "id" );
		let floor = [&]{ return Mutate( "oeeFloors( id:$id ){ version }", {{"id", floorId}} ).as_array().at( 0 ).as_object(); };
		EXPECT_TRUE( floor().at("version").is_null() ) << "none until the first write";
		let dock = CreateShape( floorId, "Label", jarray{jarray{38, 15}}, {{"label", "Dock"}, {"floorVersion", jvalue{}}} );//null is none.
		EXPECT_EQ( Number(floor(), "version"), 1 );
		Mutate( "updateOeeFloorShape( id:$id, label:$label )", {{"id", dock}, {"label", "Loading"}} );//named by nobody, it is not held to it.
		Mutate( "updateOeeFloor( id:$id, grid:1, floorVersion:2 )", {{"id", floorId}} );
		EXPECT_EQ( Number(floor(), "version"), 3 );

		let stale = [&]( string ql, jobject vars ){ EXPECT_EQ( Status([&]{ Mutate(ql, vars); }), EHttpStatus::Conflict ) << ql; };
		stale( "updateOeeFloor( id:$id, grid:2, floorVersion:2 )", {{"id", floorId}} );
		stale( "createOeeFloorShape( oeeFloorId:$floor, kind:\"Label\", points:\"[[1,1]]\", floorVersion:2 )", {{"floor", floorId}} );
		stale( "updateOeeFloorShape( id:$id, label:\"Dock\", floorVersion:null )", {{"id", dock}} );
		stale( "purgeOeeFloorShape( id:$id, floorVersion:4 )", {{"id", dock}} );
		stale( "purgeOeeFloor( id:$id, floorVersion:2 )", {{"id", floorId}} );
		EXPECT_NE( Refused([&]{ Mutate( "updateOeeFloor( id:$id, grid:2, floorVersion:\"3\" )", {{"id", floorId}} ); }).find("floorVersion is the floor's version as it was read"), string::npos );
		EXPECT_EQ( Number(floor(), "version"), 3 ) << "a refusal writes nothing";
		EXPECT_EQ( Shapes(floorId), 1u );
		EXPECT_ANY_THROW( Mutate("updateOeeFloor( id:$id, version:9 )", {{"id", floorId}}) ) << "the gateway's alone";

		//The editor's Save names it on its first mutation, the ones after it finding what that one left;  sent again it is stale.
		constexpr sv save{
			"mutation createOeeFloorShape( oeeFloorId:$oeeFloorId0, kind:$kind0, points:$points0, floorVersion:$floorVersion0 )"
			" updateOeeFloorShape( id:$id1, points:$points1 ) purgeOeeFloorShape( id:$id2 )" };
		let spare = CreateShape( floorId, "Label", jarray{jarray{2, 2}} );
		let vars = [&]( uint32 purged, double x ){ return jobject{
			{"oeeFloorId0", floorId}, {"kind0", "Wall"}, {"points0", jarray{jarray{0, 0}, jarray{x, 0}}}, {"floorVersion0", 4}, {"id1", dock}, {"points1", jarray{jarray{30, 15}}}, {"id2", purged} }; };
		EXPECT_EQ( Status([&]{ Mutate(string{save}, vars(999'999, 40)); }), EHttpStatus::NotFound );
		EXPECT_EQ( Number(floor(), "version"), 4 ) << "the refused request's go with its writes";
		Mutate( string{save}, vars(spare, 40) );
		EXPECT_EQ( Number(floor(), "version"), 7 );
		EXPECT_EQ( Shapes(floorId), 2u );
		stale( string{save}, vars(spare, 40) );
		EXPECT_EQ( Shapes(floorId), 2u ) << "the wall is made once";
		Mutate( "purgeOeeFloor( id:$id, floorVersion:7 )", {{"id", floorId}} );
		EXPECT_EQ( Floors(plant), 0u );
	}

	//The floor editor's Save (#482, docs/demo/spec.md *Editing*), one request in the page's spelling, each mutation with
	//variables of its own:  a purge, the floor grown, a shape moved into the new room, a shape made and the floor's height taken
	//in.  A mutation refused ends the request with nothing of it written (#666), as does one that is no floor's or shape's.  And
	//oeeFloorRights, what the editor offers and greys by:  every right while nothing enforces the two tables, the shapes' three
	//gone with oee_floor_shapes enforced and the suite's user granted nothing on it.
	TEST_F( OeeFloorTests, TheEditorsBatchAndItsRights ){
		Lines lines;
		let plant = lines.Create( "oeeEditPlant", "Area" );
		let floorId = Json::AsNumber<uint32>( CreateFloor(plant, {{"width", 40}, {"height", 20}}), "id" );
		let aisle = CreateShape( floorId, "Aisle", jarray{jarray{0, 10}, jarray{40, 10}} );
		let dock = CreateShape( floorId, "Label", jarray{jarray{38, 15}}, {{"label", "Dock"}} );
		let floor = [&]{ return Mutate( "oeeFloors( id:$id ){ width height grid }", {{"id", floorId}} ).as_array().at( 0 ).as_object(); };
		let byLine = Mutate( "oeeFloors( oeeLineId:$line ){ id }", {{"line", plant}} ).as_array();
		ASSERT_EQ( byLine.size(), 1u ) << "the editor reads its line's floor alone";
		EXPECT_EQ( Id(byLine[0]), floorId );
		let points = [&]( uint32 id ){ return string{ Json::AsSV(Mutate("oeeFloorShapes( id:$id ){ points }", {{"id", id}}).as_array().at(0).as_object(), "points") }; };

		Mutate(
			"mutation purgeOeeFloorShape( id:$id0 ) updateOeeFloor( id:$id1, width:$width1 ) updateOeeFloorShape( id:$id2, points:$points2, label:$label2 )"
			" createOeeFloorShape( oeeFloorId:$oeeFloorId3, kind:$kind3, points:$points3, sort:$sort3 ) updateOeeFloor( id:$id4, height:$height4, grid:$grid4 )",
			{ {"id0", aisle}, {"id1", floorId}, {"width1", 50}, {"id2", dock}, {"points2", jarray{jarray{45, 12}}}, {"label2", jvalue{}},
				{"oeeFloorId3", floorId}, {"kind3", "Wall"}, {"points3", jarray{jarray{0, 0}, jarray{50, 0}}}, {"sort3", 1}, {"id4", floorId}, {"height4", 15}, {"grid4", 1}} );
		EXPECT_EQ( Shapes(floorId), 2u ) << "the aisle purged, a wall made";
		EXPECT_EQ( Number(floor(), "width"), 50 );
		EXPECT_EQ( Number(floor(), "height"), 15 );
		EXPECT_EQ( Number(floor(), "grid"), 1 );
		EXPECT_EQ( points(dock), "[[45,12]]" ) << "moved into the room the update before it made";
		let rows = Mutate( "oeeFloorShapes( oeeFloorId:$floor ){ id kind points label sort }", {{"floor", floorId}} ).as_array();
		let wall = std::ranges::find_if( rows, []( let& row ){ return Json::AsSV( row.as_object(), "kind" )=="Wall"; } );
		ASSERT_NE( wall, rows.end() );
		EXPECT_EQ( Json::AsSV(wall->as_object(), "points"), "[[0,0],[50,0]]" );
		EXPECT_EQ( Number(wall->as_object(), "sort"), 1 );
		let label = std::ranges::find_if( rows, [&]( let& row ){ return Id( row )==dock; } );
		ASSERT_NE( label, rows.end() );
		EXPECT_TRUE( label->as_object().at("label").is_null() ) << "a null clears the text";

		EXPECT_NE( Refused([&]{ Mutate(
			"mutation updateOeeFloorShape( id:$id0, points:$points0 ) updateOeeFloorShape( id:$id1, points:$points1 ) updateOeeFloor( id:$id2, grid:$grid2 )",
			{{"id0", dock}, {"points0", jarray{jarray{44, 12}}}, {"id1", Id(*wall)}, {"points1", jarray{jarray{0, 0}, jarray{51, 0}}}, {"id2", floorId}, {"grid2", 2}} ); }).find("outside"), string::npos );
		EXPECT_EQ( points(dock), "[[45,12]]" ) << "nothing of a request refused part-way is written (#666)";
		EXPECT_EQ( Number(floor(), "grid"), 1 );
		EXPECT_NE( Refused([&]{ Mutate(
			"mutation updateOeeFloorShape( id:$id0, points:$points0 ) updateOeeLine( id:$id1, name:$name1 )",
			{{"id0", dock}, {"points0", jarray{jarray{44, 12}}}, {"id1", plant}, {"name1", "oeeEditPlant2"}} ); }).find("'updateOeeLine' can't be one of a request's several mutations"), string::npos ) << "a line's has a live side";
		EXPECT_EQ( points(dock), "[[45,12]]" );
		Mutate( "updateOeeFloorShape( id:$id, points:$points )", {{"id", dock}, {"points", jarray{jarray{44, 12}}}} );//the lines' lock was let go of with each rollback.
		EXPECT_EQ( points(dock), "[[44,12]]" );

		let rights = []{ return Mutate( "oeeFloorRights{ createFloor updateFloor createShape updateShape purgeShape }" ).as_object(); };
		for( sv right : {"createFloor", "updateFloor", "createShape", "updateShape", "purgeShape"} )
			EXPECT_TRUE( Json::AsBool(rights(), right) ) << right << ":  nothing enforces the floor's tables";
		EXPECT_EQ( Mutate("oeeFloorRights{ updateShape }").as_object().size(), 1u ) << "what was asked alone";
		EnforceResource( "gateway", "oeeFloorShapes", true );
		absl::Cleanup open = []{ try{ EnforceResource( "gateway", "oeeFloorShapes", false ); }catch( const std::exception& e ){ ADD_FAILURE() << "oeeFloorShapes wasn't opened again:  " << e.what(); } };
		let enforced = rights();
		for( sv right : {"createFloor", "updateFloor"} )
			EXPECT_TRUE( Json::AsBool(enforced, right) ) << right << ":  oee_floors is still open";
		for( sv right : {"createShape", "updateShape", "purgeShape"} )
			EXPECT_FALSE( Json::AsBool(enforced, right) ) << right;
		EXPECT_THROW( Mutate("updateOeeFloorShape( id:$id, label:$label )", {{"id", dock}, {"label", "Dock"}}), std::exception ) << "as the mutation is";
	}
}