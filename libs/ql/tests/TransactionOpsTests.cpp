//#577:  a stock op of several statements lands whole or not at all, and one handed a caller's transaction writes through it and
//publishes with its commit.
#include <gtest/gtest.h>
#include <jde/fwk/co/BlockAwait.h>
#include <jde/db/DBException.h>
#include <jde/db/IDataSource.h>
#include <jde/ql/ql.h>
#include <jde/ql/ops/MutationAwait.h>
#include "globals.h"

#define let const auto

namespace Jde::QL::Tests{
	using namespace Json;

	struct TransactionOpsTests : OpsFixture{
		α TearDown()->void override{
			for( let id : _items )
				Purge( "item_labels", "item_id", id );
			OpsFixture::TearDown();
			for( let id : _labels )
				Purge( "labels", "label_id", id );
			if( _itemType ){
				Purge( "item_types", "item_type_id", _itemType );
				DB::EnumCache::Clear( *QL().GetTablePtr("item_types") );
			}
		}
		α Label( sv name )ε->uint{ return _labels.emplace_back( Create(Ƒ(R"(mutation createLabel( name:"{}", color:"red" ){{ id }})", name)) ); }
		Ω Rows( sv table, sv name )ε->uint{ return Count( table, "where name=?", {DB::Value{string{name}}} ); }
		Ω Run( sp<DB::ITransaction> transaction, string mutation )ε->jvalue{
			return BlockAwait<TAwait<jvalue>,jvalue>( MutationAwait{ move(transaction), ParseM(move(mutation), {}, Schemas()), Creds{System} } );
		}
	protected:
		vector<uint> _labels;
		uint _itemType{};
	};

	TEST_F( TransactionOpsTests, AnAddThatFailsPartWayAddsNone ){
		let item = Item( "tx-add" );
		let label = Label( "tx-add-label" );
		auto added = Listen( "subscription ItemLabelAdded{ itemLabelAdded(subscriptionId:$id){ id } }" );
		try{
			Query( Ƒ("mutation addItemLabel( id:{}, labelId:[{},987654321] )", item, label) );
			ADD_FAILURE() << "the foreign key was not enforced";
		}
		catch( const DB::DBException& e ){
			EXPECT_EQ( e.Error, DB::EDbError::ForeignKey ) << e.what();
		}
		EXPECT_EQ( Count("item_labels", "where item_id=?", {DB::Value{item}}), 0u );
		EXPECT_TRUE( added->Changes.empty() );
		Query( Ƒ("mutation addItemLabel( id:{}, labelId:{} )", item, label) );//the connection is out of its transaction.
		EXPECT_EQ( added->Changes.size(), 1u );
	}

	//the nested rows are inserted first, in the mutation's order:  the label lands before the item its slug refuses.
	TEST_F( TransactionOpsTests, ANestedCreateThatFailsPartWayLeavesNoRow ){
		Item( "tx-nested-taken" );
		auto created = Listen( "subscription ItemLabelCreated{ itemLabelCreated(subscriptionId:$id){ itemId } }" );
		constexpr sv create{ R"(mutation createItemLabel( label:{{ name:"tx-nested", color:"red" }}, item:{{ name:"{0}", slug:"{0}", itemType:"Gadget" }} ))" };
		try{
			Query( Ƒ(create, "tx-nested-taken") );
			ADD_FAILURE() << "the natural key was not enforced";
		}
		catch( const DB::DBException& e ){
			EXPECT_EQ( e.Error, DB::EDbError::Duplicate ) << e.what();
		}
		EXPECT_EQ( Rows("labels", "tx-nested"), 0u );
		EXPECT_TRUE( created->Changes.empty() );

		Query( Ƒ(create, "tx-nested-free") );
		Track( AsNumber<uint>(QueryObject("item( slug:\"tx-nested-free\" ){ id }"), "id") );
		_labels.push_back( AsNumber<uint>(QueryArray("labels( name:\"tx-nested\" ){ id }").at(0).as_object(), "id") );
		EXPECT_EQ( created->Changes.size(), 1u );
		EXPECT_EQ( Count("item_labels", "where item_id=? and label_id=?", {DB::Value{_items.back()}, DB::Value{_labels.back()}}), 1u ) << "the row that links them";
	}
	//One side alone can't make the row, so it makes nothing:  it left the label behind and answered success.
	TEST_F( TransactionOpsTests, ANestedCreateWithoutTheOtherSideLeavesNoRow ){
		try{
			Query( R"(mutation createItemLabel( label:{ name:"tx-one-side", color:"red" } ))" );
			ADD_FAILURE() << "no item was given";
		}
		catch( const DB::DBException& e ){
			EXPECT_EQ( e.Error, DB::EDbError::NotNull ) << e.what();
		}
		EXPECT_EQ( Rows("labels", "tx-one-side"), 0u );
	}

