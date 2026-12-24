//#666:  a request's several mutations land together or not at all.  The stock ops share one transaction and publish with its
//commit;  a custom mutation is refused, but for one its IQL's BatchMutation answers, which holds its lock for the request.
#include <gtest/gtest.h>
#include <absl/cleanup/cleanup.h>
#include <jde/fwk/co/BlockAwait.h>
#include <jde/access/IAcl.h>
#include <jde/db/DBException.h>
#include <jde/db/IDataSource.h>
#include <jde/db/meta/AppSchema.h>
#include <jde/ql/Batch.h>
#include <jde/ql/ops/MutationAwait.h>
#include "globals.h"

#define let const auto

namespace Jde::QL::Tests{
	using namespace Json;

	//A QL whose labels are a custom mutation's, the stock op under a lock of the labels' own:  alone, the lock is the mutation's;
	//one of several, it is refused, or, where Joins, the lock is the request's and the op writes through its transaction.
	struct LabelQL final : LocalQL{
		LabelQL()ι:LocalQL{ Tests::Schemas(), {} }{}
		struct Await final : TAwait<jvalue>{
			Await( LabelQL& ql, MutationQL&& m, Creds creds, sp<Batch> batch, SL sl )ι:TAwait<jvalue>{ sl }, _ql{ ql }, _mutation{ move(m) }, _creds{ move(creds) }, _batch{ move(batch) }{}
		private:
			α Suspend()ι->void override{ Execute(); }
			α Execute()ι->TAwait<jvalue>::Task{
				try{
					++_ql.Answered;
					jvalue y;
					if( _batch ){
						_ql.Held.push_back( !_ql.Edits.TryLock() );
						co_await _batch->Lock( _ql.Edits, _mutation.CommandName, _sl );
						co_await _batch->Open( Tests::DS().shared_from_this(), _sl );
						y = co_await MutationAwait{ _batch->Transaction(), move(_mutation), _creds, _sl };
					}
					else{
						auto held = co_await _ql.Edits.Lock();
						y = co_await MutationAwait{ move(_mutation), _creds, nullptr, _sl };
					}
					Resume( move(y) );
				}
				catch( runtime_error& e ){
					ResumeExp( move(e) );
				}
			}
			LabelQL& _ql;
			MutationQL _mutation;
			Creds _creds;
			sp<Batch> _batch;
		};
		α CustomQuery( TableQL&, Creds, SL )ι->up<TAwait<jvalue>> override{ return nullptr; }
		α CustomMutation( MutationQL& m, Creds creds, SL sl )ι->up<TAwait<jvalue>> override{
			return m.TableName()=="labels" ? mu<Await>( *this, move(m), move(creds), nullptr, sl ) : nullptr;
		}
		α BatchMutation( MutationQL& m, Creds creds, sp<Batch> batch, SL sl )ι->up<TAwait<jvalue>> override{
			return Joins && m.TableName()=="labels" ? mu<Await>( *this, move(m), move(creds), move(batch), sl ) : nullptr;
		}
		α LogQuery( TableQL&&, Creds, SL )ε->up<TAwait<jvalue>> override{ return nullptr; }
		α LogSettingsQuery( TableQL&&, Creds, SL )ε->up<TAwait<jvalue>> override{ return nullptr; }
		α StatusQuery( TableQL&&, Creds, SL )ε->jobject override{ return {}; }

		bool Joins{};
		CoMutex Edits;
		uint Answered{};//awaits that ran.
		vector<bool> Held;//whether Edits was held as each of a request's several began.
	};

	struct BatchTests : OpsFixture{
		α TearDown()->void override{
			OpsFixture::TearDown();
			for( let& name : _labels )
				DS().ExecuteSync( {Ƒ("delete from {}labels where name=?", Schemas().front()->Prefix), {DB::Value{name}}} );
			if( _itemType ){
				Purge( "item_types", "item_type_id", _itemType );
				DB::EnumCache::Clear( *QL().GetTablePtr("item_types") );
			}
		}
		Ω Rows( sv table, sv name )ε->uint{ return Count( table, "where name=?", {DB::Value{string{name}}} ); }
		α TrackItem( sv slug )ε->uint{ return Track( AsNumber<uint>(QueryObject(Ƒ("item( slug:\"{}\" ){{ id }}", slug)), "id") ); }
		α Label( string name )ι->string{ return _labels.emplace_back( move(name) ); }//purged by its name:  a refused request answers no id.
	protected:
		uint _itemType{};//purged once its items are.
	private:
		vector<string> _labels;
	};

