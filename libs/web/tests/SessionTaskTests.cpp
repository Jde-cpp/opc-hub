#include <jde/web/SessionTask.h>

#define let const auto
namespace Jde::Web{
	//Resumed by hand, one of each family.
	struct ByHand final : TAwait<int>{
		α Suspend()ι->void override{}
	};
	struct AnyByHand final : AnyAwait<int>{
		α Suspend()ι->void override{}
	};
	struct Outcome final{ bool Done{}; bool OnStrand{}; int Value{}; string Error; };

	struct FakeSession final : std::enable_shared_from_this<FakeSession>{
		using StrandType = net::strand<net::io_context::executor_type>;
		FakeSession( net::io_context* ctx )ι:_strand{ ctx ? net::make_strand(*ctx) : optional<StrandType>{} }{}
		α Strand()Ι->const optional<StrandType>&{ return _strand; }
		Ŧ Run( T& awaitable, Outcome& y )ι->SessionTask{
			try{
				y.Value = co_await awaitable;
			}
			catch( runtime_error& e ){
				y.Error = e.what();
			}
			y.OnStrand = _strand && _strand->running_in_this_thread();
			y.Done = true;
		}
	private:
		optional<StrandType> _strand;
	};

	template<class T> struct SessionTaskTests : ::testing::Test{
	protected:
		α Start( bool open=true )ι->wp<FakeSession>{
			auto session = ms<FakeSession>( open ? &*Ctx : nullptr );
			session->Run( Awaitable, Y );
			return session;
		}
		optional<net::io_context> Ctx{ std::in_place };
		T Awaitable;
		Outcome Y;
	};
	using Families = ::testing::Types<ByHand,AnyByHand>;
	TYPED_TEST_SUITE( SessionTaskTests, Families );

	TYPED_TEST( SessionTaskTests, HoldsItsSessionAndResumesOnTheStrand ){
		let session = this->Start();
		EXPECT_FALSE( session.expired() ) << "nothing but the coroutine holds it";
		this->Awaitable.Resume( 5 );
		EXPECT_FALSE( this->Y.Done ) << "resumed on the completing thread";
		this->Ctx->run();
		EXPECT_TRUE( this->Y.Done );
		EXPECT_TRUE( this->Y.OnStrand );
		EXPECT_EQ( this->Y.Value, 5 );
		EXPECT_TRUE( session.expired() );
	}

	TYPED_TEST( SessionTaskTests, RethrowsOnTheStrand ){
		let session = this->Start();
		this->Awaitable.ResumeExp( Exception{"failed", ELogLevel::Debug} );
		this->Ctx->run();
		EXPECT_EQ( this->Y.Error, "failed" );
		EXPECT_TRUE( this->Y.OnStrand );
	}

	TYPED_TEST( SessionTaskTests, StartedOnAClosedSocket ){
		let session = this->Start( false );
		this->Awaitable.Resume( 5 );
		EXPECT_EQ( this->Y.Value, 5 );
		EXPECT_TRUE( session.expired() );
	}

	TYPED_TEST( SessionTaskTests, GoesWithTheExecutor ){
		let session = this->Start();
		this->Awaitable.Resume( 5 );
		this->Ctx.reset();
		EXPECT_FALSE( this->Y.Done );
		EXPECT_TRUE( session.expired() );
	}
}