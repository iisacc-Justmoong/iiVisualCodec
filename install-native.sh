#!/usr/bin/env bash
set -euo pipefail
module_dir="$(cd "$(dirname "$0")" && pwd)"
sdk_prefix="${IISDK_NATIVE_PREFIX:-$HOME/.local/SDK/iiVisualCodec}"
backend_prefix="$module_dir/resources/dependencies/prefix"
if [[ "${IIVISUALCODEC_BOOTSTRAP:-0}" == 1 ]]; then
    python3 "$module_dir/tools/bootstrap_dependencies.py" --jobs "${BUILD_JOBS:-4}"
    python3 "$module_dir/tools/prepare_python_bindings.py"
fi
export PKG_CONFIG_PATH="$backend_prefix/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
cmake -S "$module_dir" -B "$module_dir/build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$sdk_prefix" -DCMAKE_PREFIX_PATH="$backend_prefix;$sdk_prefix" -DIIVISUALCODEC_VIDEO=ON -DIIVISUALCODEC_USD=ON -DIIVISUALCODEC_OPENCV=ON -DIIVISUALCODEC_3D=ON -DIIVISUALCODEC_CAD=ON -DCMAKE_OSX_DEPLOYMENT_TARGET=12.0 -DCMAKE_FIND_FRAMEWORK=LAST -DCMAKE_DISABLE_FIND_PACKAGE_Qt5=ON -DCMAKE_DISABLE_FIND_PACKAGE_Qt6=ON -DBUILD_TESTING=ON  "$@"
cmake --build "$module_dir/build" --parallel "${BUILD_JOBS:-6}"
ctest --test-dir "$module_dir/build" --output-on-failure
cmake --install "$module_dir/build"
