#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="$ROOT_DIR/build"
SDK_DIR=""
MOCK_ONLY=0

while [[ $# -gt 0 ]]; do
  case "$1" in
    --mock)
      MOCK_ONLY=1
      shift
      ;;
    --sdk-dir)
      SDK_DIR="${2:-}"
      shift 2
      ;;
    *)
      echo "Unknown option: $1" >&2
      echo "Usage: $0 [--mock | --sdk-dir <path/to/ctp_sdk_linux64>]" >&2
      exit 2
      ;;
  esac
done

rm -rf "$BUILD_DIR"
mkdir -p "$BUILD_DIR"

if [[ "$MOCK_ONLY" -eq 1 || -z "$SDK_DIR" ]]; then
  echo "Building CTPBridge native library in MOCK-ONLY mode..."
  cmake -S "$ROOT_DIR" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Release
else
  echo "Building CTPBridge native library with Linux CTP SDK: $SDK_DIR"
  ln -sf "$SDK_DIR/thostmduserapi_se.so" "$BUILD_DIR/libthostmduserapi_se.so"
  ln -sf "$SDK_DIR/thosttraderapi_se.so" "$BUILD_DIR/libthosttraderapi_se.so"
  cmake -S "$ROOT_DIR" -B "$BUILD_DIR" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCTP_WITH_VENDOR=ON \
    -DCTP_ENABLE_AUTH=ON \
    -DCTP_SDK_INCLUDE_DIR="$SDK_DIR" \
    -DCTP_MD_LIBRARY="$SDK_DIR/thostmduserapi_se.so" \
    -DCTP_TRADER_LIBRARY="$SDK_DIR/thosttraderapi_se.so" \
    -DCMAKE_SHARED_LINKER_FLAGS="-L$BUILD_DIR -Wl,-rpath,\$ORIGIN" \
    -DCMAKE_EXE_LINKER_FLAGS="-Wl,-rpath-link,$BUILD_DIR"
fi

cmake --build "$BUILD_DIR" -j
(cd "$BUILD_DIR" && ctest --output-on-failure)
echo "Built: $BUILD_DIR/libctp_bridge.so"
