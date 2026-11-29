#!/usr/bin/env bash
# MOCK native bot client for offline Start-RemasterBot NativeExe tests.
set -euo pipefail
dump="${MOCK_NATIVE_EXE_DUMP:-}"
if [[ -z "$dump" ]]; then
  echo "mock-native-exe-client.sh requires MOCK_NATIVE_EXE_DUMP" >&2
  exit 2
fi
run_exit="${MOCK_NATIVE_EXE_EXIT_CODE:-0}"
run_num=1
if [[ -n "${MOCK_NATIVE_EXE_APPEND:-}" && -f "$dump" ]]; then
  run_num=$(($(grep -c '^Run=' "$dump" || true) + 1))
fi
{
  echo "Run=$run_num"
  echo "Args=$*"
  echo "Cwd=$PWD"
  echo "---"
} >>"$dump"
echo "MOCK NativeExe OK Run=$run_num exit=$run_exit"
exit "$run_exit"
