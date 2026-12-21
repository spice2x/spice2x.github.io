#!/usr/bin/env bash

# set to EN-US for consistency
LANG=en_us_8859_1

# report the failing command before another command changes its exit status
set -e
trap 'echo "ERROR: $BASH_COMMAND exited with status $?" >&2' ERR

BUILD_TYPE="Release"
DIST_SUFFIX=""
IGNORE_CACHE=0
DIST_ENABLE=1

# Parse options
while getopts "drinh" opt; do
  case $opt in
    d|r)
      if [[ $BUILD_TYPE != Release ]]; then
        echo "Specify only one of -d or -r" >&2
        exit 1
      fi
      if [[ $opt == d ]]; then
        BUILD_TYPE="Debug"
        DIST_SUFFIX="-dbg"
      else
        BUILD_TYPE="RelWithDebInfo"
        DIST_SUFFIX="-relwithdebinfo"
      fi
      ;;
    i) IGNORE_CACHE=1 ;;
    n) DIST_ENABLE=0 ;;
    h)
      echo "Usage: $0 [-d | -r] [-i] [-n]"
      echo "  -d: Build debug binaries with DWARF symbols"
      echo "  -r: Build optimized binaries with DWARF symbols"
      echo "  -i: Ignore build cache"
      echo "  -n: Skip distribution ZIP archives"
      echo "  -h: Show this help"
      exit 0
      ;;
    \?)
      echo "Invalid option: -$OPTARG" >&2
      exit 1
      ;;
  esac
done

# settings
GIT_BRANCH=$(git rev-parse --abbrev-ref HEAD 2> /dev/null || echo "none")
GIT_HEAD=$(git rev-parse HEAD || echo "none")
TOOLCHAIN_32="${TOOLCHAIN_32:-"/usr/share/mingw/toolchain-i686-w64-mingw32.cmake"}"
TOOLCHAIN_64="${TOOLCHAIN_64:-"/usr/share/mingw/toolchain-x86_64-w64-mingw32.cmake"}"
TOOLCHAIN_WINXP_32="${TOOLCHAIN_WINXP_32:-"/opt/llvm-mingw-xp/toolchain-files/cmake/i686-mingw32-clang.cmake"}"
BUILDDIR_32="./cmake-build-${BUILD_TYPE,,}-32"
BUILDDIR_64="./cmake-build-${BUILD_TYPE,,}-64"
BUILDDIR_WINXP_32="./cmake-build-${BUILD_TYPE,,}-winxp-32"
OUTDIR="./bin/spice2x"
OUTDIR_EXTRAS="${OUTDIR}/extras"

CLEAN_BUILD=1
INCLUDE_SRC=1
DIST_FOLDER="./dist"
DIST_NAME="spice2x-$(date +%y-%m-%d)${DIST_SUFFIX}.zip"
DIST_NAME_EXTRAS="spice2x-$(date +%y-%m-%d)-full${DIST_SUFFIX}.zip"
TARGETS_32="spicetools_spice spicetools_spice_laa spicetools_stubs_cpusbxpkm spicetools_sdk_sample_v0_flat_c_32"
TARGETS_64="spicetools_stubs_nvEncodeAPI64 spicetools_stubs_nvcuvid spicetools_stubs_nvcuda spicetools_spice64 spicetools_sdk_sample_v0_flat_c_64 spicetools_sdk_sample_v0_cpp_64"
TARGETS_XP32="spicetools_cfg spicetools_spice"

# is the XP-compatible toolchain installed?
XP_MUST_BUILD=0
BUILD_XP_32=0
if [ -f "$TOOLCHAIN_WINXP_32" ]; then
	BUILD_XP_32=1;
	# ship one launcher linked against the XP-compatible runtime
	CFG_DIR=${BUILDDIR_WINXP_32}/spicetools/32
elif ((XP_MUST_BUILD > 0))
then
	echo "WinXP 32bit toolchain not available, aborting"
	exit 1
else
	TARGETS_32+=" spicetools_cfg"
	CFG_DIR=${BUILDDIR_32}/spicetools/32
