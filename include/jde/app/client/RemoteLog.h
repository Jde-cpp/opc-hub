#pragma once
#include <jde/app/log/BufferedLogger.h>

namespace Jde::App::Client{
	struct IAppClient;
	struct RemoteLog final : BufferedLogger{
		static constexpr uint MaxBatchBytes{ 500'000 };//half what an AppServer reads in one message by default, /http/socketMessageMax:  it ends the session of a client that sends more.
		RemoteLog( const jobject& settings, sp<IAppClient> client )ι;
		~RemoteLog();
		Ω Init( sp<IAppClient> client )ι->void;
		α Shutdown( bool terminate=false, SRCE )ι->void override;
		α Write( const Logging::Record& r )ι->void override;
	private:
		ABSL_EXCLUSIVE_LOCKS_REQUIRED(_mutex) α Drop()ι->uint override;
		ABSL_UNLOCK_FUNCTION(_mutex) α Flush()ι->void override;//written on the caller's thread:  a round's, or Shutdown's, which the executor may not outlast.
		ABSL_EXCLUSIVE_LOCKS_REQUIRED(_mutex) α Size()Ι->uint override{ return _entries.size(); }
		sp<IAppClient> _client ABSL_GUARDED_BY(_mutex);
		const uint32 _maxBatch;//entries.
		//Entries go in whenever the process logs and only come out when the app server is reachable
		vector<Logging::Entry> _entries ABSL_GUARDED_BY(_mutex);
	};
}