local common = import '../../../../../../libs/db/config/args-common.libsonnet';
common + {
	local args = self,
	sqlType: "sqlServer",
	dbServers: {
		localhost:{
			driver: args.repoBuildDir+"/bin/Jde.DB.Odbc.dll",
			connectionString: "DSN=OpcServerTestsDebug",
			username: null,
			password: null,
			schema: null,
			catalogs: {
				test_opc_server_debug: {
					schemas:{
						acc:{
							access:{
								meta: args.repoSourceDir+"/libs/access/config/access-meta.jsonnet"
							}
						},
						app:{
							app:{
								meta: args.repoSourceDir+"/apps/AppServer/config/app-meta.jsonnet",
							}
						},
						opc:{
							opc:{
								meta: args.repoSourceDir+"/apps/OpcServer/config/opcServer-meta.jsonnet",
							},
						}
					}
				}
			}
		}
	}
}