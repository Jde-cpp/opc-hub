#!/bin/bash
#--release: hash the build's output names (see the ng build line); anything else on the command line is ignored.
release=0; for arg in "$@"; do [ "$arg" = "--release" ] && release=1; done
scriptDir="$( cd "$( dirname "${BASH_SOURCE[0]}" )" &> /dev/null && pwd )"
cd $scriptDir;
source env.sh;
baseWebDir=$JDE_BASH/web;
cd ..;
cmd="../framework/scripts/create-workspace.sh my-workspace $baseWebDir/spa $baseWebDir/framework $baseWebDir/access $baseWebDir/opc";
echo $cmd
$cmd || { echo `pwd`; echo $cmd; exit 1; };
cd my-workspace;
#src is the site's folder itself, a symlink as the libraries' sources are (create-workspace.sh).  Its files were hard links, which an
#editor's save, a git switch and a pull each split by replacing the file, and the build then ran the workspace's old copy.  A real src is
#`ng new`'s hello-world, or those hard links.
if [ -d src ] && [ ! -L src ]; then rm -rf ./src; fi;
mklinkDir site `realpath $scriptDir/..` src;
#the icons come from src by the assets entry below:  `ng new`'s, the Angular logo, or an earlier run's links would be served in their place.
rm -f public/favicon.ico public/favicon.svg;
#the application itself is never published, but stamping it keeps the manifest reporting the same version the
#libraries and the C++ services carry, so anything reading it (npm ls, a future about-box) agrees with them.
jdeVersion jdeVer;
jqEdit package.json ".version = \"$jdeVer\"";
#the version as a build-time constant for the about page:  the builder replaces the identifier JDE_VERSION with the string
#literal under serve, build and test alike (the unit-test builder inherits the application options through buildTarget).
#As the presets spell it (yyyy.MM.dd, zeros and all) - the string the installers name themselves by - not npm's zero-less form, which only the
#package versions above need (reviews/install-issues.md, "Version string").
jdeVersionRaw jdeVerRaw;
jqEdit angular.json ".projects.\"my-workspace\".architect.build.options.define = {\"JDE_VERSION\": (\"$jdeVerRaw\" | tojson)}";
#create-workspace.sh writes angular.json, but only when the workspace is absent, so the swap is re-applied here on
#every run.  Without it `ng serve` and `--configuration development` build against the production environment.ts.
jqEdit angular.json '.projects."my-workspace".architect.build.configurations.development.fileReplacements = [{"replace":"src/environments/environment.ts","with":"src/environments/environment.development.ts"}]';
#the initial bundle is 1.31 MB with the pages split off (#351).  What slides back into it check-lazy.mjs finds below, whatever its
#size;  the budget is for what grows there, the warning a little above today's, since one always crossed tells nothing.
jqEdit angular.json '.projects."my-workspace".architect.build.configurations.production.budgets[0] += {"maximumWarning":"1.35mb","maximumError":"1.4mb"}';
#src/assets ships as assets/site - the same shape create-workspace.sh writes for each library's assets dir - and the icons at the output
#root.  They are no links in public/:  the build copies a file's symlink as one, to a path of this machine's.
jqEdit angular.json '.projects."my-workspace".architect.build.options.assets |= ((. // []) | map(select((type=="object" and (.input=="src/assets" or .input=="src")) | not)) + [{"glob":"**/*","input":"src/assets","output":"assets/site","followSymlinks":true},{"glob":"favicon.*","input":"src"}])';
$frameworkDir/scripts/highcharts-addon.sh lay "$@" || exit 1;
echo ------------------- Starting Build -------------------;
#Output hashing: none for a dev build - the dist keeps main.js/styles.css, stable names for whatever points at them and
#no churn - and `all` for a release (--release: the workflows' tag runs), main-<8 chars>.js, which the hub serves as
#immutable (libs/web/server/StaticSite.cpp's cache policy) while index.html stays no-cache, so a new build is picked up
#on the next load and its assets are never revalidated.  Source maps either way: the installers skip *.map
#(apps/OpcHub/setup - reviews/install-issues.md, "Shipped weight"), so they cost nothing shipped and a local dist still debugs.
if [ $release = 1 ]; then hashing=all; else hashing=none; fi
ng build --output-hashing=$hashing --source-map=true --stats-json || { echo `pwd`; echo ng build failed; exit 1; };
dist=dist/my-workspace;
node $frameworkDir/scripts/check-lazy.mjs $dist/browser-stats.json || exit 1;
#the two license lists the about page links (site/assets/help/about.md).  ng build writes its own - the npm packages in the
#bundle - beside browser/, and browser/ is all the workflows upload and the installers pack, so it goes inside, with the
#services' notices (build/third-party-notices.sh) next to it.
cp $dist/3rdpartylicenses.txt $JDE_BASH/THIRD-PARTY-NOTICES.txt $dist/browser/ || { echo `pwd`; echo copying the license lists into $dist/browser failed; exit 1; };
#ng lists the packages whose script it bundled:  the fonts (jde-spa.sh) come in through the sheet, and ship with theirs all
#the same.  Each license is read before it is added, so that one not read stops the build.
for font in @fontsource/roboto material-icons; do
	license=$(jq -er .license node_modules/$font/package.json) && text=$(cat node_modules/$font/LICENSE) && [ -n "$text" ] || { echo `pwd`; echo the license of $font was not read; exit 1; };
	printf 'Package: %s\nLicense: "%s"\n\n%s\n\n%s\n' $font "$license" "$text" "$(printf -- '-%.0s' {1..80})" >> $dist/browser/3rdpartylicenses.txt || { echo `pwd`; echo adding the license of $font failed; exit 1; };
done;
$frameworkDir/scripts/highcharts-addon.sh check $dist/browser || exit 1;