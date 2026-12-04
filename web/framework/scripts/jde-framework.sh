#!/bin/bash
if [ ! -d node_modules ]; then echo must run from angular dir; exit 1; fi;
#HighchartsLoader (control/src/lib/services) and the charts drawn through it are typed against highcharts, a devDependency for the
#typings and the specs alone:  the runtime is an add-on the site serves from addons/highcharts/esm/, never bundled (#302 -
#web/CLAUDE.md, "Add-ons load by URL").  The workspace has to install it - create-workspace.sh's install block only runs when the
#workspace is first created, so an existing one never sees it.  At the exact version the demo's highcharts.sh lays, which
#build-demo.sh holds it to:  a range let a fresh workspace type the site against a later release than the box serves
#(reviews-issue/487-demo-ops.md #11).
if [ "$(jq -r '.devDependencies.highcharts // empty' package.json)" != "13.1.1" ]; then
	npm --silent install --save-dev --save-exact highcharts@13.1.1 || { echo `pwd`; echo npm install highcharts failed; exit 1; };
fi;
