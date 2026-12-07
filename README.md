# CTPBridge.jl

[![CI](https://github.com/JesseTsing/CTPBridge.jl/actions/workflows/ci.yml/badge.svg)](https://github.com/JesseTsing/CTPBridge.jl/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

[English](#english) | [中文文档](#中文文档)

---

<a id="english"></a>

## English

A clean, standalone C/C++17 + Julia ABI bridge (`ctp_bridge`) for China Futures **CTP** (Comprehensive Transaction Platform, tested with CTP SE v6.7.11 and SimNow) on both **Linux x64** and **Windows x64**.

### Key Features

- **Zero-GC C ABI Boundary (`include/ctp_bridge.h`)**: No vendor C++ SDK types cross the FFI boundary. SDK callbacks copy events into a mutex-protected queue and never enter the Julia runtime or trigger Julia GC.
- **Full 46-Field Depth Market Data (`CTPDepthEvent`, 520 bytes)**: Exposes all valid fields of `CThostFtdcDepthMarketDataField` (OHLC, pre-settlement, open interest, average price, 5-level bid/ask, banding prices, `ActionDay`, `ExchangeInstID`), while preserving backwards-compatible ABI v1 (`CTPRawEvent`, 688 bytes).
- **Complete Trading Lifecycle (`TraderClient`)**: Supports see-through authentication (`ctp_authenticate`), login (`ctp_login`), settlement confirmation (`ctp_settlement_confirm`), account/position/order/trade queries, limit order insert & cancel, and `dry_run=true` safety mode.
- **Deterministic Offline Mock Mode (`mock=true`)**: Compile and run full unit tests and demos without any vendor SDK or network connection.
- **Zero External Julia Dependencies**: Depends only on Julia standard libraries (`Libdl`, `Dates`, `Test`).

### Repository Layout

```text
CTPBridge.jl/
├── .github/workflows/ci.yml # Linux & Windows CI
├── CMakeLists.txt           # C++17 shared library + CTest suite
├── Project.toml             # Standalone Julia package (stdlibs only)
├── include/
│   ├── ctp_bridge.h         # Public C ABI (ctp_event, ctp_depth_event, ctp_order, ctp_cancel)
│   └── ctp_vendor.h         # Windows MSVC adapter ABI
├── scripts/
│   ├── build-linux.sh       # Linux x64 build script (mock or CTP SDK)
│   └── build-windows.ps1    # Windows x64 build script (mock or MSVC + MinGW)
├── src/
│   ├── ctp_bridge.cpp       # C++17 bridge & Linux/mock SPI implementation
│   ├── ctp_vendor_msvc.cpp  # Windows MSVC vendor adapter (46-field parity)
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

> **Note**: Proprietary CTP SDK headers (`ThostFtdc*.h`) and vendor libraries (`thostmduserapi_se.*` / `thosttraderapi_se.*`) are **not** bundled in this repository. Point the build scripts or runtime env vars to your official CTP SDK.

### Using Prebuilt Release Binaries

Prebuilt binaries for **CTP SE v6.7.11** (excluding vendor SDK DLLs/SOs) are published under [GitHub Releases](https://github.com/JesseTsing/CTPBridge.jl/releases):

- **Windows x64** (`CTPBridge-v0.1.0-windows-x86_64-ctp6711.zip`):
  1. Place `ctp_bridge.dll` into `build/` (or set `CTP_BRIDGE_PATH` to its full path).
  2. Set `CTP_MD_DLL` and `CTP_TRADER_DLL` to your official CTP v6.7.11 Windows x64 DLLs.
- **Linux x64** (`CTPBridge-v0.1.0-linux-x86_64-ctp6711.tar.gz`):
  1. Place `libctp_bridge.so` into `build/` (or set `CTP_BRIDGE_PATH`).
  2. Create symlinks `libthostmduserapi_se.so` and `libthosttraderapi_se.so` in the same directory pointing to your official CTP v6.7.11 Linux x64 `.so` files.

### Building from Source

#### Linux x64 (CMake + GCC/Clang)

```bash
# Mock-only (no CTP SDK required)
bash scripts/build-linux.sh --mock

# Live CTP SDK (e.g. CTP SE v6.7.11)
bash scripts/build-linux.sh --sdk-dir /path/to/v6.7.11_api_traderapi_se_linux64
```

#### Windows x64 (MSVC Vendor Adapter + MinGW g++/clang++)

On Windows, the vendor C++ virtual-table boundary (`src/ctp_vendor_msvc.cpp`) is compiled with MSVC `cl.exe`, while the thread-safe queue & C ABI DLL (`build/ctp_bridge.dll`) is linked with MinGW `g++`/`clang++`:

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

When running live (`mock=false`) on Windows, set:

```powershell
$env:CTP_MD_DLL = "D:\path\to\thostmduserapi_se.dll"
$env:CTP_TRADER_DLL = "D:\path\to\thosttraderapi_se.dll"
```

### Running Julia Tests & Demos

```bash
# Unit tests
julia --project=. test/runtests.jl

# Market Data demo (offline mock vs live SimNow 46-field depth)
CTP_MOCK=1 julia --project=. examples/md_demo.jl
julia --project=. examples/md_demo.jl

# Trading demo (offline mock vs live SimNow, dry_run=1 by default)
CTP_MOCK=1 julia --project=. examples/trader_demo.jl
CTP_USER="your_simnow_id" CTP_PASSWORD="your_password" julia --project=. examples/trader_demo.jl

# Live SimNow 1-lot insert + immediate cancel test
CTP_USER="your_simnow_id" CTP_PASSWORD="your_password" \
CTP_DRY_RUN=0 CTP_TEST_INST="rb2705" CTP_TEST_EXCH="SHFE" CTP_TEST_PRICE="3030.0" \
  julia --project=. examples/trader_demo.jl
```

### Minimal Julia Example

```julia
using CTPBridge

md = MdClient(; front="tcp://182.254.243.31:30012", broker="9999",
              instruments=["rb2705"], full_depth=true)
connect!(md)
wait_ready!(md)
d = poll_depth!(md; timeout_ms=1000)
if d !== nothing
    println(cstr(d.instrument), " last=", sanitize_price(d.last_price),
            " open=", sanitize_price(d.open_price), " oi=", sanitize_price(d.open_interest))
end
close(md)
```

### Environment Variables

| Variable | Default | Description |
|---|---|---|
| `CTP_BRIDGE_PATH` | `<repo>/build/libctp_bridge.{so,dll}` | Explicit path to compiled bridge library |
| `CTP_MD_DLL` / `CTP_TRADER_DLL` | `""` | Windows x64 paths to official vendor `.dll` files |
| `CTP_MOCK` | `0` | Set `1` in demos for offline mock mode |
| `CTP_MD_FRONT` | `tcp://182.254.243.31:30012` | CTP MD front URI |
| `CTP_TRADER_FRONT` | `tcp://182.254.243.31:30002` | CTP Trader front URI |
| `CTP_BROKER` | `9999` | Broker ID |
| `CTP_USER` / `CTP_PASSWORD` | `""` | Account credentials (never commit to git) |
| `CTP_APP_ID` / `CTP_AUTH_CODE` | `simnow_client_test` / `0000000000000000` | See-through authentication fields |
| `CTP_DRY_RUN` | `1` | When `1`, logs orders without sending to CTP |

---

<a id="中文文档"></a>

## 中文文档

**CTPBridge.jl** 是一个轻量、跨平台、零第三方 Julia 包依赖的中国期货 **CTP（上期技术综合交易平台 / SimNow）** C/C++17 + Julia 接口库，已在 **Linux x64** 与 **Windows x64** 上通过 CTP SE v6.7.11 实盘行情与 SimNow 模拟交易验证。

### 核心特性

- **GC 安全隔离（纯 C ABI 边界 `include/ctp_bridge.h`）**：所有 CTP C++ SDK 虚表调用均隔离在 C/C++ 侧，SPI 回调线程只将结构体拷贝进互斥锁保护的异步队列，绝不进入 Julia 运行时或触发 Julia GC。
- **全量 46 字段深度行情（`CTPDepthEvent`，520 字节）**：完整透传 `CThostFtdcDepthMarketDataField` 的全部 46 个有效字段（开高低收、昨结、昨持仓、当日均价、五档买卖价量、上下带价、业务日期 `ActionDay`、交易所合约代码等），同时向后兼容精简 688 字节 `CTPRawEvent`。
- **完整交易生命周期（`TraderClient`）**：支持看穿式认证（`ctp_authenticate`）、登录（`ctp_login`）、结算单确认（`ctp_settlement_confirm`）、资金/持仓/委托/成交查询、限价报单与撤单，并内置 `dry_run=true` 安全模式。
- **离线 Mock 模式（`mock=true`）**：无需安装官方 CTP SDK、无需网络连接，即可直接编译并跑通完整 C++/Julia 单元测试与行情/交易 Demo。
- **零外部 Julia 包依赖**：仅使用 Julia 标准库（`Libdl`、`Dates`、`Test`）。

### 目录结构

```text
CTPBridge.jl/
├── .github/workflows/ci.yml # Linux 与 Windows 自动 CI
├── CMakeLists.txt           # C++17 动态库与 CTest 测试配置
├── Project.toml             # 独立 Julia 包配置（仅依赖标准库）
├── include/
│   ├── ctp_bridge.h         # 对外 C ABI（ctp_event, ctp_depth_event, ctp_order, ctp_cancel）
│   └── ctp_vendor.h         # Windows MSVC 适配器 C 接口
├── scripts/
│   ├── build-linux.sh       # Linux x64 一键编译脚本（支持 Mock 与实盘 SDK）
│   └── build-windows.ps1    # Windows x64 一键编译脚本（支持 Mock 与 MSVC + MinGW）
├── src/
│   ├── ctp_bridge.cpp       # C++17 桥接核心与 Linux/Mock SPI 实现
│   ├── ctp_vendor_msvc.cpp  # Windows MSVC 适配器（支持 46 字段全量深度行情）
│   └── CTPBridge.jl         # 独立 Julia 封装（MdClient, TraderClient）
├── tests/
│   ├── bridge_test.cpp      # C++ ABI 与线程队列单元测试
│   └── header_c_test.c      # 纯 C 头文件兼容性校验
├── test/
│   └── runtests.jl          # Julia 单元测试
└── examples/
    ├── md_demo.jl           # Julia 行情 Demo（支持 Mock 与 SimNow 实盘）
    └── trader_demo.jl       # Julia 交易 Demo（支持 Mock 与 SimNow 模拟交易）
```

> **注意**：由于上期技术 CTP SDK 的授权限制，本仓库**不包含**官方 `ThostFtdc*.h` 头文件及 `thostmduserapi_se.*` / `thosttraderapi_se.*` 动态库，请在本地编译或运行时指向你自行下载的官方 CTP SDK。

### 直接使用预编译 Release 二进制包

可在 [GitHub Releases](https://github.com/JesseTsing/CTPBridge.jl/releases) 直接下载针对 **CTP SE v6.7.11** 编译好的二进制包（不含官方厂商 DLL/SO）：

- **Windows x64**（`CTPBridge-v0.1.0-windows-x86_64-ctp6711.zip`）：
  1. 将 `ctp_bridge.dll` 放入 `CTPBridge.jl/build/` 目录（或设置环境变量 `CTP_BRIDGE_PATH` 指向该 DLL）。
  2. 设置环境变量 `CTP_MD_DLL` 和 `CTP_TRADER_DLL` 指向官方 CTP v6.7.11 Windows x64 的 `thostmduserapi_se.dll` 和 `thosttraderapi_se.dll`。
- **Linux x64**（`CTPBridge-v0.1.0-linux-x86_64-ctp6711.tar.gz`）：
  1. 将 `libctp_bridge.so` 放入 `CTPBridge.jl/build/` 目录（或设置 `CTP_BRIDGE_PATH`）。
  2. 在 `libctp_bridge.so` 同级目录建立指向官方 CTP v6.7.11 Linux x64 `.so` 的软链接：
     ```bash
     ln -sf /path/to/thostmduserapi_se.so libthostmduserapi_se.so
     ln -sf /path/to/thosttraderapi_se.so libthosttraderapi_se.so
     ```

### 从源码编译

#### Linux x64（CMake + GCC/Clang）

```bash
# 1. 仅编译 Mock 版本（无需 CTP SDK）
bash scripts/build-linux.sh --mock

# 2. 链接官方 CTP SE v6.7.11 Linux SDK 编译实盘版本（自动建立软链并配置 $ORIGIN RPATH）
bash scripts/build-linux.sh --sdk-dir /path/to/v6.7.11_api_traderapi_se_linux64
```

#### Windows x64（MSVC 适配器 + MinGW g++/clang++）

Windows 平台通过 `cl.exe` 编译与 CTP C++ 虚表对接的 `src/ctp_vendor_msvc.cpp`，再由 MinGW `g++`/`clang++` 链接生成与 Julia ABI 完全兼容的 `build/ctp_bridge.dll`：

```powershell
# 1. 仅编译 Mock 版本（无需 CTP SDK）
pwsh -File scripts/build-windows.ps1 -MockOnly

# 2. 链接官方 CTP SE v6.7.11 Windows x64 SDK 编译实盘版本
pwsh -File scripts/build-windows.ps1 `
  -SdkRoot "D:\path\to\20250617_traderapi64_se_windows" `
  -Flavor CTP `
  -Compiler "C:\path\to\cl.exe" `
  -QueueCompiler "C:\path\to\clang++.exe"
```

在 Windows 上运行实盘（`mock=false`）前，需指定官方行情与交易 DLL 路径：

```powershell
$env:CTP_MD_DLL = "D:\path\to\thostmduserapi_se.dll"
$env:CTP_TRADER_DLL = "D:\path\to\thosttraderapi_se.dll"
```

### 运行 Julia 测试与 Demo

```bash
# 运行 Julia 单元测试（ABI 字节大小校验、46 字段行情、交易报撤单、dry_run）
julia --project=. test/runtests.jl

# 运行行情 Demo：离线 Mock 模式 / 直连 SimNow 实盘 46 字段行情
CTP_MOCK=1 julia --project=. examples/md_demo.jl
julia --project=. examples/md_demo.jl

# 运行交易 Demo：离线 Mock 模式 / SimNow 登录查资金持仓（默认 CTP_DRY_RUN=1 不发真实委托）
CTP_MOCK=1 julia --project=. examples/trader_demo.jl
CTP_USER="你的SimNow账号" CTP_PASSWORD="你的密码" julia --project=. examples/trader_demo.jl

# SimNow 实盘 1 手报单 + 立即撤单测试（请仅在模拟环境使用）
CTP_USER="你的SimNow账号" CTP_PASSWORD="你的密码" \
CTP_DRY_RUN=0 CTP_TEST_INST="rb2705" CTP_TEST_EXCH="SHFE" CTP_TEST_PRICE="3030.0" \
  julia --project=. examples/trader_demo.jl
```

### Julia 最小使用示例

```julia
using CTPBridge

md = MdClient(; front="tcp://182.254.243.31:30012", broker="9999",
              instruments=["rb2705"], full_depth=true)
connect!(md)
wait_ready!(md)
d = poll_depth!(md; timeout_ms=1000)
if d !== nothing
    println(cstr(d.instrument), " 最新价=", sanitize_price(d.last_price),
            " 开盘=", sanitize_price(d.open_price), " 持仓=", sanitize_price(d.open_interest))
end
close(md)
```

### 环境变量说明

| 环境变量 | 默认值 | 说明 |
|---|---|---|
| `CTP_BRIDGE_PATH` | `<repo>/build/libctp_bridge.{so,dll}` | 显式指定编译好的桥接动态库路径 |
| `CTP_MD_DLL` / `CTP_TRADER_DLL` | `""` | Windows 下官方 `thostmduserapi_se.dll` / `thosttraderapi_se.dll` 路径 |
| `CTP_MOCK` | `0` | Demo 中设为 `1` 则启用离线 Mock 模式 |
| `CTP_MD_FRONT` | `tcp://182.254.243.31:30012` | CTP 行情前置地址 |
| `CTP_TRADER_FRONT` | `tcp://182.254.243.31:30002` | CTP 交易前置地址 |
| `CTP_BROKER` | `9999` | 经纪商代码 |
| `CTP_USER` / `CTP_PASSWORD` | `""` | 交易账号与密码（切勿提交至代码仓库） |
| `CTP_APP_ID` / `CTP_AUTH_CODE` | `simnow_client_test` / `0000000000000000` | 看穿式监管认证 AppID 与 AuthCode |
| `CTP_DRY_RUN` | `1` | 为 `1` 时仅记录委托日志，不向 CTP 发送真实报单 |

## License / 开源协议

MIT License — see [LICENSE](LICENSE).

> **Disclaimer / 免责声明**：This software is provided for research, simulation, and educational purposes. Verify all risk controls and order routing thoroughly in SimNow before connecting to any production brokerage account. 本项目仅供量化研究与模拟测试使用，接入实盘资金账户前请务必充分验证风控与委托逻辑。
