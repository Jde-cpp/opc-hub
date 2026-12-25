#pragma once
#ifndef ANY_AWAIT_H
#define ANY_AWAIT_H
#include <atomic>
#include "Task.h"
#include "Await.h"

namespace Jde{
	//Secondary awaitable machinery. The VoidAwait/IAwait family (Await.h) fixes await_suspend to its own task's
	//handle and uses the awaiting coroutine's promise as the value mailbox, so a coroutine can only co_await
	//awaitables whose ::Task is its own return type - mixing types forces the one-coroutine-per-awaitable
	//hand-off chain. These awaitables carry their own result/exception and hold a type-erased continuation, so
	//any coroutine can co_await them regardless of its return type; Any() wraps an existing awaitable for the
	//same purpose, and All() (AllAwait.h) awaits several at once. Prefer these for new cross-type awaits instead of adding another chain.
	//What the void and typed awaitables share: the erased continuation, the error slot, the source location, and every
	//method that does not touch a result.  Non-template, so one definition serves AnyAwait<T> for every T.
	struct AnyAwaitBase{
		AnyAwaitBase( SRCE )ι:_sl{sl}{}
		AnyAwaitBase( AnyAwaitBase&& )ι=default;//before it suspends only - All() owns its rvalue slots so;  suspended, its continuation holds it and it never moves.  No copy:  the error slot is unique.
		virtual ~AnyAwaitBase()=default;
		β await_ready()ι->bool{ return false; }
		α await_suspend( coroutine_handle<> h )ι->void{ _h=h; Suspend(); }	//any promise's handle converts.
		//Resume/ResumeExp may run the awaiting coroutine to completion inline, destroying this awaitable - they must be the caller's last use of `this`.
		α ResumeExp( Exception&& e )ι->void{ _error=e.Move(); ResumeHandle(); }	//virtual Move keeps the subclass - await_resume rethrows the dynamic type.
		α ResumeExp( up<Exception>&& e )ι->void{ _error=move(e); ResumeHandle(); }	//already on the heap, as Exception::From leaves it:  stored as it is.
		α ResumeExp( runtime_error&& e )ι->void{
			if( auto p = dynamic_cast<Exception*>(&e); p )
				ResumeExp( move(*p) );
			else{
				_error = mu<Exception>( move(e) );
				ResumeHandle();
			}
		}
		α Source()Ι->SL{ return _sl; }
	protected:
		β Suspend()ι->void=0;
		α ResumeHandle()ι->void{ ASSERT(_h); auto h=_h; _h=nullptr; h.resume(); }
		α CheckException()ε->void{
			if( _error ){
				auto e = move(_error);
				e->Throw();
			}
		}
		coroutine_handle<> _h{};
		up<Exception> _error;
		SL _sl;
	};

	struct AnyVoidAwait : AnyAwaitBase{
		using AnyAwaitBase::AnyAwaitBase;
		α await_resume()ε->void{ CheckException(); }
		α Resume()ι->void{ ResumeHandle(); }
	};

	//An already-completed void awaitable: co_await returns immediately - throwing `error` if one was given - without suspending.
	//For synchronous implementations of an interface whose contract is an awaitable (e.g. a local check beside a remote one).
	struct AnyCompletedAwait final : AnyVoidAwait{
		AnyCompletedAwait( up<Exception> error={}, SRCE )ι:AnyVoidAwait{sl}{ _error=move(error); }
		α await_ready()ι->bool override{ return true; }
	protected:
		α Suspend()ι->void override{}//unreachable: await_ready is true.
	};

	template<class TResult>
	struct AnyAwait : AnyAwaitBase{
		using AnyAwaitBase::AnyAwaitBase;
		α await_resume()ε->TResult{
			CheckException();
			if( !_result )
				throw Exception{ _sl, {ELogLevel::Critical}, "Resumed without a value." };
			return move( *_result );
		}
		α Resume( TResult&& r )ι->void{ _result=move(r); ResumeHandle(); }
	protected:
		optional<TResult> _result;
	};

	template<class R> using AnyAwaitFor = std::conditional_t<std::is_void_v<R>, AnyVoidAwait, AnyAwait<R>>;

