#include "OdbcQueryAwait.h"
#include <thread>
#include <absl/container/flat_hash_map.h>
#include <jde/fwk/process/execution.h>
#include <jde/fwk/process/thread.h>

#define let const auto
namespace Jde::DB::Odbc{
#ifdef _WIN32
	//Registered for shutdown, the driver stays loaded:  freed with its last data source, it left the executor a pointer into the
	//unloaded image.
	Ω pin( const void* address )ι->void{
		HMODULE module;
		if( !::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, static_cast<LPCWSTR>(address), &module) )
			WARNT( ELogTags::Sql, "The odbc driver could not be pinned, so unloading it may crash the shutdown:  {}.", ::GetLastError() );
	}
#endif
	//A thread per statement:  on a pool, a BlockAwait over a query could hold the thread its own statement waits for.  Each is
	//joined once it has finished, as a later one starts, and at shutdown, where one still running is waited for.
	struct Statements final : IShutdown{
		α Start( absl::AnyInvocable<void()> f )ε->void{//throws only when the thread did not start.
			vector<std::jthread> finished;
			bool registering{};
			{
				lg _{ _mutex };
				for( let id : _finished ){
					if( auto node = _threads.extract(id); node )
						finished.push_back( move(node.mapped()) );
				}
				_finished.clear();
				let id = ++_id;
				auto& thread = _threads[id];
				try{
					thread = std::jthread{ [this, id, f=std::move(f)]() mutable {
						f();
						lg _{ _mutex };
						_finished.push_back( id );
					} };
				}
				catch( ... ){
					_threads.erase( id );
					throw;
				}
				registering = !std::exchange( _registered, true );//once:  a statement Shutdown resumes may start another, and adding to the list Shutdown is called from could block.
			}
			if( registering ){
#ifdef _WIN32
				pin( this );
#endif
				Execution::AddShutdown( this );
			}
		}
		α Shutdown( bool /*terminate*/, SL )ι->void override{//each still running has a coroutine to resume, which may start another.  The shutdown watchdog bounds the wait.
			for( ;; ){
				absl::flat_hash_map<uint,std::jthread> threads;
				{
					lg _{ _mutex };
					threads.swap( _threads );
					_finished.clear();
				}
				if( threads.empty() )
					break;
			}//joined at each pass's end, outside the lock, which a statement takes as it finishes.
		}
	private:
		mutex _mutex;//declared first, so it outlives the threads _threads' destructor joins.
		vector<uint> _finished;
		uint _id{};
		bool _registered{};
		absl::flat_hash_map<uint,std::jthread> _threads;
	};
	Statements _statements;

	α OdbcQueryAwait::Suspend()ι->void{
		try{
			_statements.Start( [this]{
				try{
					Thread::SetName( "Odbc" );
					Result result;
					function<void( Row&& )> f = [&result]( Row&& r )ι{
						result.Rows.push_back( move(r) );
					};
					result.RowsAffected = _ds->Select( move(_sql), f, _outParams, _sl );
					Resume( move(result) );
				}
				catch( runtime_error& e ){
					ResumeExp( move(e) );
				}
			} );
		}
		catch( const std::exception& e ){//no thread to be had:  the statement fails, not the process.
			ResumeExp( Exception{_sl, ExceptionArgs{ELogLevel::Error, ELogTags::Sql}, "No thread for the statement:  {}", e.what()} );
		}
	}
}