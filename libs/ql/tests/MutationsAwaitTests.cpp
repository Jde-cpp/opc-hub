//A8: the mutation half of the engine moved out of QLAwait<jvalue>::Execute into MutationsAwait.  These pin the shaping it does -
//trim to the result request, wrap in the command name unless the document was raw, one object or a list - against an IQL that
//answers every mutation itself, the way the app servers' custom mutations do.  No data source: `status` is a system name, so the
//parser resolves no table and MutationAwait never reaches the crud ops.
#include <gtest/gtest.h>
#include <jde/fwk/co/BlockAwait.h>
#include <jde/ql/Batch.h>
#include <jde/ql/ops/MutationsAwait.h>
#include <jde/ql/ql.h>
#include "NullQL.h"

#define let const auto

namespace Jde::QL::Tests{
	//resolves in await_ready - the value never leaves this thread.
	struct ReadyAwait final : TAwait<jvalue>{
		ReadyAwait( jvalue v, SRCE )ι:TAwait<jvalue>{sl}, _v{move(v)}{}
		α await_ready()ι->bool override{ return true; }
		α Suspend()ι->void override{ ASSERT(false); }
		α await_resume()ε->jvalue override{ return move(_v); }
	private:
		jvalue _v;
	};
	struct AnsweringQL final : NullQL{
		α CustomMutation( MutationQL&, Creds, SL )ι->up<TAwait<jvalue>> override{ ++Answered; return mu<ReadyAwait>( jarray{ jobject{{"id",7},{"name","seven"},{"rowCount",1}} } ); }
		α BatchMutation( MutationQL& m, Creds creds, sp<Batch>, SL sl )ι->up<TAwait<jvalue>> override{ return CustomMutation( m, move(creds), sl ); }//one of several, it joins (BatchTests has the one that can't).
		uint Answered{};
	};
	//answers as a server's read-back does:  an object column and an array column, neither the shape that was written.
	struct ReadBackQL final : NullQL{
		α CustomMutation( MutationQL&, Creds, SL )ι->up<TAwait<jvalue>> override{ return mu<ReadyAwait>( jobject{ {"value", jobject{{"ns",5},{"i",5001}}}, {"items", jarray{1,2,100}} } ); }
	};
	Ω run( sv document, sp<IQL> ql, bool returnRaw=true )ε->jvalue{
		static const vector<sp<DB::AppSchema>> noSchemas;
		auto request = Parse( string{document}, {}, noSchemas, returnRaw );
		return BlockAwait<MutationsAwait,jvalue>( MutationsAwait{move(request.Mutations()), Creds{UserPK{UserPK::System}}, move(ql), SRCE_CUR} );
	}

	TEST( MutationsAwaitTests, ResultIsTrimmedToTheRequest ){
		auto ql = ms<AnsweringQL>();
		let y = run( "mutation createStatus( slug:\"x\" ){ id name }", ql );
		EXPECT_EQ( y, (jvalue{ jobject{{"id",7},{"name","seven"}} }) ) << serialize(y);//rowCount and the arg are not asked for.
		EXPECT_EQ( ql->Answered, 1u );
	}
	//A column the mutation answered is its answer whole, the arguments filling only the columns it lacks:  merged in, updateVariable's
	//ExpandedNodeId kept the uri it was written with though the server read it back as an index, and a clamped array gained the
	//element that was asked for (reviews-issue/423-clients-writes.md W4).
	TEST( MutationsAwaitTests, AnAnsweredColumnIsNotMergedWithTheArguments ){
		let y = run( R"(mutation updateStatus( id:7, value:{nsu:"urn:x", i:5001}, items:[1,2,999], slug:"x" ){ value items slug })", ms<ReadBackQL>() );
		EXPECT_EQ( y, (jvalue{ jobject{{"value", jobject{{"ns",5},{"i",5001}}}, {"items", jarray{1,2,100}}, {"slug","x"}} }) ) << serialize(y);
	}
	TEST( MutationsAwaitTests, ANonRawDocumentWrapsInTheCommandName ){
		auto ql = ms<AnsweringQL>();
		let y = run( "mutation createStatus( slug:\"x\" ){ id }", ql, false );
		EXPECT_EQ( y, (jvalue{ jobject{{"createStatus", jobject{{"id",7}}}} }) ) << serialize(y);
	}
	TEST( MutationsAwaitTests, SeveralMutationsAreAList ){
		auto ql = ms<AnsweringQL>();
		let y = run( "mutation createStatus( slug:\"x\" ){ id } updateStatus( id:7 ){ name }", ql );
		EXPECT_EQ( y, (jvalue{ jarray{ jobject{{"id",7}}, jobject{{"name","seven"}} } }) ) << serialize(y);
		EXPECT_EQ( ql->Answered, 2u );
	}
	TEST( MutationsAwaitTests, NoResultRequestNoResult ){
		auto ql = ms<AnsweringQL>();
		let y = run( "mutation createStatus( slug:\"x\" )", ql );
		EXPECT_TRUE( y.is_array() && y.get_array().empty() ) << serialize(y);//asked for nothing back; the mutation still ran.
		EXPECT_EQ( ql->Answered, 1u );
	}

