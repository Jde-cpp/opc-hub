#include <jde/app/AppQL.h>
#include <jde/ql/types/Introspection.h>
#include <jde/app/log/LogQLAwait.h>
#include <jde/app/IApp.h>
#include <jde/app/log/LogSettingsAwait.h>
#include <jde/access/AccessException.h>
#include <jde/access/Authorize.h>

#define let const auto
namespace Jde::App{
	AppQL::AppQL( vector<sp<DB::AppSchema>> schemas, sp<Access::Authorize> authorizer, string logSchema, HiddenLogInstancesΛ hiddenLogInstances )ι:
		QL::LocalQL{ move(schemas), authorizer }, _logSchema{ move(logSchema) }, _hiddenLogInstances{ move(hiddenLogInstances) }{
		//What the log and status routes answer, which no schema can say:  they are over no table (#429).
		constexpr auto query = QL::ERootType::Query;
		QL::Declare( query, "status", "Json", "This process:  { memory startTime uptimeSeconds timeZone }, and an app's own.  A signed-in caller" );
		QL::Declare( query, "logSetting", "Json", "The running log levels by sink, { text binary appServer tags }.  Read on logs" );
		QL::Declare( query, "logs", "Json", "The log's lines, { entries strings }.  A filter is a value, a list of them, or its operators:  { gt, lt }.  Read on logs", {
			{"time", "Json", "{ gt, lt } bounds the files read"}, {"level", "Json", "Its name or number"}, {"tags", "Json", "Any one of them, by name or number"}, {"text", "Json", "The line's template"}, {"message", "Json", "The line as written"},
			{"args", "Json", "Any one of the line's arguments"}, {"line", "Json"}, {"appId", "Json", "0 for the process's own lines"}, {"appInstanceId", "Json", "As appId"}, {"templateId", "Json"},
			{"limit", "UInt"}, {"offset", "UInt"}, {"skip", "UInt"}, {"orderBy", "Json"}
		} );
		QL::Declare( QL::ERootType::Mutation, "updateLogSetting", "Json", "Sets this process's log levels, and has the app server keep them unless `persist` is false.  Update on logs", {
			{"text", "Json", "The text sinks' levels by tag, { default:\"Information\", sql:\"Debug\" };  a null level clears a tag's"},
			{"binary", "Json", "The binary sink's, as text's"},
			{"appServer", "Json", "What is forwarded to the app server, as text's"},
			{"persist", "Boolean", "False changes the running levels alone"}
		} );
	}
	α AppQL::RequireAuthenticated( QL::Creds& executer, sv what, SL sl )ε->void{
		if( !executer.UserPK().Value )
			throw Exception{ sl, {ELogTags::App | ELogTags::Exception, 0, EHttpStatus::Unauthorized}, "[{}]An authenticated user is required.", what };
	}
	α AppQL::TestLogs( QL::Creds& executer, Access::ERights rights, sv what, SL sl )ε->void{
		if( _logSchema.empty() ){//no resource to enforce, so nothing could ever close it to anonymous callers, or to the guest every visitor is.
			RequireAuthenticated( executer, what, sl );
			if( executer.IsGuest() )//403, as an enforced resource answers it:  it has a live session, which a 401 says it hasn't.
				throw Exception{ sl, {ELogTags::App | ELogTags::Exception, 0, EHttpStatus::Forbidden}, "[{}]A guest is refused:  a signed-in user is required.", what };
		}
		else
			Authorizer().Test( _logSchema, "logs", rights, executer.UserPK(), sl );//an anonymous caller passes an unenforced resource, gets 401 from an enforced one.
	}
	α AppQL::LogQuery( QL::TableQL&& ql, QL::Creds executer, SL sl )ε->up<TAwait<jvalue>>{
		TestLogs( executer, Access::ERights::Read, "logs", sl ); //every process log line - query texts, user names, cert DNs, hostnames, session ids.
		return mu<LogQLAwait>( move(ql), _hiddenLogInstances ? _hiddenLogInstances(executer.UserPK()) : flat_set<ProgInstPK>{}, sl );
	}
	α AppQL::LogSettingsQuery( QL::TableQL&& ql, QL::Creds executer, SL sl )ε->up<TAwait<jvalue>>{
		TestLogs( executer, Access::ERights::Read, "logSettings", sl ); //the live tag/level configuration.
		return LogSettingsAwait( move(ql), sl );
	}
	α AppQL::LogSettingsMutation( QL::MutationQL& m, QL::Creds& creds, sp<IApp> app, SL sl )ι->up<TAwait<jvalue>>{
		if( !LogSettingsMAwait::IsApplicable(m) )
			return nullptr;
		//The AppServer's push arrives this way carrying the admin who ran updateInstanceTagLevel.  An anonymous caller rewrites the
		//live levels and, `persist` defaulting on, has the AppServer store them under the instance's own identity
		//(opcserver-review3 #9) - only while the logs resource is unenforced, when updateInstanceTagLevel is open to it anyway.
		try{
			TestLogs( creds, Access::ERights::Update, m.CommandName, sl );
		}
		catch( const Exception& e ){
			return mu<RefusedAwait>( e.what(), creds.UserPK(), e.HttpStatus(), sl );
		}
		catch( const runtime_error& e ){
			return mu<RefusedAwait>( e.what(), creds.UserPK(), EHttpStatus::Forbidden, sl );
		}
		return mu<LogSettingsMAwait>( move(m), move(app), creds.UserPK(), sl );
	}
	α RefusedAwait::await_resume()ε->jvalue{
		throw Access::AccessException{ Source(), _executer, ELogLevel::Debug, _status, "{}", _reason };
	}
	//The zone is any user's, a new calendar's default.  The memory, start and uptime are the instances' own:  Read on
	//<schema>/instances where enforced, as `connections`' are (AppServerQL.cpp instancesOwn), which only the app schema declares.
	//No field named is every field.
	α AppQL::StatusQuery( QL::TableQL&& q, QL::Creds executer, SL sl )ε->jobject{
		RequireAuthenticated( executer, "status", sl );
		let whole = q.Columns.empty() && q.Tables.empty();
		let zoneAlone = !whole && q.Tables.empty() && std::ranges::all_of( q.Columns, [](let& c){ return c.JsonName=="timeZone"; } );
		if( _logSchema.size() && !zoneAlone )
			Authorizer().Test( _logSchema, "instances", Access::ERights::Read, executer.UserPK(), sl );
		auto y = Status();
		return whole ? y : q.TrimColumns( y );
	}
	α AppQL::Status()ι->jobject{ return IApp::Status(); }
}