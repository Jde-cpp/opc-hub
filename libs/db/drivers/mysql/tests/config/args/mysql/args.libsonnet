//Jde.DB.MySql.Tests.mysql:  PoolTests (#733) against the local MySQL, as $(JDE_MYSQL_USER).  They watch and kill their own
//sessions, which a login may without a privilege, and write no row.  AtSchemaSharesTheSessions' second schema is
//test_app_server, the App.Server suite's, which it creates when that suite has not.
{
	mysql: {
		host:: "localhost",
		port:: 3306,
		ssl:: "enable",
		username: "$(JDE_MYSQL_USER)",
		password: "$(JDE_MYSQL_PWD)",
		schema: "information_schema"
	}
}