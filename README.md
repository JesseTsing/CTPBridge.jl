# CTPBridge.jl

[![CI](https://github.com/JesseTsing/CTPBridge.jl/actions/workflows/ci.yml/badge.svg)](https://github.com/JesseTsing/CTPBridge.jl/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

A clean, standalone C/C++17 + Julia ABI bridge (`ctp_bridge`) for China Futures **CTP** (Comprehensive Transaction Platform, tested with CTP SE v6.7.11 and SimNow) on both **Linux x64** and **Windows x64**.

## 中文简介

**CTPBridge.jl** 是一个轻量、零第三方 Julia 包依赖的中国期货 **CTP（上期技术综合交易平台 / SimNow）** C ABI + Julia 接口库，支持 **Linux x64** 与 **Windows x64** 双平台：

- **GC 安全隔离**：C/C++ 桥接层将 CTP SPI 回调异步写入线程安全队列，回调函数永远不进入 Julia 运行时或触发 GC。
- **全量 46 字段深度行情**：通过 `CTPDepthEvent`（520 字节）完整透传 `CThostFtdcDepthMarketDataField` 的 46 个有效字段（开高低收、昨结、持仓量、均价、五档买卖价量、上下带价、`ActionDay` 等），同时向后兼容精简 688 字节 `CTPRawEvent`。
- **完整交易链路**：支持穿透式认证（`ctp_authenticate`）、登录、结算单确认、资金/持仓/委托/成交查询、限价报撤单及 `dry_run=true` 安全模式。
- **离线 Mock 模式**：无需安装官方 CTP SDK 或连接网络，即可直接编译并运行完整单测与行情/交易 Demo。

---

- **C ABI boundary (`include/ctp_bridge.h`)**: No vendor C++ SDK types cross the FFI boundary. SDK callbacks copy events into a mutex-protected queue and never enter the Julia runtime or trigger Julia GC.
- **Full 46-field Depth Market Data (`ctp_depth_event`, 520 bytes)**: Exposes all valid fields of `CThostFtdcDepthMarketDataField` (OHLC, pre-settlement, open interest, average price, 5-level bid/ask, banding prices, `ActionDay`, `ExchangeInstID`), while preserving backwards-compatible ABI v1 (`ctp_event`, 688 bytes).
- **Complete Trading Lifecycle (`TraderClient`)**: Supports穿透式认证 (`ctp_authenticate`), login (`ctp_login`), settlement confirmation (`ctp_settlement_confirm`), account/position/order/trade queries (`ctp_query`), order insert & cancel (`ctp_order_insert`, `ctp_order_cancel`), and `dry_run=true` safety mode.
- **Deterministic Offline Mock Mode (`mock=true`)**: Compile and run full unit tests and demos without any vendor SDK or network connection.

## Repository Layout

```text
CTPBridge.jl/
├── CMakeLists.txt           # C++17 shared library + CTest suite
├── Project.toml             # Standalone Julia package (stdlibs only)
├── include/
│   ├── ctp_bridge.h         # Public C ABI (ctp_event, ctp_depth_event, ctp_order, ctp_cancel)
│   └── ctp_vendor.h         # Optional Windows MSVC adapter ABI
├── src/
│   ├── ctp_bridge.cpp       # C++17 bridge & CTP SPI implementation
│   ├── ctp_vendor_msvc.cpp  # Optional Windows MSVC vendor adapter
│   └── CTPBridge.jl         # Standalone Julia wrapper (MdClient, TraderClient)
├── tests/
│   ├── bridge_test.cpp      # C++ ABI & queue tests
│   └── header_c_test.c      # Pure C header compatibility check
├── test/
│   └── runtests.jl          # Julia unit tests
└── examples/
    ├── md_demo.jl           # Julia market data demo (mock or live SimNow)
    └── trader_demo.jl       # Julia trading demo (mock or live SimNow)
```

> **Note**: Proprietary CTP SDK headers (`ThostFtdc*.h`) and vendor libraries (`thostmduserapi_se.so` / `thosttraderapi_se.so` / `.dll` / `.lib`) are **not** bundled in this repository. Point CMake at your local CTP SDK directory when building with `-DCTP_WITH_VENDOR=ON`.

## Building the Native Bridge

Both **Linux x64** and **Windows x64** support the full 46-field `ctp_depth_event` ABI and `TraderClient` lifecycle.

### Linux x64 (CMake + GCC/Clang)

```bash
# Mock-only (no CTP SDK required)
bash scripts/build-linux.sh --mock

# Live CTP SDK (e.g. CTP SE v6.7.11)
bash scripts/build-linux.sh --sdk-dir /path/to/v6.7.11_api_traderapi_se_linux64
```

### Windows x64 (MSVC Vendor Adapter + MinGW Clang++)

On Windows, the vendor C++ virtual-table boundary (`src/ctp_vendor_msvc.cpp`) is compiled with MSVC `cl.exe`, while the thread-safe queue & C ABI DLL (`build/ctp_bridge.dll`) is linked with MinGW `clang++`/`g++`:

```powershell
# Mock-only (no CTP SDK required)
pwsh -File scripts/build-windows.ps1 -MockOnly

# Live CTP SDK (e.g. CTP SE v6.7.11 Windows x64)
pwsh -File scripts/build-windows.ps1 `
  -SdkRoot "D:\path\to\20250617_traderapi64_se_windows" `
  -Flavor CTP `
  -Compiler "C:\path\to\cl.exe" `
  -QueueCompiler "C:\path\to\clang++.exe"
```

When running live (`mock=false`) on Windows, point `CTP_MD_DLL` and `CTP_TRADER_DLL` to the matching x64 SDK DLLs:

```powershell
$env:CTP_MD_DLL = "D:\path\to\thostmduserapi_se.dll"
$env:CTP_TRADER_DLL = "D:\path\to\thosttraderapi_se.dll"
```

## Running Julia Tests & Demos

### Unit Tests

```bash
julia --project=. test/runtests.jl
```

### Market Data Demo (`examples/md_demo.jl`)

```bash
# Offline mock mode
CTP_MOCK=1 julia --project=. examples/md_demo.jl

# Live SimNow MD (read-only, 46-field full_depth)
julia --project=. examples/md_demo.jl
```

### Trading Demo (`examples/trader_demo.jl`)

```bash
# Offline mock mode
CTP_MOCK=1 julia --project=. examples/trader_demo.jl

# Live SimNow: login + settlement confirm + query account & positions (dry_run=1 by default)
CTP_USER="your_simnow_id" CTP_PASSWORD="your_password" \
  julia --project=. examples/trader_demo.jl

# Live SimNow 1-lot insert + immediate cancel test
CTP_USER="your_simnow_id" CTP_PASSWORD="your_password" \
CTP_DRY_RUN=0 CTP_TEST_INST="rb2705" CTP_TEST_EXCH="SHFE" CTP_TEST_PRICE="3030.0" \
  julia --project=. examples/trader_demo.jl
```

## Environment Variables

| Variable | Default | Description |
|---|---|---|
| `CTP_BRIDGE_PATH` | `<repo>/build/libctp_bridge.so` | Explicit path to compiled bridge library |
| `CTP_MOCK` | `0` | Set `1` in demos for offline mock mode |
| `CTP_MD_FRONT` | `tcp://182.254.243.31:30012` | CTP MD front URI |
| `CTP_TRADER_FRONT` | `tcp://182.254.243.31:30002` | CTP Trader front URI |
| `CTP_BROKER` | `9999` | Broker ID |
| `CTP_USER` / `CTP_PASSWORD` | `""` | Account credentials (never commit to git) |
| `CTP_APP_ID` / `CTP_AUTH_CODE` | `simnow_client_test` / `0000000000000000` | See-through authentication fields |
| `CTP_DRY_RUN` | `1` | When `1`, logs orders without sending to CTP |

## License

MIT License — see [LICENSE](LICENSE).
