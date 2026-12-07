import { inject } from '@angular/core';
import { CanActivateFn, Router, Routes } from '@angular/router';
import type { EnvironmentService } from './services/environment-service';

import{ CalendarResolver, DetailResolver, IGRAPHQL, QLListResolver, QLListRouteService, HomeRouteService, isSection, AppResolver, loadApps, loadAppServerDetail, loadCalendarDetail, loadCards, loadLoginPage, loadQLList } from 'jde-framework';
import { HelpRouteService, helpTopicResolver, IENVIRONMENT, IROUTE_SERVICE, loadComponentSidenav, loadHelpPage, loadNoAccess, loadNotFound } from 'jde-spa';
import { AccessService, AuthGuard, Group, groupTableSettings, loadGroupDetail, loadResourceDetail, loadRoleDetail, loadUserDetail, ResourceResolver, resourceTableSettings, Role, roleTableSettings, User, userTableSettings } from 'jde-access';
import{ ClientResolver, GatewayRouteService, gatewayTableSettings, GatewayCnnctnRouteService, HistAdminResolver, loadClientDetail, loadFlowDetail, loadGatewayDetail, loadGatewayWatch, loadHistGroupDetail, loadHistTemplateDetail, loadNodeDetail, loadOeeDashboard, loadOeeFloorPage, loadOeeLineDetail, loadOeeMachineDetail, loadOeeMachinePage, loadOeeReasonDetail, loadOpcServerDetail, NodeResolver, OeeFloorResolver, GatewayResolver, WatchResolver } from 'jde-opc';

const accessProvider = { provide: IGRAPHQL, useExisting: AccessService };//route-scoped token, but aliases the single providedIn:'root' instance instead of constructing a per-route one
const qlListProvider = { provide: IROUTE_SERVICE, useClass: QLListRouteService };
const helpProvider = { provide: IROUTE_SERVICE, useClass: HelpRouteService };
//The shift calendars (#396), under the application server's page and under a hub's, which is its gateway's:  the list is a tab of
//the page, so the bare list url - Back and Cancel from a detail land on it - redirects there, as the historian's lists do.  The
//page and its resolver talk to AppService themselves, so the routes provide no IGRAPHQL.
const calendarRoutes:Routes = [
	{ path: 'calendars', pathMatch: 'full', redirectTo: '' },
	{
		path: 'calendars/:slug',
		loadComponent: loadCalendarDetail,
		providers: [ CalendarResolver ],
		canActivate: [AuthGuard],
		data: { summary: "Shift calendar", view: ['app/calendars'] },
		resolve: { pageData: CalendarResolver },
		runGuardsAndResolvers: "paramsChange"
	}
];

//config.json's `home` and `login` (docs/demo/spec.md *The public origin*, EnvironmentService):  the empty path goes to `home`
//in place of the cards, and a site that offers no sign-in has no login page - a visitor's url would load Google's scripts.
const home:CanActivateFn = ()=>{
	const url = inject( IENVIRONMENT ).get<string>( 'home' );
	return url ? inject( Router ).parseUrl( url ) : true;
};
const login:CanActivateFn = ()=>inject( IENVIRONMENT ).get<boolean>( 'login' )!==false || inject( Router ).parseUrl( '/' );

//config.json's `closed`:  the sections this origin does not offer, each by the path of its tile - the demo's visitor holds no
//right in Access, and Applications lists what only who reads the instances may see.  A closed section's routes are gone, so its
//url is Page not found and neither the home's tiles, the navbar, the search nor a page's way up names it (app.config.ts resets
//the router's config).  A page under it at a path of its own stays, a gateway's under `apps`.
export function offered( all:Routes, closed:readonly string[]|undefined ):Routes{
	const sections = new Set( all.filter( isSection ).map( r=>r.path! ) );
	for( const path of closed?.filter( path=>!sections.has(path) ) ?? [] )
		console.warn( `config.json's 'closed' names no section, '${path}' - ignored.` );
	const shut = closed?.filter( path=>sections.has(path) ) ?? [];
	return shut.length ? all.filter( r=>r.path===undefined || !shut.includes(r.path) ) : all;
}
//app.config.ts's initializer:  config.json read, then the router, built from every route, given the open ones - before the navbar
//and the home read them.
export async function applyConfig( environment:EnvironmentService, router:Router ):Promise<void>{
	await environment.load();
	const open = offered( routes, environment.get<string[]|undefined>('closed') );
	if( open!==routes )
		router.resetConfig( open );
}

//Pages load through each library's <lib>-pages.ts loaders, never `import('jde-…')`:  this file imports every barrel statically,
//so a dynamic import of one splits nothing off.  What else keeps a page in main:  web/CLAUDE.md, "Routed pages are loaders".