	TEST_F( TransactionOpsTests, AHandedTransactionPublishesWithItsCommit ){
		let label = Label( "tx-commit-label" );
		auto created = Listen( "subscription ItemCreated{ itemCreated(subscriptionId:$id){ id } }" );
		auto updated = Listen( "subscription ItemUpdated{ itemUpdated(subscriptionId:$id){ id } }" );
		auto added = Listen( "subscription ItemLabelAdded{ itemLabelAdded(subscriptionId:$id){ id } }" );
		auto purged = Listen( "subscription LabelPurged{ labelPurged(subscriptionId:$id){ id } }" );
		let spare = Label( "tx-commit-spare" );
		let heard = [&]{ return created->Changes.size()+updated->Changes.size()+added->Changes.size()+purged->Changes.size(); };

		auto transaction = BlockAwait( DS().Begin() );
		let item = Track( AsNumber<uint>(Run(transaction, R"(mutation createItem( name:"tx-commit", slug:"tx-commit", itemType:"Gadget" ))").at(0).as_object(), "id") );
		Run( transaction, Ƒ(R"(mutation updateItem( id:{}, description:"set" ))", item) );
		Run( transaction, Ƒ("mutation addItemLabel( id:{}, labelId:{} )", item, label) );
		Run( transaction, Ƒ("mutation purgeLabel( id:{} )", spare) );
		EXPECT_EQ( heard(), 0u ) << "published before the commit";
		BlockAwait( transaction->Commit() );

		EXPECT_EQ( Count("items", "where item_id=? and description='set'", {DB::Value{item}}), 1u );
		EXPECT_EQ( Count("item_labels", "where item_id=?", {DB::Value{item}}), 1u );
		EXPECT_EQ( Rows("labels", "tx-commit-spare"), 0u );
		EXPECT_EQ( heard(), 4u );
		ASSERT_EQ( created->Changes.size(), 1u );
		EXPECT_EQ( AsNumber<uint>(created->Body(0), "id"), item );
	}
	TEST_F( TransactionOpsTests, AHandedTransactionRolledBackLeavesNothing ){
		let label = Label( "tx-rollback-label" );
		auto created = Listen( "subscription ItemCreated{ itemCreated(subscriptionId:$id){ id } }" );
		auto purged = Listen( "subscription LabelPurged{ labelPurged(subscriptionId:$id){ id } }" );
		for( let refused : {false, true} ){
			auto transaction = BlockAwait( DS().Begin() );
			Run( transaction, R"(mutation createItem( name:"tx-rollback", slug:"tx-rollback", itemType:"Gadget" ))" );
			Run( transaction, Ƒ("mutation purgeLabel( id:{} )", label) );
			if( refused ){//a later step's statement, whose failure the op leaves to its caller.
				EXPECT_THROW( Run(transaction, R"(mutation createItem( name:"tx-rollback", slug:"tx-rollback-2", itemType:"Gadget" ))"), DB::DBException );
				EXPECT_THROW( BlockAwait(transaction->Commit()), Exception );
			}
			else
				BlockAwait( transaction->Rollback() );
			EXPECT_EQ( Rows("items", "tx-rollback"), 0u );
			EXPECT_EQ( Rows("labels", "tx-rollback-label"), 1u );
			EXPECT_TRUE( created->Changes.empty() );
			EXPECT_TRUE( purged->Changes.empty() );
		}
	}
	//the enum's cached names stand until the transaction ends, a rollback's too:  a read outside may have cached the new one.
	TEST_F( TransactionOpsTests, AHandedTransactionClearsTheEnumWithItsEnd ){
		constexpr sv create{ R"(mutation createItem( name:"tx-enum", slug:"tx-enum", itemType:"Sprocket" ){ id })" };
		constexpr sv createType{ R"(mutation createItemType( id:7, name:"Sprocket" ))" };
		for( let commit : {false, true} ){
			EXPECT_NE( WhatOf(string{create}).find("Sprocket"), string::npos );//loads the cache, too.
			auto transaction = BlockAwait( DS().Begin() );
			Run( transaction, string{createType} );
			let cached = [&]{ return DB::EnumCache::Instance().Get( QL().GetTablePtr("item_types")->Name )!=nullptr; };
			EXPECT_TRUE( cached() );
			if( commit ){
				_itemType = 7;
				BlockAwait( transaction->Commit() );
			}
			else
				BlockAwait( transaction->Rollback() );
			EXPECT_FALSE( cached() ) << commit;
		}
		Track( Create(string{create}) );
	}
}