//#725:  a guest's generic select of a `personal` column, a person's name or identity - labels.color stands for one in the
//qlTests schema.  The guest's answer holds it as null, at the root and in a sub-table, and a filter, a groupBy or an orderBy on
//it is refused, 403, where the same query of a user who signed in is answered.  Rows are this suite's (`guest-…`).
#include <jde/fwk/co/BlockAwait.h>
#include <jde/ql/QLAwait.h>
#include <jde/ql/ql.h>
#include "globals.h"

#define let const auto

namespace Jde::QL::Tests{
	using namespace Json;

	struct GuestTests : OpsFixture{
		α TearDown()->void override{
			for( let id : _items )
				Purge( "item_labels", "item_id", id );
			OpsFixture::TearDown();
			for( let id : _labels )
				Purge( "labels", "label_id", id );
		}
		α Label( sv name )ε->uint{ return _labels.emplace_back( Create(Ƒ(R"(mutation createLabel( name:"{}", color:"red" ){{ id }})", name)) ); }
		Ω AsGuest( string ql )ε->jvalue{
			return BlockAwait( QLAwait<jvalue>{Parse(move(ql), {}, Schemas()), Creds{.Value=System, .Guest=true}, QLPtr()} );
		}
		Ω GuestStatus( string ql )ι->EHttpStatus{
			try{ AsGuest( move(ql) ); }
			catch( const Exception& e ){ return e.HttpStatus(); }
			return EHttpStatus::None;
		}
	private:
		vector<uint> _labels;
	};

	TEST_F( GuestTests, APersonalColumnReadsAsNull ){
		let id = Label( "guest-read" );
		let query = Ƒ( "label( id:{} ){{ id name color }}", id );
		let guest = AsGuest( query ).as_object();
		EXPECT_EQ( AsSV(guest, "name"), "guest-read" );
		ASSERT_TRUE( guest.contains("color") ) << serialize( guest );
		EXPECT_TRUE( guest.at("color").is_null() );
		EXPECT_EQ( AsSV(QueryObject(query), "color"), "red" );
	}
	TEST_F( GuestTests, ASubTablesPersonalColumnReadsAsNull ){
		let item = Item( "guest-nested" );
		let label = Label( "guest-nested-label" );
		Query( Ƒ("mutation addItemLabel( id:{}, labelId:[{}] )", item, label) );
		let query = Ƒ( "item( id:{} ){{ id labels{{ id name color }} }}", item );
		let guest = AsGuest( query ).as_object();
		let labels = AsArray( guest, "labels" );
		ASSERT_EQ( labels.size(), 1u ) << serialize( guest );
		EXPECT_EQ( AsSV(labels[0].as_object(), "name"), "guest-nested-label" );
		EXPECT_TRUE( labels[0].as_object().at("color").is_null() ) << serialize( guest );
		EXPECT_EQ( AsSV(AsArray(QueryObject(query), "labels")[0].as_object(), "color"), "red" );
	}
	TEST_F( GuestTests, AGuestMayNotFilterGroupOrSortByOne ){
		Label( "guest-refused" );
		for( let query : {R"(labels( color:"red", name:"guest-refused" ){ id })", R"(labels( groupBy:"color" ){ color count })", R"(labels( name:"guest-refused", orderBy:"color" ){ id })"} ){
			EXPECT_EQ( GuestStatus(query), EHttpStatus::Forbidden ) << query;
			EXPECT_EQ( WhatOf(query), "" ) << query;
		}
		EXPECT_EQ( GuestStatus(R"(labels( name:"guest-refused", orderBy:"name" ){ id name })"), EHttpStatus::None );
	}
}