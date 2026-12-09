#!/usr/bin/env bash
# 仓库内扩展验收：编译并运行 extra_check.cpp（含精确期望值、差分/fuzz、
# 4 KB 内存门限与吞吐测量）。题面规定的验收命令仍是 build.bat
# （g++ 等价命令见本脚本中的编译行），两者互不影响。
set -euo pipefail

dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
out="${TMPDIR:-/tmp}/cppmax_extra_check"

CXX="${CXX:-g++}"
"$CXX" -std=c++20 -O2 -Wall -Wextra -Wpedantic \
  "$dir/core.cpp" "$dir/extra_check.cpp" -o "$out"
"$out"