	Τ struct AnyAdapter;
	Τ Ξ AnyAdapterExecute( AnyAdapter<T>& a )ι->typename std::remove_reference_t<T>::Task;

	//Bridges a VoidAwait/IAwait-family awaitable to a foreign coroutine: Suspend launches a glue coroutine of
	//the inner's own task type (BlockAwaitExecute reshaped - the thread block replaced by resuming the erased
	//continuation). T is the inner's value type when Any() is given an rvalue, a reference type when given an
	//lvalue - the lvalue must outlive the co_await, which it does when it lives in the awaiting frame.
	Τ struct AnyAdapter final : AnyAwaitFor<AwaitResult<T>>{
		using TInner = std::remove_reference_t<T>;
		using R = AwaitResult<T>;
		using base = AnyAwaitFor<R>;
		AnyAdapter( T&& inner, SRCE )ι: base{sl}, _inner{ FWD(inner) }{}
		//An inner that is ready - one that completes in its await_ready, as a sqlite statement does - is taken here, so the
		//awaiter carries on without suspending, where the glue would resume it from inside its await_suspend, a stack level
		//for each.  An inner's await_ready may start its work, so it is asked once:  the glue awaits it past this answer.
		α await_ready()ι->bool override;
		α Inner()ι->TInner&{ return _inner; }
	protected:
		α Suspend()ι->void override{ AnyAdapterExecute( *this ); }	//discards the eager, self-destroying glue task - the BlockAwaitExecute pattern.
	private:
		T _inner;
	};

	Ŧ Any( T&& inner, SRCE )ι->AnyAdapter<T>{ return AnyAdapter<T>{ FWD(inner), sl }; }

	Τ α AnyAdapter<T>::await_ready()ι->bool{
		if( !_inner.await_ready() )
			return false;
		try{
			if constexpr( std::is_void_v<R> )
				_inner.await_resume();
			else
				base::_result = _inner.await_resume();
		}
		catch( Exception& e ){
			base::_error = e.Move();
		}
		catch( std::runtime_error& e ){
			base::_error = mu<Exception>( move(e) );
		}
		catch( ... ){
			base::_error = Exception{ "Unknown exception from wrapped awaitable.", {ELogLevel::Critical} }.Move();
		}
		return true;
	}

	//The inner, awaited past the await_ready AnyAdapter has already asked.
	Τ struct NotReady final{
		T& Inner;
		α await_ready()Ι->bool{ return false; }
		α await_suspend( auto h )ε->decltype(auto){ return Inner.await_suspend( h ); }
		α await_resume()ε->decltype(auto){ return Inner.await_resume(); }
	};

	Τ Ξ AnyAdapterExecute( AnyAdapter<T>& a )ι->typename std::remove_reference_t<T>::Task{
		using R = typename AnyAdapter<T>::R;
		using TInner = typename AnyAdapter<T>::TInner;
		//Resume/ResumeExp is the last use of `a` on every path, and nothing may escape: an exception reaching
		//the glue promise would be swallowed there and strand the awaiting coroutine forever.
		try{
			if constexpr( std::is_void_v<R> ){
				co_await NotReady<TInner>{ a.Inner() };
				a.Resume();
			}
			else
				a.Resume( co_await NotReady<TInner>{ a.Inner() } );
		}
		catch( Exception& e ){
			a.ResumeExp( move(e) );
		}
		catch( std::runtime_error& e ){
			a.ResumeExp( move(e) );
		}
		catch( ... ){
			a.ResumeExp( Exception{"Unknown exception from wrapped awaitable.", {ELogLevel::Critical}} );
		}
	}

