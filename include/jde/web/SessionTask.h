#pragma once
#include <boost/asio/strand.hpp>
#include <jde/fwk/co/AnyAwait.h>
#include "usings.h"

namespace Jde::Web{
	//A socket session's coroutine, server or client:  a member of the session returning one.  Its frame holds the session until it ends,
	//and each co_await, of either awaitable family with no Any(), resumes on the socket's strand, though the socket has closed since.
	//Started once it has, it resumes where what it awaits completes.  It starts at once, detached, as a VoidTask does.
	struct SessionTask final{
		struct promise_type;
	private:
		using StrandType = net::strand<net::io_context::executor_type>;

		//Resumes the frame, or, dropped with the executor, destroys it.
		struct Continuation final{
			explicit Continuation( coroutine_handle<> h )ι:_h{ h }{}
			Continuation( Continuation&& x )ι:_h{ std::exchange(x._h, nullptr) }{}
			~Continuation(){ if( _h ) _h.destroy(); }
			α operator()()ι->void{ std::exchange( _h, nullptr ).resume(); }
		private:
			coroutine_handle<> _h;
		};

		//The Any family's `Inner`, its result taken on the strand, if there is one.
		Τ struct OnStrand final{
			α await_ready()ι->bool{ return Inner.await_ready(); }
			α await_suspend( coroutine_handle<> h )ι->void{ Execute( Inner, Strand, h ); }
			α await_resume()ε->decltype(auto){ return Inner.await_resume(); }
			T Inner;
			optional<StrandType> Strand;
		private:
			struct Completion final{
				α await_ready()Ι->bool{ return false; }
				α await_suspend( coroutine_handle<> h )ι->decltype(auto){ return Inner.await_suspend( h ); }
				α await_resume()Ι->void{}
				std::remove_reference_t<T>& Inner;
			};
			Ω Execute( std::remove_reference_t<T>& inner, optional<StrandType> strand, coroutine_handle<> h )ι->VoidTask{
				co_await Completion{ inner };
				if( strand )
					net::dispatch( *strand, Continuation{h} );
				else
					h.resume();
			}
		};
	};

	struct SessionTask::promise_type final : VoidPromise<SessionTask>{
		template<class TSession, class... TArgs> promise_type( TSession& session, TArgs&... )ι:_session{ session.shared_from_this() }, _strand{ session.Strand() }{}
		Ŧ await_transform( T&& awaitable )ι{
			if constexpr( requires{ typename std::remove_reference_t<T>::Task; } )//the IAwait family's.
				return OnStrand<AnyAdapter<std::remove_reference_t<T>&>>{ Any(awaitable), _strand };
			else
				return OnStrand<std::remove_reference_t<T>&>{ awaitable, _strand };
		}
	private:
		sp<void> _session;
		optional<StrandType> _strand;//not the session's to keep:  one it outlived its executor with would crash it.
	};
}