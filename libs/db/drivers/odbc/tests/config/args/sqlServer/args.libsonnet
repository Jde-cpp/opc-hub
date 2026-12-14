//Jde.DB.Odbc.Tests.sqlServer:  PoolTests against the local SQL Server, on App.Server's DSN.  They read master's views and
//create nothing, so they run beside that suite;  each test appends an APP of its own, which keys its driver manager pool.
{
	sqlServer: "DSN=AppServerTestsDebug"
}