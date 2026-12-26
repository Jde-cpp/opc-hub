#Function bodies are subshells - ( ) not { } - so sourcing callers (CLAUDE.md flow, VS Code tasks) don't inherit cd/set -o pipefail/variables.
function buildRelativePath() (
	cmakeSourceDir=$1; #/home/duffyj/code/jde/opc-hub2
	absoluteFile=$2; #/home/duffyj/code/jde/opc-hub2/apps/OpcGateway/tests/BrowseTests.cpp
	relativePath=${absoluteFile#"$cmakeSourceDir/"};
	relativePath=${relativePath%/*};
	filename=$(basename "$absoluteFile");
	if [[ $filename == "main.cpp" ]]; then sub=exe; else sub=lib; fi;
	relativePath=${relativePath/\/src\///$sub/}; #component-anchored: mid-path /src/ …
	relativePath=${relativePath/%\/src//$sub};   #… or trailing /src - never a substring like foosrc.
	echo $relativePath;
)
function absoluteFile() (
	workspaceFolder=$1;
	relativeFile=$2;
	absoluteFile=`realpath $workspaceFolder/$relativeFile`; #/home/duffyj/code/jde/Framework/source/io/DiskWatcher.cpp
	echo $absoluteFile;
)
#Shared by compile/buildProject.  The cache is authoritative for the source dir; deriving it from $buildRoot's
#basename breaks whenever the build dir and the checkout are named differently.  Only add_subdirectory() dirs get
#a build dir - nested source dirs (libs/ql/ops, apps/AppServer/src/auth) don't, so walk up to the nearest Makefile;
#buildRelativePath supplies the src->lib/exe rename first.  Echoes "<repoSourceDir> <buildDir> <relativeFile>"
#on success, the failure reason on non-zero return.
function makefileDirForFile() (
	buildRoot=$1; # /mnt/ram/jde/clang++/opc-hubX/debug
	file=$2; #/home/duffyj/code/jde/opc-hub2/apps/OpcGateway/tests/BrowseTests.cpp
	cache=$buildRoot/CMakeCache.txt;
	if [ ! -f "$cache" ]; then
		echo "no CMakeCache.txt in $buildRoot - run reconfig first.";
		return 1;
	fi;
	#realpath both sides: $file is already canonical (callers realpath it), but CMAKE_HOME_DIRECTORY is the raw
	#-S path - VS Code CMake Tools passes an unresolved ${workspaceFolder}/../../.. so symlinks/.. wouldn't match.
	homeDir=$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$cache");
	if [[ -z $homeDir ]]; then
		echo "no CMAKE_HOME_DIRECTORY in $cache - reconfigure the build.";
		return 1;
	fi;
	repoSourceDir=$(realpath "$homeDir");
	relativeFile=${file#"$repoSourceDir/"}; #libs/fwk/src/io/json.cpp
	if [[ $relativeFile == "$file" ]]; then
		echo "$file is not under $repoSourceDir.";
		return 1;
	fi;
	buildDir=$buildRoot/`buildRelativePath $repoSourceDir $file`;
	while [[ $buildDir != $buildRoot && ! -f $buildDir/Makefile ]]; do buildDir=${buildDir%/*}; done;
	if [[ $buildDir == $buildRoot ]]; then
		echo "no Makefile for $relativeFile under $buildRoot - not a configured source dir.";
		return 1;
	fi;
	echo "$repoSourceDir $buildDir $relativeFile";
)
function buildProject() (
	buildRoot=$1; # ${config:cmake.buildDirectory}/debug - full build dir, same as compile.
	workspaceFolder=$2; #${fileWorkspaceFolder}
	relativeFile=$3; #${relativeFile} e.g. ../tests/BrowseTests.cpp
	file=`absoluteFile $workspaceFolder $relativeFile`; #/home/duffyj/code/jde/opc-hub2/apps/OpcGateway/tests/BrowseTests.cpp
	resolved=$(makefileDirForFile "$buildRoot" "$file") || { echo "buildProject: $resolved"; return 1; };
	read repoSourceDir buildDir relativeFile <<< "$resolved";
	echo "buildProject buildRoot=$buildRoot, buildDir=$buildDir";
	make -C $buildDir -j$(nproc) 2>&1;
)
function compile() (
	buildRoot=$1; # /mnt/ram/jde/clang++/opc-hubX/debug
	file=$(realpath "$2"); #/home/duffyj/code/jde/opc-hub2/apps/OpcGateway/tests/BrowseTests.cpp
	resolved=$(makefileDirForFile "$buildRoot" "$file") || { echo "compile: $resolved"; return 1; };
	read repoSourceDir buildDir relativeFile <<< "$resolved"; #relativeFile=libs/fwk/src/io/json.cpp

	#The Makefile is authoritative for the object target: its name is relative to the CMakeLists that owns the
	#file, which isn't derivable from the path - e.g. apps/<App>/CMakeLists.txt lists src/main.cpp, so the rule
	#in apps/<App>/exe is src/main.cpp.o, not main.cpp.o.  Longest path-anchored suffix match wins.
	obj=$(grep -oE '^[A-Za-z0-9_/.+-]+\.o:' $buildDir/Makefile | sed 's/:$//' | awk -v f="$relativeFile" '
		{ o=$0; sub(/\.o$/, "", o); n=length(f); m=length(o);
			if( n>=m && substr(f, n-m+1)==o && (n==m || substr(f, n-m, 1)=="/") && m>bestLen ){ best=$0; bestLen=m } }
		END{ if( bestLen ) print best }' );
	if [ -z "$obj" ]; then
		echo "compile: no object rule for $relativeFile in $buildDir/Makefile - not a source of any target there.";
		return 1;
	fi;
	cd $buildDir || return 1;
	echo "make -C $buildDir $obj";
	make $obj 2>&1;
)
function reconfig() (
	buildDir=$1;
	repoSourceDir=$(realpath $2);
	preset=$3;
	shift 3; #the rest go to cmake, e.g. -DJDE_TEST_SERVERS=mysql.
	echo "reconfig repoSourceDir=$repoSourceDir buildDir=$buildDir preset=$preset $*";
	mkdir -p $buildDir/runtime/logs;
	cd $buildDir || return 1;
	rm -f CMakeCache.txt;
	echo `pwd` | tee cmake.output;
	echo "cmake -B $buildDir -S $repoSourceDir -Wno-dev --preset "$preset" $* 2>&1" | tee -a cmake.output;
	#-B required: no Linux preset sets binaryDir, and preset mode ignores cwd (defaults to the source dir).
	cmake -B $buildDir -S $repoSourceDir -Wno-dev --preset "$preset" "$@" 2>&1 | tee -a cmake.output;
	if [ -f "$buildDir/compile_commands.json" ]; then
		cp $buildDir/compile_commands.json $repoSourceDir/compile_commands.json;
	fi
)
function build() (
	echo "build $@";
	repoBuildDir=$1;
	repoSourceDir=$(realpath $2);
	target=$3;
	file=$3;
	case "$target" in ""|.*) file=all;; esac; #an empty or dot-leading target would make the log a hidden ".output".
	#No target = cmake's default target (all).  --target must be omitted entirely, not passed empty: cmake reads the
	#next argument as the target name, and with nothing after it errors out rather than building anything.
	targetArg=();
	[ -n "$target" ] && targetArg=( --target "$target" );
	cd $repoBuildDir || return 1;
	set -o pipefail;
	echo `pwd`/$file.output | tee $file.output;
	echo "cmake --build . -j ${targetArg[*]}" | tee -a $file.output;
	cmake --build . -j "${targetArg[@]}" 2>&1 | tee -a $file.output;
)
function clean() (
	repoBuildDir=$1; #scope to this checkout's build dir - a find from $1 would sweep every checkout's PCHs.
	cd $repoBuildDir || return 1;
	start=$SECONDS;
	cmake --build . --target clean; result=$?;
	count=0; bytes=0;
	while read -r size path; do
		echo "$path"; ((++count)); ((bytes+=size));
	done < <(find . -name 'cmake_pch.hxx.pch' -printf '%s %p\n' -delete);
	[ $result -eq 0 ] && status=ok || status="FAILED ($result)";
	echo "clean $(pwd): cmake clean $status, $count pch deleted ($(numfmt --to=iec $bytes)), $((SECONDS-start))s";
	return $result;
)
function buildTests() (
	baseTarget=$3;
	if [[ $baseTarget == "Jde.Opc.Gateway" ]]; then
		baseTarget="Jde.Opc";
	fi;
	if [[ -z $baseTarget ]]; then
		build $1 $2;
	else
		build $1 $2 $baseTarget.Tests;
	fi;
)