fi

# determine number of cores
CORES=$(nproc)

# print information
echo ""
echo "SpiceTools Build-Script"
echo "======================="
echo "Host: $(uname -sro)"
echo "Date: $(date)"
echo "Git Branch: $GIT_BRANCH"
echo "Git Head: $GIT_HEAD"
echo "Toolchain for 32bit targets: $TOOLCHAIN_32"
echo "Toolchain for 64bit targets: $TOOLCHAIN_64"
if ((BUILD_XP_32 > 0))
then
	echo "Toolchain for WinXP 32bit targets: $TOOLCHAIN_WINXP_32"
else
	echo "WinXP 32bit toolchain not available, skipping WinXP 32bit builds"
fi
echo "Distribution Name: $DIST_NAME"
echo "Build Type: $BUILD_TYPE"
echo "Cores: $CORES"
echo ""

if ((IGNORE_CACHE > 0))
then
  echo "Ignoring build cache..."
else
 export CCACHE_DIR="$(pwd)/.ccache"
 export CMAKE_CXX_COMPILER_LAUNCHER=ccache
 export CMAKE_C_COMPILER_LAUNCHER=ccache
fi

time {
	# 32 bit
	echo "Building 32bit targets..."
	echo "========================="
	if ((CLEAN_BUILD > 0))
	then
		rm -rf ${BUILDDIR_32}
	fi
	mkdir -p ${BUILDDIR_32}
	pushd ${BUILDDIR_32} > /dev/null
	cmake -G "Ninja" -DCMAKE_TOOLCHAIN_FILE=${TOOLCHAIN_32} -DCMAKE_BUILD_TYPE=${BUILD_TYPE} "$OLDPWD"
	ninja ${TARGETS_32}
	popd > /dev/null

	# 64 bit
	echo ""
	echo "Building 64bit targets..."
	echo "========================="
	if ((CLEAN_BUILD > 0))
	then
		rm -rf ${BUILDDIR_64}
	fi
	mkdir -p ${BUILDDIR_64}
	pushd ${BUILDDIR_64} > /dev/null
	cmake -G "Ninja" -DCMAKE_TOOLCHAIN_FILE=${TOOLCHAIN_64} -DCMAKE_BUILD_TYPE=${BUILD_TYPE} "$OLDPWD"
	ninja ${TARGETS_64}
	popd > /dev/null

	if ((BUILD_XP_32 > 0))
	then
		# 32 bit Windows XP
		echo ""
		echo "Building 32bit targets (WinXP toolchain)..."
		echo "========================="
		if ((CLEAN_BUILD > 0))
		then
			rm -rf ${BUILDDIR_WINXP_32}
		fi
		mkdir -p ${BUILDDIR_WINXP_32}
		pushd ${BUILDDIR_WINXP_32} > /dev/null
		cmake -G "Ninja" -DCMAKE_TOOLCHAIN_FILE=${TOOLCHAIN_WINXP_32} -DCMAKE_BUILD_TYPE=${BUILD_TYPE} -DSPICE_XP=ON "$OLDPWD"
		ninja ${TARGETS_XP32}
		popd > /dev/null
	else
		echo ""
		echo "Skipping WinXP 32bit builds, toolchain not specified"
	fi

	echo ""
	echo "Compilation process done :)"
	echo "==========================="
}

echo ""
echo "Checking Win7 compatibility..."
echo "============================="
if ! command -v windows_dll_compat_checker &> /dev/null; then
	echo "WARNING: windows_dll_compat_checker not found, skipping Win7 compatibility check"
else
	windows_dll_compat_checker -s PREMADE/konami_win7_museca_x86_64.ini \
		${BUILDDIR_64}/spicetools/64/spice64.exe
	windows_dll_compat_checker -s PREMADE/konami_win7_museca_x86_64_32bit_dlls.ini \
		${CFG_DIR}/spicecfg.exe \
		${BUILDDIR_32}/spicetools/32/spice.exe
fi

