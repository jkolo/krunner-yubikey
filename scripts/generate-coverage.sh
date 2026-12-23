#!/bin/bash
# Show which lines of src/ the tests have run, and write the details to coverage-report/.
# Usage: scripts/generate-coverage.sh <build directory>
# Needs gcovr, and a build with -DENABLE_COVERAGE=ON whose tests have been run.

set -euo pipefail

build="$(realpath "$1")"
cd "$(dirname "$0")/.."
mkdir -p coverage-report
gcovr --gcov-executable 'llvm-cov gcov' --filter src/ --txt - \
    --cobertura coverage-report/coverage.xml --html-details coverage-report/index.html "$build"
