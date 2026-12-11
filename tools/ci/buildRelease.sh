#!/usr/bin/env bash
set -euo pipefail

cmake --preset linux-clang-release
cmake --build --preset linux-clang-release
ctest --preset linux-clang-release
python -B tests/ReleasePipelineTest.py
