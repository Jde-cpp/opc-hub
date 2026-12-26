//#238:  add/remove through a map table - item_labels, keyed (item_id, label_id), with no add/remove proc, so AddRemoveAwait's
//own statements run between the hooks - and the parent's nested select that reads the membership back through the map
//(SelectAwait::findMap).  With them the purge the map's fk refuses.  Rows are this suite's (`map-…`), purged in TearDown.
#include <gtest/gtest.h>
#include <jde/db/DBException.h>
#include "globals.h"

#define let const auto

namespace Jde::QL::Tests{
	using namespace Json;

	struct AddRemoveOpsTests : OpsFixture{
		α TearDown()->void override{
			for( let id : _items )
				Purge( "item_labels", "item_id", id );
			OpsFixture::TearDown();
			for( let id : _labels )
				Purge( "labels", "label_id", id );
		}
		α Label( sv name )ε->uint{ return _labels.emplace_back( Create(Ƒ(R"(mutation createLabel( name:"{}", color:"red" ){{ id }})", name)) ); }
		//the membership as a client reads it:  the parent row with its labels nested, through the map.
		Ω Labels( uint item )ε->vector<string>{
			vector<string> y;
			for( let& label : AsArray(QueryObject(Ƒ("item( id:{} ){{ id labels{{ id name }} }}", item)), "labels") )
				y.emplace_back( AsSV(label.get_object(), "name") );
			std::ranges::sort( y );
			return y;
		}
	private:
		vector<uint> _labels;
	};

