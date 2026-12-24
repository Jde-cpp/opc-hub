local common = import '../../../../../../libs/db/config/args-common.libsonnet';
common + {
	local args = self,
	sqlType: "sqlServer",
	dbServers: {
		localhost:{
			driver: args.repoBuildDir+"/bin/Jde.DB.Odbc.dll",
			connectionString: "DSN=AppServerTestsDebug",
			username: null,
			password: null,
			schema: null,
			catalogs: {
				test_app_server_debug: {
					schemas:{
						acc:{
							access:{
								meta: args.repoSourceDir+"/libs/access/config/access-meta.jsonnet",
								ql: args.repoSourceDir+"/libs/access/config/access-ql.jsonnet"
							}
						},
						app:{
							app:{
								meta: args.repoSourceDir+"/apps/AppServer/config/app-meta.jsonnet",
							}
						}
					}
				}
			}
		}
	}
}