	//co_await Unnested( a ) is co_await a, for a loop as long as a caller makes it.  An awaitable that completes inside its
	//await_suspend resumes its awaiter from there, so each turn's frames stay on the stack under the next's.  Here that completion
	//only leaves its result, and await_suspend, those frames gone, answers that nothing suspended.  One on another thread that beats
	//the answer is taken so too, the awaiter staying on its own thread:  not for an awaitable awaited to change threads.
	//`inner` is the Any family's, Any() for the rest, and referenced:  a temporary in the co_await expression outlives it.
	Τ struct UnnestedAwait final : AnyAwaitFor<AwaitResult<T>>{
		using R = AwaitResult<T>;
		using base = AnyAwaitFor<R>;
		UnnestedAwait( T& inner )ι: base{ inner.Source() }, _inner{ inner }{}
		α await_suspend( coroutine_handle<> h )ι->bool{
			base::_h = h;
			Suspend();
			return !_met.exchange( true, std::memory_order_acq_rel );//suspended, `this` may be gone once this is set.
		}
	protected:
		α Suspend()ι->void override{ Execute(); }
	private:
		α Execute()ι->VoidTask{
			try{
				if constexpr( std::is_void_v<R> )
					co_await _inner;
				else
					base::_result = co_await _inner;
			}
			catch( ... ){
				base::_error = Exception::FromPtr( std::current_exception(), base::_sl );
			}
			if( _met.exchange(true, std::memory_order_acq_rel) )
				base::ResumeHandle();
		}
		T& _inner;
		std::atomic<bool> _met{};//set by the completion and by await_suspend's end:  whichever is second carries the awaiter on.
	};
	Ŧ Unnested( T&& inner )ι->UnnestedAwait<std::remove_reference_t<T>>{ return UnnestedAwait<std::remove_reference_t<T>>{ inner }; }

	//A coroutine any coroutine can co_await, which runs only once awaited:  co_await starts its body (symmetric transfer) and the
	//body's end resumes the awaiter, rethrowing what escaped it as AnyVoidAwait does.  For work picked now and awaited later - a
	//VoidTask starts at once, detached, and can answer only through a reference to its awaiter.  Its body co_awaits this family
	//alone (Any() for the rest).  Move-only:  it owns the frame, destroyed with it, awaited or not.
	struct AnyVoidTask final{
		struct promise_type;
		struct FinalAwait final{
			α await_ready()noexcept->bool{ return false; }
			α await_suspend( coroutine_handle<promise_type> h )noexcept->coroutine_handle<>;
			α await_resume()noexcept->void{}
		};
		struct promise_type final{
			α get_return_object()ι->AnyVoidTask{ return AnyVoidTask{ coroutine_handle<promise_type>::from_promise(*this) }; }
			α initial_suspend()ι->std::suspend_always{ return {}; }
			α final_suspend()noexcept->FinalAwait{ return {}; }
			α return_void()ι->void{}
			α unhandled_exception()ι->void;
			coroutine_handle<> Awaiter;
			up<Exception> Error;
		};
		AnyVoidTask( AnyVoidTask&& x )ι:_h{ std::exchange(x._h, {}) }{}
		α operator=( AnyVoidTask&& x )ι->AnyVoidTask&{ if( this!=&x ){ destroy(); _h = std::exchange( x._h, {} ); } return *this; }
		~AnyVoidTask(){ destroy(); }
		α await_ready()Ι->bool{ return false; }
		α await_suspend( coroutine_handle<> awaiter )ι->coroutine_handle<>{ ASSERT( _h && !_h.done() ); _h.promise().Awaiter = awaiter; return _h; }
		α await_resume()ε->void{
			if( auto e = move(_h.promise().Error); e )
				e->Throw();
		}
	private:
		explicit AnyVoidTask( coroutine_handle<promise_type> h )ι:_h{ h }{}
		α destroy()ι->void{ if( _h ) _h.destroy(); }
		coroutine_handle<promise_type> _h;
	};
	Ξ AnyVoidTask::FinalAwait::await_suspend( coroutine_handle<promise_type> h )noexcept->coroutine_handle<>{ return h.promise().Awaiter; }
	Ξ AnyVoidTask::promise_type::unhandled_exception()ι->void{
		try{
			throw;
		}
		catch( Exception& e ){
			Error = e.Move();
		}
		catch( std::runtime_error& e ){
			Error = mu<Exception>( move(e) );
		}
		catch( ... ){
			Error = Exception{ "Unknown exception from an AnyVoidTask.", {ELogLevel::Critical} }.Move();
		}
	}
}
#endif