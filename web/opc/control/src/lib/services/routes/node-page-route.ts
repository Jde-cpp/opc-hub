import { Route } from '@angular/router';
import { AuthGuard } from 'jde-access';
import { loadNodeDetail } from '../../pages/opc-pages';
import { NodeResolver } from '../resolvers/node-resolver';

//A node's page, the child of a site's `:gateway/:connection` route, whose params NodeResolver reads as much as this one's own
//segments.  So it is resolved again when any param of its url changes:  a `pathParams…` policy compares this route's segments alone,
//and a link to the same path on another connection kept the last one's rows, live values and Write under the new url
//(reviews/angular-review4.md #1).  With its resolver, so the spec tests the route a site uses.
export const nodePageRoute:Route = {
	path: '**',
	loadComponent: loadNodeDetail,
	providers: [ NodeResolver ],
	canActivate: [AuthGuard],
	data: { summary: "Opc Gateway Detail", collectionName: "serverConnections", view: ['gateway/serverConnections'] },
	resolve: { pageData: NodeResolver },
	runGuardsAndResolvers: "paramsOrQueryParamsChange"
};