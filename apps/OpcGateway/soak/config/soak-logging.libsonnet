//The soak overlays' log tag maps.  Each replaces its process's production map, so a run's levels don't follow it, and the text sink
//never rotates over 24h:  everything at Information, and open62541's categories at Warning in the processes that parse them
//(Opc::TagNames, registered by Logging::AddTags).  The AppServer registers none, and an unknown tag is a startup warning, so it takes `plain`.
{
	plain:: { default: "Information" },
	ua:: self.plain + {
		uaNet: "Warning",
		uaSecure: "Warning",
		uaSession: "Warning",
		uaServer: "Warning",
		uaClient: "Warning",
		uaUser: "Warning",
		uaSecurity: "Warning",
		uaEvent: "Warning",
		uaPubSub: "Warning",
		uaDiscovery: "Warning"
	}
}