	TEST_F( BatchTests, SeveralLandTogether ){
		auto created = Listen( "subscription ItemCreated{ itemCreated(subscriptionId:$id){ id } }" );
		auto updated = Listen( "subscription ItemUpdated{ itemUpdated(subscriptionId:$id){ id } }" );
		Label( "batch-a-label" );
		let y = Query( R"(mutation createItem( name:"batch-a", slug:"batch-a", itemType:"Gadget" ){ id } updateItem( slug:"batch-a", description:"set" ) createLabel( name:"batch-a-label", color:"red" ){ id })" );
		let item = TrackItem( "batch-a" );
		ASSERT_TRUE( y.is_array() ) << serialize(y);
		ASSERT_EQ( y.get_array().size(), 2u ) << "one for each that asked for a result:  " << serialize(y);
		EXPECT_EQ( AsNumber<uint>(y.get_array()[0].as_object(), "id"), item );
		EXPECT_EQ( Count("items", "where item_id=? and description='set'", {DB::Value{item}}), 1u ) << "the update finds the row the create before it made";
		EXPECT_EQ( Rows("labels", "batch-a-label"), 1u );
		EXPECT_EQ( created->Changes.size(), 1u );
		EXPECT_EQ( updated->Changes.size(), 1u );
	}

	TEST_F( BatchTests, AStatementRefusedPartWayWritesNothing ){
		Item( "batch-taken" );
		auto created = Listen( "subscription ItemCreated{ itemCreated(subscriptionId:$id){ id } }" );
		auto labelled = Listen( "subscription LabelCreated{ labelCreated(subscriptionId:$id){ id } }" );
		constexpr sv batch{ R"(mutation createItem( name:"batch-b", slug:"batch-b", itemType:"Gadget" ) createLabel( name:"batch-b-label", color:"red" ) createItem( name:"batch-b2", slug:"{}", itemType:"Gadget" ))" };
		try{
			Query( Ƒ(batch, "batch-taken") );
			ADD_FAILURE() << "the natural key was not enforced";
		}
		catch( const DB::DBException& e ){
			EXPECT_EQ( e.Error, DB::EDbError::Duplicate ) << e.what();
		}
		EXPECT_EQ( Rows("items", "batch-b"), 0u ) << "what came before the refusal";
		EXPECT_EQ( Rows("labels", "batch-b-label"), 0u );
		EXPECT_TRUE( created->Changes.empty() );
		EXPECT_TRUE( labelled->Changes.empty() );

		Label( "batch-b-label" );
		Query( Ƒ(batch, "batch-b2") );//the connection is out of its transaction.
		TrackItem( "batch-b" );
		TrackItem( "batch-b2" );
		EXPECT_EQ( Rows("labels", "batch-b-label"), 1u );
		EXPECT_EQ( created->Changes.size(), 2u );
		EXPECT_EQ( labelled->Changes.size(), 1u );
	}
	//a refusal that is no statement's leaves the transaction open, for the engine to roll back.
	TEST_F( BatchTests, ACheckRefusedPartWayWritesNothing ){
		auto created = Listen( "subscription ItemCreated{ itemCreated(subscriptionId:$id){ id } }" );
		let what = WhatOf( R"(mutation createItem( name:"batch-c", slug:"batch-c", itemType:"Gadget" ) addItemLabel( id:1 ))" );
		EXPECT_NE( what.find("Could not find 'labelId'"), string::npos ) << what;
		EXPECT_EQ( Rows("items", "batch-c"), 0u );
		EXPECT_TRUE( created->Changes.empty() );
		Item( "batch-c" );//the connection is out of its transaction.
	}

	//The row a slug names is the one it named as its mutation ran:  by the commit the slug is another row's, or none's.
	TEST_F( BatchTests, AnEventCarriesTheRowItsSlugNamed ){
		let item = Item( "batch-g" );
		auto deleted = Listen( "subscription ItemDeleted{ itemDeleted(subscriptionId:$id){ id } }" );
		auto updated = Listen( "subscription ItemUpdated{ itemUpdated(subscriptionId:$id){ id description } }" );
		Query( Ƒ(R"(mutation updateItem( slug:"batch-g", description:"first" ) deleteItem( slug:"batch-g" ) updateItem( id:{}, slug:"batch-g-old" ) createItem( name:"batch-g2", slug:"batch-g", itemType:"Gadget" ))", item) );
		let other = TrackItem( "batch-g" );
		ASSERT_NE( other, item );
		ASSERT_EQ( deleted->Changes.size(), 1u );
		EXPECT_EQ( AsNumber<uint>(deleted->Body(0), "id"), item ) << "not " << other << ", which has the slug now";
		ASSERT_EQ( updated->Changes.size(), 2u );
		EXPECT_EQ( AsNumber<uint>(updated->Body(0), "id"), item );
		EXPECT_EQ( AsSV(updated->Body(0), "description"), "first" );
	}

