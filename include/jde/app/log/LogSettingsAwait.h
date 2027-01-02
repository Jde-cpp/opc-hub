#pragma once
#include <jde/fwk/co/Await.h>
#include <jde/ql/types/TableQL.h>
#include <jde/ql/types/MutationQL.h>

namespace Jde::App{
	struct IApp;
	//The loggers an instance's levels address, by the column naming them in logSetting and instanceTagLevel:  text, binary,
	//appServer.  `tags` is null for a logger this process does not run - the AppServer and the hub have no appServer log.
	α ForEachLogTarget( const function<void(sv column, LogLevels* tags)>& f )ε->void;
	α SetLogTarget( sv column, LogLevels*(*find)()ι )ι->void;//RemoteLog::Init plugs in `appServer`, which the shared library cannot name.
	α ValidateTagLevels( const jobject& args )ε->void;//every sink's tags and levels in updateLogSetting's arguments.
	α ValidateTagKey( sv key )ε->void;//throws unless every part of key, '.'-separated, names a log tag.
	α ValidateLevel( sv tag, const jvalue& level )ε->void;//throws unless level is a level's name, or null, which removes tag's override.
	//The two wire shapes that carry tags as values, flattened to the tag->level map LogLevels::SetLevels and the config file use:
	α ToTagLevels( const jobject& levelTags )ι->jobject;//instanceTagLevel's answer - {"Debug":["sql",["socket","client","read"]]}
	α ToTagLevels( const jarray& tagLevels )ι->jobject;//updateInstanceTagLevel's argument - [{tags:["socket","client","read"],level:"Debug"}]
	α ToTagLevelArray( const jobject& tagLevels )ι->jarray;//and back the other way, for a caller holding the flat map.

	//logSetting{ text binary appServer tags }:  this process's live loggers, so there is nothing to wait for.
	α LogSettings( const QL::TableQL& ql )ι->jobject;
	α LogSettingsAwait( QL::TableQL&& ql, SRCE )ι->up<TAwait<jvalue>>;//the same, as the await IQL::LogSettingsQuery answers with.

	struct LogSettingsMAwait final : TAwait<jvalue>{
		using base = TAwait<jvalue>;
		LogSettingsMAwait( QL::MutationQL&& m, sp<App::IApp> appClient, UserPK executer, SRCE )ι:
			base{sl}, _mutation{move(m)}, _appClient{move(appClient)}, _executer{executer}{}
		α Suspend()ι->void override;
		Ω IsApplicable( const QL::MutationQL& m )ι->bool{ return m.CommandName.starts_with("updateLogSetting"); }
	private:
		α UpdateApp( QL::MutationQL&& m )ι->TAwait<jvalue>::Task;

		QL::MutationQL _mutation;
		sp<App::IApp> _appClient;
		UserPK _executer;
	};
}