#!/usr/bin/env bash
# iisdk:module
set -euo pipefail
module_dir="$(CDPATH= cd -P -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
sdk_root="${IISDK_PREFIX_ROOT:-$HOME/.local/SDK}"
driver="$module_dir/../iiSDKBuilder/src/Python/InstallModule.py"
if [[ ! -f "$driver" ]]; then
    driver="$sdk_root/iiSDKBuilder/share/iiSDKBuilder/python/InstallModule.py"
fi
if [[ "${IIVISUALCODEC_BOOTSTRAP:-0}" == 1 ]]; then
    "${PYTHON_BINARY:-python3}" -B "$module_dir/tools/bootstrap_dependencies.py" --jobs "${BUILD_JOBS:-4}"
    "${PYTHON_BINARY:-python3}" -B "$module_dir/tools/prepare_python_bindings.py"
fi
exec "${PYTHON_BINARY:-python3}" -B "$driver" "$module_dir" "$@"
