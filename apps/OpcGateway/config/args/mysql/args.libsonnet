// The MySQL dev args: `-include=args/mysql`, a MySQL on localhost.  args-common binds the ext vars and the build/source
// roots; the login is $(JDE_MYSQL_USER)/$(JDE_MYSQL_PWD), the gateway tables sit in schema `debug` or `rls` by build
// target (args.schema()) with the `opc_` prefix, and the access meta is mounted for its types only (`_access`, no
// twins).
local common = import '../../../../../libs/db/config/args-common.libsonnet';
common + {
	local args = self,
	sqlType: "mysql",
	dbServers: {
		scriptPaths: [args.repoSourceDir + "/apps/OpcGateway/config/sql/mysql"],
		localhost:{
			driver: args.repoBuildDir + "/libs/db/drivers/mysql/lib/libJde.DB.MySql.so",
			connectionString: null,
			username: "$(JDE_MYSQL_USER)",
			password: "$(JDE_MYSQL_PWD)",
			schema: args.schema(),
			maxSessions:: 32, //the awaited statements' sessions in use at once (#733), 0 for no limit:  past it a statement waits its turn up to sessionWait, then fails with a 503.
			sessionWait:: "PT1M",
			sessionIdle:: "PT5M", //an awaited statement's session idle this long is closed, and the next statement opens another.
			catalogs: {
				IotWebsocket: {
					schemas:{
						_access:{
							access:{
								meta: args.repoSourceDir + "/libs/access/config/access-meta.jsonnet"
							}
						},
						[args.schema()]:{
							gateway:{
								meta: args.repoSourceDir + "/apps/OpcGateway/config/opcGateway-meta.jsonnet",
								prefix: "opc_"  //test with null prefix, debug with prefix
							}
						}
					}
				}
			}
		}
	}
}