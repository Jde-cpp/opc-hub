#include <jde/app/log/LogFilter.h>
#include <boost/uuid/uuid_io.hpp>
#include <jde/fwk/exceptions/refuse.h>

#define let const auto

namespace Jde::App{
	constexpr ELogTags _tags{ ELogTags::App };
	//A level's name as the number a line carries, in a list too.
	Ω levelNumber( const jvalue& v, SL sl )ε->jvalue{
		if( let list = v.if_array(); list ){
			jarray y;
			for( let& item : *list )
				y.push_back( levelNumber(item, sl) );
			return y;
		}
		let name = v.if_string();
		if( !name )
			return v;
		let level = ToEnum<ELogLevel>( LogLevelStrings(), sv{*name} );
		REFUSE_IF( !level, "'{}' is not a log level.", sv{*name} );
		return underlying( *level );
	}
	//A tag's number or name, or a list's together.
	Ω tagBits( const jvalue& v, SL sl )ε->uint{
		uint y{};
		if( let list = v.if_array(); list ){
			for( let& item : *list )
				y |= tagBits( item, sl );
		}
		else if( let number = v.try_to_number<uint>(); number )
			y = *number;
		else{
			y = underlying( ToLogTags(v) );
			REFUSE_IF( !y, "'{}' is not a log tag.", serialize(v) );
		}
		return y;
	}

	LogFilter::LogFilter( const QL::Filter& filter, SL sl )ε:
		_filter{ filter }{
		auto convert = [&]( str column, auto&& number ){
			if( auto p = _filter.ColumnFilters.find(column); p!=_filter.ColumnFilters.end() ){
				for( auto& v : p->second )
					v = QL::FilterValue{ v.Operator, number(v.Value, sl) };
			}
		};
		convert( "level", levelNumber );
		convert( "tags", tagBits );
	}
	LogFilter::LogFilter( const QL::TableQL& q, SL sl )ε:
		LogFilter{ q.Filter(), sl }{
		for( let& sub : q.Tables ){
			for( let& [column, values] : sub.Filter().ColumnFilters ){
				auto& y = _filter.ColumnFilters[sub.JsonName+'.'+column];
				y.insert( y.end(), values.begin(), values.end() );
			}
		}
	}

	α LogFilter::MinLevel()Ι->optional<ELogLevel>{
		for( let level : {ELogLevel::Trace, ELogLevel::Debug, ELogLevel::Information, ELogLevel::Warning, ELogLevel::Error, ELogLevel::Critical} ){
			if( _filter.Test("level", (uint8)level) )
				return level;
		}
		return {};
	}
	α LogFilter::Tags()Ι->ELogTags{
		let p = _filter.ColumnFilters.find( "tags" );
		if( p==_filter.ColumnFilters.end() || p->second.empty() )
			return ELogTags::All;
		uint y{};
		for( let& v : p->second )
			y |= v.Value.to_number<uint>();
		return (ELogTags)y;
	}

	α LogFilter::Test( const LogLine& line )Ι->bool{
		if( _filter.Empty() )
			return true;
		if( !_filter.Test("level", (uint8)line.Level)
			|| !_filter.TestOr( "tags", underlying(line.Tags) )
			|| !_filter.Test( "time", line.Time )
			|| !_filter.Test( "line", line.Line )
			|| !_filter.Test( "appId", line.AppPK )//L3: filterable as well as readable - one app's lines out of the AppServer's merged history.
			|| !_filter.Test( "appInstanceId", line.InstancePK )
			|| !_filter.Test( "user.id", line.User.Value )
			|| !_filter.TestF<uuid>( "templateId", [&]{ return line.TemplateId(); } )
			|| !_filter.TestF<string>( "text", [&]{ return line.Text(); } )
			|| !_filter.TestF<string>( "message", [&]{ return line.Message(); } )
			|| !_filter.TestF<string>( "file.id", [&]{ return to_string(line.FileId()); } )
			|| !_filter.TestF<string>( "file.name", [&]{ return line.File(); } )
			|| !_filter.TestF<string>( "function.id", [&]{ return to_string(line.FunctionId()); } )
			|| !_filter.TestF<string>( "function.name", [&]{ return line.Function(); } ) )
			return false;
		if( !_filter.ColumnFilters.contains("args") )
			return true;
		//Any argument, not every one.  ANDing meant `args:"timeout"` rejected every entry that also had an unrelated
		//argument, and an entry with *no* arguments passed outright.  any_of fails an empty list; Test still ANDs the
		//operators on the column, so `args:{gt:"a", lt:"z"}` asks for one argument satisfying both.
		return std::ranges::any_of( line.Args(), [&]( str arg ){ return _filter.Test("args", arg); } );
	}
}