	//ql-review4 #9:  a mutation ran inside the one before it's await_suspend, so a request of enough of them took the stack.
	struct MutationsStackQL final : NullQL{
		α CustomMutation( MutationQL&, Creds, SL )ι->up<TAwait<jvalue>> override{ return nullptr; }
		α BatchMutation( MutationQL&, Creds, sp<Batch>, SL )ι->up<TAwait<jvalue>> override{ Stack.Mark(); return mu<InlineAwait>( jobject{{"id",7}} ); }
		StackSpan Stack;
	};
	TEST( MutationsAwaitTests, SiblingsShareTheStack ){
		auto ql = ms<MutationsStackQL>();
		string document{ "mutation" };
		for( uint i=0; i<500; ++i )
			document += " updateStatus( id:7 ){ id }";
		EXPECT_EQ( run(document, ql).as_array().size(), 500u );
		EXPECT_EQ( ql->Stack.Marks, 500u );
		EXPECT_LT( ql->Stack.Bytes(), 32*1024u ) << "stack under the last of its siblings";
	}

	//What a result request and the subscription fan-out read:  the mutation's result with its extrapolated arguments merged in.
	//Nested objects merge recursively and arrays union de-duped, rather than b replacing a.  Moved here from fwk's JsonTests.
	TEST( MutationsAwaitTests, Combine ){
		let a = jobject{ {"nested", jobject{{"x",1}}}, {"arr", jarray{1,2}}, {"onlyA", true} };
		let b = jobject{ {"nested", jobject{{"y",2}}}, {"arr", jarray{2,3}}, {"onlyB", "s"} };
		let y = Combine( a, b );

		let& nested = y.at("nested").as_object();
		ASSERT_EQ( nested.size(), 2u ) << serialize(y);
		EXPECT_EQ( nested.at("x").as_int64(), 1 );
		EXPECT_EQ( nested.at("y").as_int64(), 2 );

		let& arr = y.at("arr").as_array();
		ASSERT_EQ( arr.size(), 3u ) << "arrays union rather than concatenate - the shared 2 appears once: " << serialize(y);
		EXPECT_EQ( arr[0].as_int64(), 1 );
		EXPECT_EQ( arr[2].as_int64(), 3 );

		EXPECT_TRUE( y.at("onlyA").as_bool() );//keys from either side survive.
		EXPECT_EQ( y.at("onlyB").as_string(), "s" );

		//a collision that is neither two objects nor two arrays keeps a's value: there is no else branch.
		EXPECT_EQ( Combine(jobject{{"k",1}}, jobject{{"k",2}}).at("k").as_int64(), 1 );
		EXPECT_TRUE( Combine(jobject{{"k",jobject{{"x",1}}}}, jobject{{"k",2}}).at("k").is_object() );
		EXPECT_EQ( Combine(jobject{}, b).size(), b.size() );
	}
}