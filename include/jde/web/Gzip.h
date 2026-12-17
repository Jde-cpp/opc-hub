#pragma once

struct z_stream_s;//zlib's.
namespace Jde::Web{
	//A gzip stream inflated.  nullopt once the output passes `limit` (0: none) - checked as the buffer grows, so a body of a
	//few kilobytes that would expand to gigabytes stops at the cap instead of allocating them.  Malformed input throws.
	α Gunzip( sv compressed, uint limit=0, SRCE )ε->optional<string>;
	α IsGzip( sv contentEncoding )ι->bool;//any case, and the legacy x-gzip (RFC 9110 §8.4.1.3) - the one rule for requests and responses.

	//A gzip stream made a part at a time, for what is too large to hold.
	struct Deflater final : noncopyable{
		Deflater( SRCE )ε;
		~Deflater();
		α Add( sv bytes, bool last )ι->string;//what the stream gained:  empty while it has too little to write.  bytes under 4 GB.
	private:
		up<z_stream_s> _stream;//zlib's state points back at it.
	};
	//One inflated a part at a time:  Take until it is empty, then Feed the bytes that follow, until Ended.
	struct Inflater final : noncopyable{
		Inflater( SRCE )ε;
		~Inflater();
		α Feed( string&& bytes )ι->void;//only once Take has come back empty.  Under 4 GB.
		α Take( uint max )ι->optional<string>;//up to max bytes, however far what was fed would expand.  none:  it isn't a gzip stream, or is a damaged one.
		α Ended()Ι->bool{ return _ended; }//its last byte is taken, and its CRC matched.
		α Left()Ι->uint;//what was fed past its end:  another member, or garbage.
	private:
		string _fed;
		up<z_stream_s> _stream;
		bool _ended{};
	};
}