	//An enum's row made by one mutation is a name to the ones after it, and to nobody once the request is refused.
	TEST_F( BatchTests, AnEnumsNewNameIsReadInTheRequestThatMakesIt ){
		constexpr sv create{ R"(mutation createItem( name:"batch-h", slug:"batch-h", itemType:"Sprocket" ){ id })" };
		EXPECT_NE( WhatOf(string{create}).find("Sprocket"), string::npos );//and the cache is loaded without it.
		Item( "batch-h-taken" );
		constexpr sv batch{ R"(mutation createItemType( id:7, name:"Sprocket" ) createItem( name:"batch-h", slug:"batch-h", itemType:"Sprocket" ) createItem( name:"batch-h2", slug:"{}", itemType:"Sprocket" ))" };
		EXPECT_THROW( Query(Ƒ(batch, "batch-h-taken")), DB::DBException );
		EXPECT_NE( WhatOf(string{create}).find("Sprocket"), string::npos ) << "the refused request's name";
		EXPECT_EQ( Rows("items", "batch-h"), 0u );

		_itemType = 7;
		Query( Ƒ(batch, "batch-h2") );
		TrackItem( "batch-h" );
		TrackItem( "batch-h2" );
		EXPECT_EQ( Count("items", "where item_type_id=7"), 2u );
		EXPECT_EQ( AsSV(QueryObject("item( slug:\"batch-h\" ){ itemType }"), "itemType"), "Sprocket" );
	}

	//The right is asked before the batch takes a connection, or waits for one.
	TEST_F( BatchTests, ACallerWithNoRightOpensNoTransaction ){
		struct Acl final : Access::IAcl{
			α Test( str, str, Access::ERights, UserPK, SL sl )ε->void override{ throw Exception{ sl, {ELogTags::Access, 0, EHttpStatus::Forbidden}, "refused" }; }
			α TestSystem( str, str, Access::ERights, UserPK, SL )ε->void override{}
			α TestUser( UserPK, SL )Ε->void override{}
			α Rights( str, str, UserPK )ι->Access::ERights override{ return Access::ERights::None; }
			α UserName( UserPK )ι->string override{ return {}; }
		};
		auto& schema = *Schemas().front();
		absl::Cleanup restore = [&, was=schema.Authorizer]{ schema.Authorizer = was; };
		schema.Authorizer = ms<Acl>();
		auto batch = ms<Batch>();
		let what = WhatOf( [&]{
			BlockAwait<TAwait<jvalue>,jvalue>( MutationAwait{ParseM(R"(mutation createItem( name:"batch-i", slug:"batch-i", itemType:"Gadget" ))", {}, Schemas()), Creds{UserPK{1}}, QLPtr(), batch, SRCE_CUR} );
		} );
		EXPECT_EQ( what, "refused" );
		EXPECT_EQ( batch->Transaction(), nullptr );
	}

	TEST_F( BatchTests, ACustomMutationIsRefused ){
		auto ql = ms<LabelQL>();
		constexpr sv batch{ R"(mutation createItem( name:"batch-d", slug:"batch-d", itemType:"Gadget" ) createLabel( name:"batch-d-label", color:"red" ))" };
		string what; EHttpStatus status{};
		try{
			ql->QuerySync<jvalue>( string{batch}, {}, System );
		}
		catch( const Exception& e ){
			what = e.what(); status = e.HttpStatus();
		}
		EXPECT_EQ( status, EHttpStatus::BadRequest );
		EXPECT_NE( what.find("'createLabel' can't be one of a request's several mutations"), string::npos ) << what;
		EXPECT_EQ( Rows("items", "batch-d"), 0u ) << "the create before it";
		EXPECT_EQ( Rows("labels", "batch-d-label"), 0u );
		EXPECT_EQ( ql->Answered, 0u ) << "refused before it ran";

		Label( "batch-d-label" );
		ql->QuerySync<jvalue>( R"(mutation createLabel( name:"batch-d-label", color:"red" ))", {}, System );//alone, it is the custom mutation's as before.
		EXPECT_EQ( ql->Answered, 1u );
		EXPECT_EQ( Rows("labels", "batch-d-label"), 1u );
	}