	//several children in one add, the parent by `id` or by its column name, and each op's event with what the mutation said.
	TEST_F( AddRemoveOpsTests, AddAndRemoveThroughTheMap ){
		let item = Item( "map-add" );
		let red = Label( "map-add-red" );
		let blue = Label( "map-add-blue" );
		auto added = Listen( "subscription ItemLabelAdded{ itemLabelAdded(subscriptionId:$id){ id labelId } }" );
		auto removed = Listen( "subscription ItemLabelRemoved{ itemLabelRemoved(subscriptionId:$id){ id labelId } }" );

		Query( Ƒ("mutation addItemLabel( id:{}, labelId:[{},{}] )", item, red, blue) );
		EXPECT_EQ( Labels(item), (vector<string>{"map-add-blue","map-add-red"}) );
		EXPECT_EQ( Count("item_labels", "where item_id=?", {DB::Value{item}}), 2u );

		Query( Ƒ("mutation removeItemLabel( itemId:{}, labelId:{} )", item, red) );
		EXPECT_EQ( Labels(item), (vector<string>{"map-add-blue"}) );
		EXPECT_EQ( Count("item_labels", "where item_id=?", {DB::Value{item}}), 1u );

		ASSERT_EQ( added->Changes.size(), 1u );
		EXPECT_EQ( AsNumber<uint>(added->Body(0), "id"), item );
		EXPECT_EQ( AsArray(added->Body(0), "labelId").size(), 2u );
		ASSERT_EQ( removed->Changes.size(), 1u );
		EXPECT_EQ( AsNumber<uint>(removed->Body(0), "labelId"), red );
	}
	//access-review4 #10:  the event names the parent the statements took, as `id` whichever way it was sent, and the children they changed.
	TEST_F( AddRemoveOpsTests, AnEventIsWhatWasWritten ){
		let item = Item( "map-event" );
		let other = Item( "map-event-other" );
		let red = Label( "map-event-red" );
		let blue = Label( "map-event-blue" );
		auto added = Listen( "subscription ItemLabelAdded{ itemLabelAdded(subscriptionId:$id){ id itemId labelId } }" );
		auto removed = Listen( "subscription ItemLabelRemoved{ itemLabelRemoved(subscriptionId:$id){ id itemId labelId } }" );
		Query( Ƒ("mutation addItemLabel( id:{}, itemId:{}, labelId:{} )", other, item, red) );
		Query( Ƒ("mutation removeItemLabel( itemId:{}, labelId:[{},{}] )", item, blue, red) );
		ASSERT_EQ( added->Changes.size(), 1u );
		EXPECT_EQ( added->Body(0), (jobject{{"id", item}, {"itemId", item}, {"labelId", red}}) ) << serialize( added->Body(0) );
		ASSERT_EQ( removed->Changes.size(), 1u );
		EXPECT_EQ( removed->Body(0), (jobject{{"id", item}, {"itemId", item}, {"labelId", jarray{red}}}) ) << serialize( removed->Body(0) );
	}
	//A create's keys are its columns.  An object naming the other table made a row there too, or stood for its key.
	TEST_F( AddRemoveOpsTests, ACreateNestsNoRow ){
		let item = Item( "map-nest" );
		let label = Label( "map-nest-label" );
		auto created = Listen( "subscription ItemLabelCreated{ itemLabelCreated(subscriptionId:$id){ itemId labelId } }" );
		for( let& nested : {string{R"({ name:"map-nested", color:"red" })"}, Ƒ("{{ id:{} }}", label)} ){
			try{
				Query( Ƒ("mutation createItemLabel( itemId:{}, label:{} )", item, nested) );
				ADD_FAILURE() << "taken:  " << nested;
			}
			catch( const Exception& e ){
				EXPECT_NE( string{e.what()}.find("'label' can't be nested in a create:  create it first, and send its id."), string::npos ) << e.what();
				EXPECT_EQ( e.HttpStatus(), EHttpStatus::BadRequest );
			}
		}
		EXPECT_EQ( Count("labels", "where name=?", {DB::Value{string{"map-nested"}}}), 0u );
		EXPECT_TRUE( Labels(item).empty() );
		EXPECT_TRUE( created->Changes.empty() );

		Query( Ƒ("mutation createItemLabel( itemId:{}, labelId:{} )", item, label) );
		EXPECT_EQ( Labels(item), (vector<string>{"map-nest-label"}) );
		EXPECT_EQ( created->Changes.size(), 1u );
	}
	//the refusals - ql's for a mutation missing a side or on a table with no map, the database's for the map's key and fk - and
	//none of them reaches a subscriber (#47).
	TEST_F( AddRemoveOpsTests, AddRefusals ){
		let item = Item( "map-refuse" );
		let label = Label( "map-refuse-label" );
		auto added = Listen( "subscription ItemLabelAdded{ itemLabelAdded(subscriptionId:$id){ id } }" );
		EXPECT_NE( WhatOf(Ƒ("mutation addItemLabel( id:{} )", item)).find("labelId"), string::npos );//no child.
		EXPECT_NE( WhatOf(Ƒ("mutation addItemLabel( labelId:{} )", label)).find("itemId"), string::npos );//no parent.
		EXPECT_NE( WhatOf(Ƒ("mutation addItem( id:{}, labelId:{} )", item, label)).find("does not support add/remove"), string::npos );//items has no map.
		Query( Ƒ("mutation addItemLabel( id:{}, labelId:{} )", item, label) );
		try{
			Query( Ƒ("mutation addItemLabel( id:{}, labelId:{} )", item, label) );//(item_id, label_id) is the map's key.
			ADD_FAILURE() << "a duplicate membership was accepted";
		}
		catch( const DB::DBException& e ){
			EXPECT_EQ( e.Error, DB::EDbError::Duplicate ) << e.what();
		}
		try{
			Query( Ƒ("mutation addItemLabel( id:{}, labelId:987654321 )", item) );//a child that does not exist - the fk's.
			ADD_FAILURE() << "the foreign key was not enforced";
		}
		catch( const DB::DBException& e ){
			EXPECT_EQ( e.Error, DB::EDbError::ForeignKey ) << e.what();
		}
		EXPECT_EQ( Labels(item), (vector<string>{"map-refuse-label"}) );
		EXPECT_EQ( added->Changes.size(), 1u ) << "a refused add was published";
	}
	//#47 on the map:  removing what is not there changes nothing and tells nobody.
	TEST_F( AddRemoveOpsTests, RemovingAnAbsentChildIsNotAnEvent ){
		let item = Item( "map-absent" );
		let label = Label( "map-absent-label" );
		auto removed = Listen( "subscription ItemLabelRemoved{ itemLabelRemoved(subscriptionId:$id){ id } }" );
		Query( Ƒ("mutation removeItemLabel( id:{}, labelId:{} )", item, label) );
		EXPECT_TRUE( removed->Changes.empty() );
		EXPECT_TRUE( Labels(item).empty() );
	}
	//a purge is `delete from items where item_id=?`, and the map's fk has no cascade - a parent with children is refused by the
	//database, in place, until they are removed.  (The access tables with children purge through a proc for this reason.)
	TEST_F( AddRemoveOpsTests, APurgeWithChildrenIsRefusedByTheForeignKey ){
		let item = Item( "map-purge" );
		let label = Label( "map-purge-label" );
		auto purged = Listen( "subscription ItemPurged{ itemPurged(subscriptionId:$id){ id } }" );
		Query( Ƒ("mutation addItemLabel( id:{}, labelId:{} )", item, label) );
		try{
			Query( Ƒ("mutation purgeItem( id:{} )", item) );
			ADD_FAILURE() << "the parent was purged from under its children";
		}
		catch( const DB::DBException& e ){
			EXPECT_EQ( e.Error, DB::EDbError::ForeignKey ) << e.what();
		}
		EXPECT_EQ( Labels(item), (vector<string>{"map-purge-label"}) );
		EXPECT_TRUE( purged->Changes.empty() );

		Query( Ƒ("mutation removeItemLabel( id:{}, labelId:{} )", item, label) );
		Query( Ƒ("mutation purgeItem( id:{} )", item) );
		EXPECT_EQ( Count("items", "where item_id=?", {DB::Value{item}}), 0u );
		ASSERT_EQ( purged->Changes.size(), 1u );
		EXPECT_EQ( AsNumber<uint>(purged->Body(0), "id"), item );
	}
}