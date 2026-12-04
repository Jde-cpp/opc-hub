#!/bin/bash
#Highcharts is an add-on no install carries (#302 - web/CLAUDE.md, "Add-ons load by URL"):  HighchartsLoader imports it by URL from
#addons/highcharts/esm/ under the site, where a licensed site copies the package's esm folder.  jde-framework.sh installs the package
#in every workspace, for its typings, so every site's setup.sh runs this from the workspace, on either side of its ng build:
#	highcharts-addon.sh lay [--release]		anything else on the command line is ignored
#	highcharts-addon.sh check <browser dir>
if [ ! -d node_modules ]; then echo must run from angular dir; exit 1; fi;
case "$1" in
lay)
	#A dev build gets the add-on from node_modules under public/, the folder the build copies to the output root;  a release never
	#does, and is checked below.  Nor does a CI run:  a release workflow run by hand builds without --release and uploads the dist as
	#an artifact of a public repo.
	release=0; for arg in "$@"; do [ "$arg" = "--release" ] && release=1; done;
	addon=public/addons/highcharts;
	rm -rf $addon;
	if [ $release = 0 ] && [ -z "$CI" ] && [ -d node_modules/highcharts/esm ]; then
		mkdir -p $addon && cp -r node_modules/highcharts/esm $addon/ && find $addon -type f \( ! -name '*.js' -o -name '*.src.js' \) -delete || { echo copying the Highcharts add-on failed; exit 1; };
	fi;;
check)
	#the "done when" of #302:  no Highcharts in what the installers pack - its files carry the vendor's name in their headers, as
	#the licence list would;  our sources never use it.  On every build, a dev build's own add-on folder aside, so a pull request's
	#CI run finds it rather than a release's tag.
	if [ ! -d "$2" ]; then echo "no build to check for Highcharts at '$2'"; exit 1; fi;
	if found=$(grep -rl --exclude-dir=addons Highsoft "$2"); then echo "Highcharts is in the build: $found"; exit 1; fi;;
*) echo "usage:  highcharts-addon.sh lay [--release] | check <browser dir>"; exit 1;;
esac;