	TEST_F( BatchTests, ACustomMutationThatJoinsHoldsItsLockForTheRequest ){
		auto ql = ms<LabelQL>();
		ql->Joins = true;
		Item( "batch-e-taken" );
		constexpr sv batch{ R"(mutation createLabel( name:"batch-e1", color:"red" ) createLabel( name:"batch-e2", color:"red" ) createItem( name:"batch-e", slug:"{}", itemType:"Gadget" ))" };
		EXPECT_THROW( ql->QuerySync<jvalue>(Ƒ(batch, "batch-e-taken"), {}, System), DB::DBException );
		EXPECT_EQ( ql->Held, (vector<bool>{false, true}) ) << "taken by the first, and still held for the second";
		EXPECT_EQ( Rows("labels", "batch-e1")+Rows("labels", "batch-e2"), 0u ) << "its writes go with the request's";
		EXPECT_TRUE( ql->Edits.TryLock() ) << "let go of with the rollback";

		Label( "batch-e1" ); Label( "batch-e2" );
		ql->QuerySync<jvalue>( Ƒ(batch, "batch-e"), {}, System );
		TrackItem( "batch-e" );
		EXPECT_EQ( Rows("labels", "batch-e1")+Rows("labels", "batch-e2"), 2u );
		EXPECT_TRUE( ql->Edits.TryLock() ) << "let go of with the commit";
	}
	//After the transaction opens, the lock's holder could be a mutation waiting on that transaction.
	TEST_F( BatchTests, ALockAskedForAfterTheTransactionOpensIsRefused ){
		auto ql = ms<LabelQL>();
		ql->Joins = true;
		let what = WhatOf( [&]{ ql->QuerySync<jvalue>( R"(mutation createItem( name:"batch-f", slug:"batch-f", itemType:"Gadget" ) createLabel( name:"batch-f-label", color:"red" ))", {}, System ); } );
		EXPECT_NE( what.find("'createLabel' follows a mutation of another table"), string::npos ) << what;
		EXPECT_EQ( Rows("items", "batch-f"), 0u );
		EXPECT_TRUE( ql->Edits.TryLock() );
	}

	struct StubTransaction final : DB::ITransaction{
		α Query( DB::Sql&&, bool, SL )ε->DB::QueryAwait override{ throw std::logic_error{"no server"}; }
		α Syntax()ι->const DB::Syntax& override{ return DB::Syntax::Instance(); }
		uint Rollbacks{};
		bool Lost{};//its connection, with the commit's answer.
	private:
		α Start( SL )ι->AnyVoidTask override{ co_return; }
		α End( bool commit, SL )ι->AnyVoidTask override{
			if( commit && Lost )
				throw DB::DBException{ DB::EDbError::Connection, DB::Sql{"commit"}, "Lost connection to the server.", {ELogLevel::NoLog} };
			Rollbacks += commit ? 0 : 1;
			co_return;
		}
	};
	struct StubDS final : DB::IDataSource{
		α Disconnect()ε->void override{}
		α SetConfig( const jobject& )ε->void override{}
		α ServerMeta()ι->DB::IServerMeta& override{ std::abort(); }
		α Query( DB::Sql&&, bool, SL )ε->DB::QueryAwait override{ throw std::logic_error{"no server"}; }
		α Syntax()ι->const DB::Syntax& override{ return DB::Syntax::Instance(); }
		sp<StubTransaction> Transaction{ ms<StubTransaction>() };
	protected:
		α NewTransaction( SL )ε->sp<DB::ITransaction> override{ return Transaction; }
		α Execute( DB::Sql&&, SL, Params )ε->uint override{ throw std::logic_error{"no server"}; }
		α InsertSeqSyncUInt( DB::InsertClause&&, SL )ε->uint override{ throw std::logic_error{"no server"}; }
	};
	//The writes may stand, so it is no refusal's type, and says neither the statement nor that nothing was written.
	TEST( BatchUnitTests, ACommitThatFailsIsACommitException ){
		auto ds = ms<StubDS>();
		ds->Transaction->Lost = true;
		let run = [&]{
			BlockAwait( DB::TransactionAwait{Batch::Run([&]( sp<Batch> batch )->AnyVoidTask{ co_await batch->Open( ds ); }), SRCE_CUR} );
		};
		try{
			run();
			ADD_FAILURE() << "the commit failed";
		}
		catch( const CommitException& e ){
			EXPECT_EQ( e.HttpStatus(), EHttpStatus::ServiceUnavailable );
			EXPECT_NE( string{e.what()}.find("isn't known whether they are written"), string::npos ) << e.what();
			EXPECT_EQ( string{e.what()}.find("Lost connection"), string::npos ) << e.what();
		}
		EXPECT_EQ( ds->Transaction->Rollbacks, 0u );
	}
	TEST( BatchUnitTests, ASecondDataSourceIsRefused ){
		auto first = ms<StubDS>(); auto second = ms<StubDS>();
		Batch batch;
		let open = [&]( sp<DB::IDataSource> ds ){ BlockAwait( DB::TransactionAwait{batch.Open(move(ds)), SRCE_CUR} ); };
		open( first );
		open( first );//the same again is the transaction it has.
		EXPECT_EQ( batch.Transaction(), first->Transaction );
		let what = WhatOf( [&]{ open(second); } );
		EXPECT_NE( what.find("more than one database"), string::npos ) << what;
		BlockAwait( DB::TransactionAwait{batch.End(false), SRCE_CUR} );
		EXPECT_EQ( first->Transaction->Rollbacks, 1u );
		EXPECT_EQ( second->Transaction->Rollbacks, 0u ) << "never begun";
	}
}