if ((BUILD_XP_32 > 0))
then
	echo ""
	echo "Checking XP compatibility..."
	echo "============================="
	if ! command -v windows_dll_compat_checker &> /dev/null; then
		echo "WARNING: windows_dll_compat_checker not found, skipping XP compatibility check"
	else
		windows_dll_compat_checker -s PREMADE/konami_winxp_jubeat_i686.ini \
			${CFG_DIR}/spicecfg.exe \
			${BUILDDIR_WINXP_32}/spicetools/32/spice.exe
	fi
fi

# copy to output directory
echo "Copy files to output directory..."

rm -rf ${OUTDIR}
mkdir -p ${OUTDIR}/stubs/{32,64}
mkdir -p ${OUTDIR_EXTRAS}/largeaddressaware
mkdir -p ${OUTDIR_EXTRAS}/sdk/samples/{32,64}
mkdir -p ${OUTDIR_EXTRAS}/updater

BIN32=${BUILDDIR_32}/spicetools/32
BIN64=${BUILDDIR_64}/spicetools/64
cp ${CFG_DIR}/spicecfg.exe ${BIN32}/spice.exe ${BIN64}/spice64.exe ${OUTDIR}
cp ${BIN32}/spice_laa.exe ${OUTDIR_EXTRAS}/largeaddressaware/spice.exe
cp ${BIN64}/{nvEncodeAPI64,nvcuda,nvcuvid}.dll ${OUTDIR}/stubs/64
cp ${BIN32}/cpusbxpkm.dll ${OUTDIR}/stubs/32
cp ${BIN32}/sdk_sample_v0_flat_c.dll ${OUTDIR_EXTRAS}/sdk/samples/32/v0_flat_c.dll
cp ${BIN64}/sdk_sample_v0_flat_c.dll ${OUTDIR_EXTRAS}/sdk/samples/64/v0_flat_c.dll
cp ${BIN64}/sdk_sample_v0_cpp.dll ${OUTDIR_EXTRAS}/sdk/samples/64/v0_cpp.dll
if ((BUILD_XP_32 > 0))
then
	mkdir -p ${OUTDIR_EXTRAS}/winxp
	cp ${BUILDDIR_WINXP_32}/spicetools/32/spice.exe ${OUTDIR_EXTRAS}/winxp
fi

# pack source files to output directory
if ((INCLUDE_SRC > 0))
then
	mkdir -p ${OUTDIR}/src
	echo "Generating source file archive..."
	git archive --format tar.gz --prefix=spice2x/ HEAD ./ > "${OUTDIR}/src/spice2x-${GIT_BRANCH}.tar.gz" 2>/dev/null || \
		echo "WARNING: Couldn't get git to create the archive. Is this a git repository?"
fi

# sdk headers
cp -r ./sdk/include ${OUTDIR_EXTRAS}/sdk

# copy resources
mkdir ${OUTDIR_EXTRAS}/api
find ./api/resources/python -name "__pycache__" -exec rm -rf {} +
cp -r ./api/resources/* ${OUTDIR_EXTRAS}/api

# generate the standalone updater for the full archive
bash ./build_updaters.sh "${OUTDIR_EXTRAS}/updater"

# build distribution archive
if ((DIST_ENABLE > 0))
then
	DIST_COMMENT=${DIST_NAME}$'\n'"$GIT_BRANCH - $GIT_HEAD"$'\nThank you for playing.'
	echo "Building dist..."
	mkdir -p ${DIST_FOLDER}
	rm -f "${DIST_FOLDER}/${DIST_NAME}" "${DIST_FOLDER}/${DIST_NAME_EXTRAS}"
	pushd ${OUTDIR} > /dev/null
	zip -qrXT9 "$OLDPWD/${DIST_FOLDER}/${DIST_NAME}" . -x "extras/*" -z <<< "$DIST_COMMENT"
	echo "Building extras..."
	zip -qrXT9 "$OLDPWD/${DIST_FOLDER}/${DIST_NAME_EXTRAS}" . -z <<< "$DIST_COMMENT"
	popd > /dev/null
fi

# finish
echo "All done!"
exit 0
