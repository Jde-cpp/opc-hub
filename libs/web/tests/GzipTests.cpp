#include <jde/web/Gzip.h>
#include <random>

#define let const auto
namespace Jde::Web{
	struct GzipTests : ::testing::Test{
	protected:
		//Text that deflates to about half:  the parts below are several on both sides.
		Ω Text( uint size )ι->string{
			std::mt19937_64 random{ 719 };
			string y;
			while( y.size()<size )
				y += std::to_string( random() );
			y.resize( size );
			return y;
		}
		Ω Deflate( sv text, uint step )ε->string{
			Deflater deflater;
			string y;
			for( uint i=0; i<text.size(); i+=step )
				y += deflater.Add( text.substr(i, step), false );
			return y+deflater.Add( {}, true );
		}
		//bytes fed step at a time and taken max at a time:  none for what can't be inflated whole.
		Ω Inflate( sv bytes, uint step, uint max )ε->optional<string>{
			Inflater inflater;
			string y;
			for( uint i=0; !inflater.Ended(); ){
				let part = inflater.Take( max );
				if( !part )
					return nullopt;
				EXPECT_LE( part->size(), max );
				y += *part;
				if( part->size() || inflater.Ended() )
					continue;
				if( i>=bytes.size() )
					return nullopt;
				inflater.Feed( string{bytes.substr(i, step)} );
				i += step;
			}
			return inflater.Left() ? nullopt : optional<string>{ move(y) };
		}
	};

	TEST_F( GzipTests, PartsMakeOneStream ){
		let text = Text( 300'000 );
		for( uint step : {uint{777}, uint{64<<10}, text.size()} ){
			let zipped = Deflate( text, step );
			EXPECT_LT( zipped.size(), text.size()*2/3 );
			EXPECT_EQ( *Gunzip(zipped), text ) << step;
			for( uint max : {uint{100}, uint{64<<10}, uint{1<<20}} )
				EXPECT_EQ( Inflate(zipped, step, max), text ) << step << " " << max;
		}
		EXPECT_EQ( *Gunzip(Deflate({}, 1)), "" );
		EXPECT_EQ( Inflate(Deflate({}, 1), 1, 1), "" );
		let bomb = Deflate( string(10'000'000, 'x'), 1<<20 );//a small part expands a thousandfold, and is still taken max at a time.
		EXPECT_EQ( Inflate(bomb, 1<<20, 64<<10)->size(), 10'000'000u );
	}

	TEST_F( GzipTests, ADamagedStreamIsntWhole ){
		let zipped = Deflate( Text(100'000), 1'000 );
		for( uint cut : {uint{1}, uint{8}, zipped.size()/2, zipped.size()} )
			EXPECT_FALSE( Inflate(sv{zipped}.substr(0, zipped.size()-cut), 4'096, 4'096) ) << cut;
		for( uint at : {uint{0}, zipped.size()/2, zipped.size()-6} ){//the magic, the data and the CRC.
			string flipped{ zipped };
			flipped[at] ^= 0x55;
			EXPECT_FALSE( Inflate(flipped, 4'096, 4'096) ) << at;
		}
		EXPECT_FALSE( Inflate(zipped+"x", 1<<20, 1<<20) ) << "in the same window as the end";
		EXPECT_FALSE( Inflate("plain text", 4'096, 4'096) );
	}
}