//data.view (#232, AuthGuard):  the resources a visitor takes Read on to open the page, each `schema/slug` - the table the
//page is there to show, and whatever else its resolver leaves the page without.  viewAny:  where one of several does.  A
//page that gathers tables in tiles or tabs names none, and says each one's refusal in place:  the home, a gateway's page.

export const routes: Routes = [
	{ path: '', title: "Home", loadComponent: loadCards,
		data: {summary: "Welcome to OPC Hub", hero: {lead: "Welcome to", name: "OPC Hub", tagline: "Browse OPC UA servers, manage who can reach them, and monitor the services behind them.", tilesHeading: "Where do you want to begin?"} },
		canActivate: [home, AuthGuard],
		providers: [  {provide: IROUTE_SERVICE, useClass: HomeRouteService} ]},
	{ path: 'login', title: "Login", loadComponent: loadLoginPage, canActivate: [login], data: {name: "Login", summary: "Login to Site"} },
	{ path: 'gateways', title: "Gateways", canActivate: [AuthGuard], loadComponent: loadCards,
		providers: [{provide: IROUTE_SERVICE, useClass: GatewayRouteService}],
		data: {summary: "Available Gateways", icon: "hub"}
	},
	{ path: 'gateways/:gateway', title: ":gateway", canActivate: [AuthGuard], loadComponent: loadCards,
		providers: [{provide: IROUTE_SERVICE, useClass: GatewayCnnctnRouteService}],
		data: {summary: "Available Connections", view: ['gateway/serverConnections']}
	},
	{
		path: 'gateways/:gateway/:connection', loadComponent: loadComponentSidenav, canActivate: [AuthGuard],
		children :[
			{
				path: '**',
				loadComponent: loadNodeDetail,
				providers: [ NodeResolver ],
				canActivate: [AuthGuard],
				data: { summary: "Opc Gateway Detail", collectionName: "serverConnections", view: ['gateway/serverConnections'] },
				resolve: { pageData: NodeResolver },
				runGuardsAndResolvers: "pathParamsOrQueryParamsChange"
			}
		]
	},
	{ path: 'access', title: "Access", loadComponent: loadCards, providers: [qlListProvider], canActivate: [AuthGuard], data: {
		summary: "Configure User Access", icon: "admin_panel_settings", viewAny: ['access/users', 'access/groups', 'access/roles', 'access/resources']
	} },
	{ path: 'access', loadComponent: loadComponentSidenav, canActivate: [AuthGuard], providers: [qlListProvider],
			children :[
				{ path: 'users/:slug',
					loadComponent: loadUserDetail,
					providers: [ DetailResolver<User>, accessProvider ],
					resolve: { pageData: DetailResolver<User> },
					canActivate: [AuthGuard],
					data: { view: ['access/users', 'access/acl'] },//acl:  the resolver's sub-queries, refused, leave the page
					runGuardsAndResolvers: "paramsChange"
				},
				{ path: 'groups/:slug',
					loadComponent: loadGroupDetail,
					providers: [ DetailResolver<Group>, accessProvider ],
					resolve: { pageData: DetailResolver<Group> },
					canActivate: [AuthGuard],
					data: { view: ['access/groups', 'access/acl'] },
					runGuardsAndResolvers: "paramsChange",
				},
				{ path: 'roles/:slug',
					loadComponent: loadRoleDetail,
					providers: [ DetailResolver<Role>, accessProvider ],
					data: { summary: "Role Detail", view: ['access/roles', 'access/acl'] },
					resolve: { pageData: DetailResolver<Role> },
					canActivate: [AuthGuard],
					runGuardsAndResolvers: "paramsChange"
				},
				{ path: 'resources/:schema/:slug',//a slug repeats across schemas (`logs`) - ResourceResolver
					loadComponent: loadResourceDetail,
					providers: [ ResourceResolver, accessProvider ],
					data: { summary: "Resource Detail", view: ['access/resources'] },
					resolve: { pageData: ResourceResolver },
					canActivate: [AuthGuard],
					runGuardsAndResolvers: "paramsChange"
				},
				{ path: ':collectionDisplay',
					loadComponent: loadQLList,
					runGuardsAndResolvers: "paramsChange",
					providers: [ QLListResolver, accessProvider ],
					resolve: { data: QLListResolver },
					canActivate: [AuthGuard],
					data: { view: ['access/:collectionDisplay'], collections: [
						//summary:  the line under each card on /access (and its search result) - what the list is for
						{ path:"users", data:{tableSettings: userTableSettings, icon: "person", summary: "People and service identities"} },
						{ path:"groups", data:{tableSettings: groupTableSettings, icon: "group", summary: "Users gathered to grant roles once"} },
						{ path: "roles", data:{tableSettings: roleTableSettings, icon: "badge", summary: "Sets of rights"} },
						{ path:"resources", data:{tableSettings: resourceTableSettings, icon: "lock", summary: "What access rules apply to"} }
					]}
				},
			]
	},
	{
		path: 'apps',
		title: "Applications",
		canActivate: [AuthGuard],
		loadComponent: loadApps,
		providers: [ AppResolver, accessProvider ],
		resolve: { connections: AppResolver },
		data: { summary: "Running Services", icon: "apps", view: ['app/instances'] },
	},
	{
		path: 'apps/gateways/:instance', loadComponent: loadComponentSidenav, canActivate: [AuthGuard],
		children :[
			{
				path: '',
				loadComponent: loadGatewayDetail,
				providers:[ GatewayResolver ],
				resolve: {data: GatewayResolver},
				canActivate: [AuthGuard],
				data: { tableSettings: gatewayTableSettings }
			},
			//The historian's templates and groups (#337) and the flows (#455):  their lists are tabs of the gateway's page, so the bare
			//list urls - Back and Cancel from a detail land on them - redirect to it, ahead of ':connection', which would take the segment
			//for a connection.  A segment added ahead of ':connection' joins ServerCnnctn.reservedSlugs and ServerCnnctn::SlugError, which
			//refuse it as a slug.
			{ path: 'templates', pathMatch: 'full', redirectTo: '' },
			{ path: 'groups', pathMatch: 'full', redirectTo: '' },
			{ path: 'flows', pathMatch: 'full', redirectTo: '' },
			{
				path: 'templates/:slug',
				loadComponent: loadHistTemplateDetail,
				providers: [ HistAdminResolver ],
				canActivate: [AuthGuard],
				data: { summary: "History template", kind: "templates", view: ['gateway/histTemplates'] },
				resolve: { pageData: HistAdminResolver },
				runGuardsAndResolvers: "paramsChange"
			},
			{
				path: 'groups/:slug',
				loadComponent: loadHistGroupDetail,
				providers: [ HistAdminResolver ],
				canActivate: [AuthGuard],
				data: { summary: "History group", kind: "groups", view: ['gateway/histGroups'] },
				resolve: { pageData: HistAdminResolver },
				runGuardsAndResolvers: "paramsChange"
			},
			//OEE's machines and reasons (#404), tabs of the page as the historian's lists are, with the same resolver by their kind.
			{ path: 'machines', pathMatch: 'full', redirectTo: '' },
			{ path: 'reasons', pathMatch: 'full', redirectTo: '' },
			{
				path: 'machines/:slug',
				loadComponent: loadOeeMachineDetail,
				providers: [ HistAdminResolver ],
				canActivate: [AuthGuard],
				data: { summary: "OEE machine", kind: "machines", view: ['gateway/oeeMachines'] },
				resolve: { pageData: HistAdminResolver },
				runGuardsAndResolvers: "paramsChange"
			},
			{//a machine's figures, Gantt chart, losses, trend and stops (#405):  the machine's row by the same resolver, under its own page
				path: 'machines/:slug/oee',
				loadComponent: loadOeeMachinePage,
				providers: [ HistAdminResolver ],
				canActivate: [AuthGuard],
				data: { summary: "OEE", kind: "machines", suffix: "oee", view: ['gateway/oeeMachines'] },
				resolve: { pageData: HistAdminResolver },
				runGuardsAndResolvers: "paramsChange"
			},
			//OEE's lines (#409):  a line's page, and under it its OEE page, which is the machine's over the line's machines
			{ path: 'lines', pathMatch: 'full', redirectTo: '' },
			{
				path: 'lines/:slug',
				loadComponent: loadOeeLineDetail,
				providers: [ HistAdminResolver ],
				canActivate: [AuthGuard],
				data: { summary: "OEE line", kind: "lines", view: ['gateway/oeeLines'] },
				resolve: { pageData: HistAdminResolver },
				runGuardsAndResolvers: "paramsChange"
			},
			{
				path: 'lines/:slug/oee',
				loadComponent: loadOeeMachinePage,
				providers: [ HistAdminResolver ],
				canActivate: [AuthGuard],
				data: { summary: "OEE", kind: "lines", suffix: "oee", view: ['gateway/oeeLines'] },
				resolve: { pageData: HistAdminResolver },
				runGuardsAndResolvers: "paramsChange"
			},
			{//the line's floor (#481):  its machines drawn where they stand, each outlined by its state, live;  a line with no floor lands on its OEE page
				path: 'lines/:slug/floor',
				loadComponent: loadOeeFloorPage,
				providers: [ OeeFloorResolver ],
				canActivate: [AuthGuard],
				data: { summary: "Floor", view: ['gateway/oeeLines', 'gateway/oeeFloors', 'gateway/oeeMachines'] },
				resolve: { pageData: OeeFloorResolver },
				runGuardsAndResolvers: "paramsChange"
			},
			{
				path: 'reasons/:slug',
				loadComponent: loadOeeReasonDetail,
				providers: [ HistAdminResolver ],
				canActivate: [AuthGuard],
				data: { summary: "OEE stop reason", kind: "reasons", view: ['gateway/oeeReasons'] },
				resolve: { pageData: HistAdminResolver },
				runGuardsAndResolvers: "paramsChange"
			},
			//A flow's page (#455), under the Flows tab's list.
			{
				path: 'flows/:slug',
				loadComponent: loadFlowDetail,
				providers: [ HistAdminResolver ],
				canActivate: [AuthGuard],
				data: { summary: "Flow", kind: "flows", view: ['gateway/flows'] },
				resolve: { pageData: HistAdminResolver },
				runGuardsAndResolvers: "paramsChange"
			},
			{//OEE's dashboard (#406):  a live tile per machine and the Gantt chart of the current shift, a page under the gateway's as the watch list is
				path: 'oee',
				loadComponent: loadOeeDashboard,
				providers: [ WatchResolver ],
				canActivate: [AuthGuard],
				data: { summary: "OEE dashboard", view: ['gateway/oeeMachines'] },
				resolve: { pageData: WatchResolver }
			},
			...calendarRoutes,//ahead of ':connection' too
			{//the watch list (#419):  rows from any of the gateway's connections, ahead of ':connection', which would take the segment for one
				path: 'watch',
				loadComponent: loadGatewayWatch,
				providers: [ WatchResolver ],
				canActivate: [AuthGuard],
				data: { summary: "Watch list" },
				resolve: { pageData: WatchResolver }
			},
			{
				path: ':connection',
				loadComponent: loadClientDetail,
				providers: [ ClientResolver ],
				canActivate: [AuthGuard],
				data: { summary: "Opc Connection", collectionName: "serverConnections", view: ['gateway/serverConnections'] },
				resolve: { pageData: ClientResolver }
			}
		]
	},
	{
		//AppResolver builds this url from the program name (Jde.AppServer -> appServers), so the segment must match it.
		path: 'apps/appServers/:instance', loadComponent: loadComponentSidenav, canActivate: [AuthGuard],
		children :[
			{
				path: '',
				loadComponent: loadAppServerDetail,
				canActivate: [AuthGuard],
				data: { summary: "Application Server" }
			},
			...calendarRoutes
		]
	},
	{
		//AppResolver builds this url from the program name (Jde.OpcServer -> opcServers), so the segment must match it.
		path: 'apps/opcServers/:instance', loadComponent: loadComponentSidenav, canActivate: [AuthGuard],
		children :[
			{
				path: '',
				loadComponent: loadOpcServerDetail,
				canActivate: [AuthGuard],
				data: { summary: "Opc Server" }
			}
		]
	},
	//the access idiom:  the cards route has no children, so /help/<topic> falls through to the sidenav one.  No AuthGuard on
	//purpose - help stays readable signed out, like login.
	{ path: 'help', title: "Help", loadComponent: loadCards, providers: [helpProvider], data: {summary: "Documentation", icon: "help_outline"} },
	{ path: 'help', loadComponent: loadComponentSidenav,
		children :[
			{ path: ':topic', loadComponent: loadHelpPage, resolve: { topic: helpTopicResolver }, runGuardsAndResolvers: "paramsChange" },
			{ path: ':topic/:subtopic', loadComponent: loadHelpPage, resolve: { topic: helpTopicResolver }, runGuardsAndResolvers: "paramsChange" }//a page split out of another's (HelpTopic.id)
		]
	},
	//Where AuthGuard sends who it refuses and can not send to sign in (#232).  data.noAccess keeps it out of the tiles, the
	//favorites, the search and config.json's `closed` (jde-spa isUnlisted).  No AuthGuard, like help.
	{ path: 'no-access', title: "No access", loadComponent: loadNoAccess, data: {noAccess: true} },
	//last:  a url nothing above matches (a mistyped or stale bookmark) was a blank page (reviews/m3-closing.md #38).  data.notFound
	//keeps it out of the crumbs, tiles, favorites, search and Recently visited (jde-spa isNotFound).  No AuthGuard, like help.
	{ path: '**', title: "Page not found", loadComponent: loadNotFound, data: {notFound: true} }
];