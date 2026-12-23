#!/bin/bash
# Build the program in a container and run its tests there.
# Usage: scripts/run-tests-podman.sh [arguments for ctest]
#   scripts/run-tests-podman.sh                        # all tests
#   scripts/run-tests-podman.sh -R test_oath_protocol  # one test

set -euo pipefail

"$(dirname "$0")/build-container.sh" test
podman run --rm registry.kolosowscy.pl/krunner-yubikey-oath:test-latest \
    ctest --test-dir build-clang-release --output-on-failure -j4 "$@"
