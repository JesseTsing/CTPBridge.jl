"""
    CTPBridge

Standalone Julia wrapper over the C/C++ `ctp_bridge` shared library
(`ctp_abi_version == 1` + 46-field `ctp_depth_event`), supporting both
deterministic offline mock mode and live CTP / SimNow market data + trading.
"""
module CTPBridge

using Dates
using Libdl

export CTP_MD, CTP_TRADER
export CTP_CONNECTED, CTP_DISCONNECTED, CTP_LOGIN, CTP_SETTLEMENT, CTP_SUBSCRIPTION
export CTP_DEPTH, CTP_ORDER, CTP_TRADE, CTP_ERROR, CTP_INSTRUMENT, CTP_ACCOUNT
export CTP_POSITION, CTP_HEARTBEAT, CTP_ORDER_INSERT_RESPONSE, CTP_ORDER_CANCEL_RESPONSE, CTP_AUTHENTICATED
export CTP_QUERY_INSTRUMENT, CTP_QUERY_ACCOUNT, CTP_QUERY_POSITION, CTP_QUERY_ORDER, CTP_QUERY_TRADE
export CTP_BUY, CTP_SELL, CTP_OFFSET_OPEN, CTP_OFFSET_CLOSE, CTP_OFFSET_CLOSE_TODAY, CTP_OFFSET_CLOSE_YESTERDAY
export CTPRawEvent, CTPDepthEvent, CTPOrderReq, CTPCancelReq
export cbytes, cstr, decode_gbk, sanitize_price, default_bridge_path
export MdClient, TraderClient
export connect!, wait_ready!, subscribe!, unsubscribe!, has_full_depth
export poll_event!, poll_depth!, poll_events!, mock_push!, mock_push_depth!
export query_account!, query_positions!, query_orders!, query_trades!
export insert_order!, cancel_order!, md_status, trader_status

const CTP_MD = Int32(1)
const CTP_TRADER = Int32(2)

const CTP_CONNECTED = Int32(1)
const CTP_DISCONNECTED = Int32(2)
const CTP_LOGIN = Int32(3)
const CTP_SETTLEMENT = Int32(4)
const CTP_SUBSCRIPTION = Int32(5)
const CTP_DEPTH = Int32(6)
const CTP_ORDER = Int32(7)
const CTP_TRADE = Int32(8)
const CTP_ERROR = Int32(9)
const CTP_INSTRUMENT = Int32(10)
const CTP_ACCOUNT = Int32(11)
const CTP_POSITION = Int32(12)
const CTP_HEARTBEAT = Int32(13)
const CTP_ORDER_INSERT_RESPONSE = Int32(14)
const CTP_ORDER_CANCEL_RESPONSE = Int32(15)
const CTP_AUTHENTICATED = Int32(16)

const CTP_QUERY_INSTRUMENT = Int32(1)
const CTP_QUERY_ACCOUNT = Int32(2)
const CTP_QUERY_POSITION = Int32(3)
const CTP_QUERY_ORDER = Int32(4)
const CTP_QUERY_TRADE = Int32(5)

const CTP_BUY = Int32('0')
const CTP_SELL = Int32('1')
const CTP_OFFSET_OPEN = Int32('0')
const CTP_OFFSET_CLOSE = Int32('1')
const CTP_OFFSET_CLOSE_TODAY = Int32('3')
const CTP_OFFSET_CLOSE_YESTERDAY = Int32('4')

zbytes(::Val{N}) where N = ntuple(_ -> UInt8(0), N)

function cbytes(text::AbstractString, ::Val{N}) where N
    occursin('\0', text) && throw(ArgumentError("embedded NUL in CTP string"))
    b = codeunits(text)
    length(b) < N || throw(ArgumentError("CTP string exceeds $(N - 1) bytes"))
    ntuple(i -> i <= length(b) ? b[i] : UInt8(0), N)
end

"""
    decode_gbk(raw::AbstractVector{UInt8}) -> String

Decode a NUL-terminated CTP byte buffer (UTF-8 or GBK/GB18030 Chinese
`ErrorMsg` / `StatusMsg`) into a valid UTF-8 `String` on Windows, Linux, and macOS.
"""
function decode_gbk(raw::AbstractVector{UInt8})
    n = 0
    for b in raw
        b == 0x00 && break
        n += 1
    end
    n == 0 && return ""
    bytes = Vector{UInt8}(raw[1:n])
    isvalid(String, bytes) && return String(bytes)

    if Sys.iswindows()
        try
            nwide = ccall((:MultiByteToWideChar, "kernel32"), stdcall, Cint,
                          (UInt32, UInt32, Ptr{UInt8}, Cint, Ptr{UInt16}, Cint),
                          UInt32(936), UInt32(0), bytes, Cint(n), C_NULL, Cint(0))
            if nwide > 0
                wbuf = Vector{UInt16}(undef, Int(nwide))
                got = ccall((:MultiByteToWideChar, "kernel32"), stdcall, Cint,
                            (UInt32, UInt32, Ptr{UInt8}, Cint, Ptr{UInt16}, Cint),
                            UInt32(936), UInt32(0), bytes, Cint(n), wbuf, nwide)
                if got > 0
                    return transcode(String, wbuf[1:Int(got)])
                end
            end
        catch
        end
    elseif Sys.isunix()
        for src_enc in ("GB18030", "GBK")
            try
                cd = @static if Sys.isapple()
                    ccall((:iconv_open, "libiconv"), Ptr{Cvoid}, (Cstring, Cstring), "UTF-8//IGNORE", src_enc)
                else
                    ccall(:iconv_open, Ptr{Cvoid}, (Cstring, Cstring), "UTF-8//IGNORE", src_enc)
                end
                if cd != Ptr{Cvoid}(-1) && cd != C_NULL
                    try
                        out = Vector{UInt8}(undef, 4 * n + 8)
                        inptr = Ref{Ptr{UInt8}}(pointer(bytes))
                        inleft = Ref{Csize_t}(Csize_t(n))
                        outptr = Ref{Ptr{UInt8}}(pointer(out))
                        outleft = Ref{Csize_t}(Csize_t(length(out)))
                        GC.@preserve bytes out begin
                            @static if Sys.isapple()
                                ccall((:iconv, "libiconv"), Csize_t,
                                      (Ptr{Cvoid}, Ptr{Ptr{UInt8}}, Ptr{Csize_t}, Ptr{Ptr{UInt8}}, Ptr{Csize_t}),
                                      cd, inptr, inleft, outptr, outleft)
                            else
                                ccall(:iconv, Csize_t,
                                      (Ptr{Cvoid}, Ptr{Ptr{UInt8}}, Ptr{Csize_t}, Ptr{Ptr{UInt8}}, Ptr{Csize_t}),
                                      cd, inptr, inleft, outptr, outleft)
                            end
                        end
                        written = length(out) - Int(outleft[])
                        if written > 0
                            s = String(out[1:written])
                            isvalid(String, s) && return s
                        end
                    finally
                        @static if Sys.isapple()
                            ccall((:iconv_close, "libiconv"), Cint, (Ptr{Cvoid},), cd)
                        else
                            ccall(:iconv_close, Cint, (Ptr{Cvoid},), cd)
                        end
                    end
                end
            catch
            end
        end
    end
    return String(map(b -> b < 0x80 ? Char(b) : '?', bytes))
end

decode_gbk(bytes::NTuple{N,UInt8}) where N = decode_gbk(UInt8[bytes[i] for i in 1:N])

function cstr(bytes::NTuple{N,UInt8}) where N
    return decode_gbk(bytes)
end

sanitize_price(x::Real) = (isfinite(x) && abs(x) < 1e100) ? Float64(x) : NaN

# Exact C struct layout mirroring include/ctp_bridge.h `ctp_event` (688 bytes).
Base.@kwdef struct CTPRawEvent
    type::Int32 = 0
    source::Int32 = 0
    request_id::Int32 = 0
    is_last::Int32 = 0
    error_id::Int32 = 0
    front_id::Int32 = 0
    session_id::Int32 = 0
    millisec::Int32 = 0
    volume::Int32 = 0
    bid_volume::Int32 = 0
    ask_volume::Int32 = 0
    volume_traded::Int32 = 0
    volume_remaining::Int32 = 0
    position::Int32 = 0
    today_position::Int32 = 0
    yd_position::Int32 = 0
    volume_multiple::Int32 = 0
    direction::Int32 = 0
    offset::Int32 = 0
    order_status::Int32 = 0
    position_date::Int32 = 0
    hedge_flag::Int32 = 0
    reserved0::Int32 = 0
    reserved1::Int32 = 0
    last_price::Float64 = 0.0
    bid_price::Float64 = 0.0
    ask_price::Float64 = 0.0
    limit_price::Float64 = 0.0
    trade_price::Float64 = 0.0
    turnover::Float64 = 0.0
    open_interest::Float64 = 0.0
    balance::Float64 = 0.0
    available::Float64 = 0.0
    margin::Float64 = 0.0
    price_tick::Float64 = 0.0
    upper_limit::Float64 = 0.0
    lower_limit::Float64 = 0.0
    pre_close::Float64 = 0.0
    commission::Float64 = 0.0
    position_profit::Float64 = 0.0
    instrument::NTuple{64,UInt8} = zbytes(Val(64))
    exchange::NTuple{16,UInt8} = zbytes(Val(16))
    trading_day::NTuple{16,UInt8} = zbytes(Val(16))
    update_time::NTuple{16,UInt8} = zbytes(Val(16))
    order_ref::NTuple{32,UInt8} = zbytes(Val(32))
    order_sys_id::NTuple{32,UInt8} = zbytes(Val(32))
    trade_id::NTuple{32,UInt8} = zbytes(Val(32))
    message::NTuple{256,UInt8} = zbytes(Val(256))
end

# Exact C struct layout mirroring include/ctp_bridge.h `ctp_depth_event` (520 bytes).
Base.@kwdef struct CTPDepthEvent
    update_millisec::Int32 = 0
    volume::Int32 = 0
    bid_volume1::Int32 = 0
    ask_volume1::Int32 = 0
    bid_volume2::Int32 = 0
    ask_volume2::Int32 = 0
    bid_volume3::Int32 = 0
    ask_volume3::Int32 = 0
    bid_volume4::Int32 = 0
    ask_volume4::Int32 = 0
    bid_volume5::Int32 = 0
    ask_volume5::Int32 = 0
    reserved0::Int32 = 0
    reserved1::Int32 = 0
    last_price::Float64 = NaN
    pre_settlement_price::Float64 = NaN
    pre_close_price::Float64 = NaN
    pre_open_interest::Float64 = NaN
    open_price::Float64 = NaN
    highest_price::Float64 = NaN
    lowest_price::Float64 = NaN
    turnover::Float64 = NaN
    open_interest::Float64 = NaN
    close_price::Float64 = NaN
    settlement_price::Float64 = NaN
    upper_limit_price::Float64 = NaN
    lower_limit_price::Float64 = NaN
    pre_delta::Float64 = NaN
    curr_delta::Float64 = NaN
    average_price::Float64 = NaN
    banding_upper_price::Float64 = NaN
    banding_lower_price::Float64 = NaN
    bid_price1::Float64 = NaN
    ask_price1::Float64 = NaN
    bid_price2::Float64 = NaN
    ask_price2::Float64 = NaN
    bid_price3::Float64 = NaN
    ask_price3::Float64 = NaN
    bid_price4::Float64 = NaN
    ask_price4::Float64 = NaN
    bid_price5::Float64 = NaN
    ask_price5::Float64 = NaN
    instrument::NTuple{88,UInt8} = zbytes(Val(88))
    exchange_id::NTuple{16,UInt8} = zbytes(Val(16))
    exchange_inst_id::NTuple{88,UInt8} = zbytes(Val(88))
    trading_day::NTuple{16,UInt8} = zbytes(Val(16))
    action_day::NTuple{16,UInt8} = zbytes(Val(16))
    update_time::NTuple{16,UInt8} = zbytes(Val(16))
end

# Exact C struct layout mirroring include/ctp_bridge.h `ctp_order` (152 bytes).
Base.@kwdef struct CTPOrderReq
    request_id::Int32 = 0
    volume::Int32 = 0
    direction::Int32 = 0
    offset::Int32 = 0
    time_condition::Int32 = 0
    volume_condition::Int32 = 0
    reserved0::Int32 = 0
    reserved1::Int32 = 0
    price::Float64 = 0.0
    instrument::NTuple{64,UInt8} = zbytes(Val(64))
    exchange::NTuple{16,UInt8} = zbytes(Val(16))
    order_ref::NTuple{32,UInt8} = zbytes(Val(32))
end

# Exact C struct layout mirroring include/ctp_bridge.h `ctp_cancel` (160 bytes).
Base.@kwdef struct CTPCancelReq
    request_id::Int32 = 0
    front_id::Int32 = 0
    session_id::Int32 = 0
    action_ref::Int32 = 0
    instrument::NTuple{64,UInt8} = zbytes(Val(64))
    exchange::NTuple{16,UInt8} = zbytes(Val(16))
    order_ref::NTuple{32,UInt8} = zbytes(Val(32))
    order_sys_id::NTuple{32,UInt8} = zbytes(Val(32))
end

function default_bridge_path()
    for envk in ("CTP_BRIDGE_PATH", "DDBJL_CTP_BRIDGE", "LIBSTRATEGY_CTP_BRIDGE")
        v = get(ENV, envk, "")
        !isempty(v) && isfile(v) && return v
    end
    names = Sys.iswindows() ? ("ctp_bridge.dll", "libctp_bridge.dll") :
            Sys.isapple() ? ("libctp_bridge.dylib",) : ("libctp_bridge.so",)
    pkg_root = normpath(joinpath(@__DIR__, ".."))
    for sub in ("build", "build/Release", "native/build"), nm in names
        p = joinpath(pkg_root, sub, nm)
        isfile(p) && return p
    end
    error("CTP bridge shared library not found; build CMake project into build/ or set CTP_BRIDGE_PATH")
end

function _last_error(lib::Ptr{Cvoid}, handle::Ptr{Cvoid})
    b = zeros(UInt8, 1024)
    ccall(Libdl.dlsym(lib, :ctp_last_error), Int32, (Ptr{Cvoid}, Ptr{UInt8}, UInt32), handle, b, length(b))
    idx = findfirst(iszero, b)
    return String(b[1:(idx === nothing ? length(b) : idx - 1)])
end

function _open_bridge(library::AbstractString, mock::Bool, flow_path::AbstractString)
    path = isempty(library) ? default_bridge_path() : String(library)
    lib = Libdl.dlopen(path)
    handle = C_NULL
    try
        ccall(Libdl.dlsym(lib, :ctp_abi_version), UInt32, ()) == 1 ||
            error("unsupported CTP bridge ABI version")
        sizeof(CTPRawEvent) == 688 || error("CTPRawEvent size mismatch")
        ccall(Libdl.dlsym(lib, :ctp_event_size), UInt32, ()) == sizeof(CTPRawEvent) ||
            error("native CTPRawEvent size mismatch")
        mock || mkpath(flow_path)
        flow = abspath(flow_path) * (Sys.iswindows() ? "\\" : "/")
        handle = ccall(Libdl.dlsym(lib, :ctp_create), Ptr{Cvoid}, (Int32, Cstring), mock, flow)
        handle == C_NULL && error("ctp_create failed")
        return (lib, handle)
    catch
        handle != C_NULL && ccall(Libdl.dlsym(lib, :ctp_destroy), Cvoid, (Ptr{Cvoid},), handle)
        Libdl.dlclose(lib)
        rethrow()
    end
end

# ------------------------------------------------------------------ MdClient

mutable struct MdClient
    library::Ptr{Cvoid}
    handle::Ptr{Cvoid}
    lock::ReentrantLock
    mock::Bool
    full_depth::Bool
    front::String
    broker::String
    user::String
    password::String
    instruments::Vector{String}
    connected::Bool
    logged_in::Bool
    request_id::Int32
    last_error::String
end

function MdClient(; front::AbstractString="", broker::AbstractString="9999",
                  user::AbstractString="000000", password::AbstractString="000000",
                  instruments::AbstractVector{<:AbstractString}=String[],
                  library::AbstractString="", mock::Bool=false,
                  full_depth::Bool=true, flow_path::AbstractString=mktempdir())
    lib, handle = _open_bridge(library, mock, flow_path)
    try
        if full_depth
            sym_sz = Libdl.dlsym(lib, :ctp_depth_event_size; throw_error=false)
            sym_en = Libdl.dlsym(lib, :ctp_set_full_depth; throw_error=false)
            sym_pl = Libdl.dlsym(lib, :ctp_poll_depth; throw_error=false)
            (sym_sz !== nothing && sym_en !== nothing && sym_pl !== nothing) ||
                error("CTP bridge library does not export full-depth 46-field API")
            sizeof(CTPDepthEvent) == 520 || error("CTPDepthEvent size mismatch")
            ccall(sym_sz, UInt32, ()) == sizeof(CTPDepthEvent) ||
                error("native CTPDepthEvent size mismatch")
            rc = ccall(sym_en, Int32, (Ptr{Cvoid}, Int32), handle, Int32(1))
            rc >= 0 || error("ctp_set_full_depth failed: " * _last_error(lib, handle))
        end
        m = MdClient(
            lib, handle, ReentrantLock(), mock, full_depth,
            String(front), String(broker), String(user), String(password),
            String.(collect(instruments)), false, false, Int32(0), "",
        )
        finalizer(close, m)
        return m
    catch
        ccall(Libdl.dlsym(lib, :ctp_destroy), Cvoid, (Ptr{Cvoid},), handle)
        Libdl.dlclose(lib)
        rethrow()
    end
end

function _locked(fn, c)
    lock(c.lock) do
        c.handle == C_NULL && throw(ArgumentError("CTP client is closed"))
        GC.@preserve c begin
            fn()
        end
    end
end

function Base.close(m::MdClient)
    lock(m.lock) do
        if m.handle != C_NULL
            ccall(Libdl.dlsym(m.library, :ctp_destroy), Cvoid, (Ptr{Cvoid},), m.handle)
            m.handle = C_NULL
            Libdl.dlclose(m.library)
            m.library = C_NULL
            m.connected = false
            m.logged_in = false
            m.password = ""
        end
    end
    return nothing
end

has_full_depth(m::MdClient) =
    m.handle != C_NULL && Libdl.dlsym(m.library, :ctp_poll_depth; throw_error=false) !== nothing

function connect!(m::MdClient)
    isempty(m.front) && throw(ArgumentError("CTP MD front address is required"))
    _locked(m) do
        rc = ccall(Libdl.dlsym(m.library, :ctp_connect), Int32,
                   (Ptr{Cvoid}, Int32, Cstring), m.handle, CTP_MD, m.front)
        rc >= 0 || error("ctp_connect(MD) failed: " * _last_error(m.library, m.handle))
    end
    return m
end

function _md_sub!(m::MdClient, instruments::AbstractVector{<:AbstractString}, unsub::Bool)
    strs = String.(collect(instruments))
    isempty(strs) && return m
    _locked(m) do
        GC.@preserve strs begin
            ptrs = Ptr{UInt8}[pointer(s) for s in strs]
            rc = ccall(Libdl.dlsym(m.library, :ctp_subscribe), Int32,
                       (Ptr{Cvoid}, Ptr{Ptr{UInt8}}, Int32, Int32),
                       m.handle, ptrs, length(ptrs), Int32(unsub))
            rc >= 0 || error("ctp_subscribe failed: " * _last_error(m.library, m.handle))
        end
    end
    return m
end

function subscribe!(m::MdClient, instruments::AbstractVector{<:AbstractString})
    for s in instruments
        ss = String(s)
        ss in m.instruments || push!(m.instruments, ss)
    end
    m.logged_in && _md_sub!(m, instruments, false)
    return m
end

function unsubscribe!(m::MdClient, instruments::AbstractVector{<:AbstractString})
    rm_set = Set(String.(instruments))
    filter!(x -> !(x in rm_set), m.instruments)
    m.logged_in && _md_sub!(m, instruments, true)
    return m
end

function poll_event!(m::MdClient; timeout_ms::Integer=0)
    ev = _locked(m) do
        buf = Ref(CTPRawEvent())
        rc = ccall(Libdl.dlsym(m.library, :ctp_poll), Int32,
                   (Ptr{Cvoid}, Ref{CTPRawEvent}, UInt32, Int32),
                   m.handle, buf, sizeof(CTPRawEvent), Int32(timeout_ms))
        rc >= 0 || error("ctp_poll(MD) failed: " * _last_error(m.library, m.handle))
        return rc == 0 ? nothing : buf[]
    end
    ev === nothing && return nothing
    if ev.type == CTP_CONNECTED && ev.source == CTP_MD
        m.connected = true
        m.request_id += Int32(1)
        _locked(m) do
            rc = ccall(Libdl.dlsym(m.library, :ctp_login), Int32,
                       (Ptr{Cvoid}, Int32, Cstring, Cstring, Cstring, Int32),
                       m.handle, CTP_MD, m.broker, m.user, m.password, m.request_id)
            rc >= 0 || error("ctp_login(MD) failed: " * _last_error(m.library, m.handle))
        end
    elseif ev.type == CTP_DISCONNECTED && ev.source == CTP_MD
        m.connected = false
        m.logged_in = false
    elseif ev.type == CTP_LOGIN && ev.source == CTP_MD
        if ev.error_id != 0
            m.last_error = "MD login error $(ev.error_id): " * cstr(ev.message)
            error(m.last_error)
        end
        m.logged_in = true
        isempty(m.instruments) || _md_sub!(m, m.instruments, false)
    elseif ev.type == CTP_ERROR && ev.error_id != 0
        m.last_error = "MD error $(ev.error_id): " * cstr(ev.message)
    elseif ev.type == CTP_SUBSCRIPTION && ev.error_id != 0
        m.last_error = "subscribe error $(ev.error_id): " * cstr(ev.message)
    end
    return ev
end

function wait_ready!(m::MdClient; timeout::Real=15.0)
    deadline = time() + timeout
    while !m.logged_in
        time() < deadline || error("timed out waiting for CTP MD login")
        ev = poll_event!(m)
        ev === nothing && sleep(0.002)
    end
    return m
end

function poll_depth!(m::MdClient; timeout_ms::Integer=0)
    m.full_depth || error("poll_depth! requires full_depth=true")
    # Drain any pending lifecycle events first
    while poll_event!(m) !== nothing
    end
    return _locked(m) do
        buf = Ref(CTPDepthEvent())
        rc = ccall(Libdl.dlsym(m.library, :ctp_poll_depth), Int32,
                   (Ptr{Cvoid}, Ref{CTPDepthEvent}, UInt32, Int32),
                   m.handle, buf, sizeof(CTPDepthEvent), Int32(timeout_ms))
        rc >= 0 || error("ctp_poll_depth failed: " * _last_error(m.library, m.handle))
        return rc == 0 ? nothing : buf[]
    end
end

function mock_push!(m::MdClient, ev::CTPRawEvent)
    m.mock || throw(ArgumentError("mock_push! requires mock=true"))
    _locked(m) do
        rc = ccall(Libdl.dlsym(m.library, :ctp_mock_push), Int32,
                   (Ptr{Cvoid}, Ref{CTPRawEvent}, UInt32), m.handle, ev, sizeof(CTPRawEvent))
        rc >= 0 || error("ctp_mock_push failed: " * _last_error(m.library, m.handle))
    end
    return m
end

function mock_push_depth!(m::MdClient, ev::CTPDepthEvent)
    m.mock || throw(ArgumentError("mock_push_depth! requires mock=true"))
    _locked(m) do
        rc = ccall(Libdl.dlsym(m.library, :ctp_mock_push_depth), Int32,
                   (Ptr{Cvoid}, Ref{CTPDepthEvent}, UInt32), m.handle, ev, sizeof(CTPDepthEvent))
        rc >= 0 || error("ctp_mock_push_depth failed: " * _last_error(m.library, m.handle))
    end
    return m
end

md_status(m::MdClient) = Dict{String,Any}(
    "mock" => m.mock, "full_depth" => m.full_depth, "open" => m.handle != C_NULL,
    "connected" => m.connected, "logged_in" => m.logged_in,
    "instruments" => copy(m.instruments), "last_error" => m.last_error,
)

# ---------------------------------------------------------------- TraderClient

mutable struct TraderClient
    library::Ptr{Cvoid}
    handle::Ptr{Cvoid}
    lock::ReentrantLock
    mock::Bool
    dry_run::Bool
    front::String
    broker::String
    user::String
    password::String
    app_id::String
    auth_code::String
    connected::Bool
    authenticated::Bool
    logged_in::Bool
    settlement_confirmed::Bool
    front_id::Int32
    session_id::Int32
    request_id::Int32
    order_ref_seq::Int64
    action_ref_seq::Int32
    last_error::String
    account::Dict{String,Float64}
    raw_positions::Vector{CTPRawEvent}
    orders::Dict{String,CTPRawEvent}
    trades::Vector{CTPRawEvent}
    dry_run_log::Vector{Dict{String,Any}}
    query_done::Dict{Int32,Bool}
end

function TraderClient(; front::AbstractString="", broker::AbstractString="",
                      user::AbstractString="", password::AbstractString="",
                      app_id::AbstractString="", auth_code::AbstractString="",
                      library::AbstractString="", mock::Bool=false,
                      dry_run::Bool=false, flow_path::AbstractString=mktempdir())
    lib, handle = _open_bridge(library, mock, flow_path)
    try
        sizeof(CTPOrderReq) == 152 || error("CTPOrderReq size mismatch")
        ccall(Libdl.dlsym(lib, :ctp_order_size), UInt32, ()) == sizeof(CTPOrderReq) ||
            error("native CTPOrderReq size mismatch")
        sizeof(CTPCancelReq) == 160 || error("CTPCancelReq size mismatch")
        ccall(Libdl.dlsym(lib, :ctp_cancel_size), UInt32, ()) == sizeof(CTPCancelReq) ||
            error("native CTPCancelReq size mismatch")
        t = TraderClient(
            lib, handle, ReentrantLock(), mock, dry_run,
            String(front), String(broker), String(user), String(password),
            String(app_id), String(auth_code),
            false, false, false, false,
            Int32(0), Int32(0), Int32(0), Int64(0), Int32(0), "",
            Dict{String,Float64}(), CTPRawEvent[], Dict{String,CTPRawEvent}(),
            CTPRawEvent[], Dict{String,Any}[], Dict{Int32,Bool}(),
        )
        finalizer(close, t)
        return t
    catch
        ccall(Libdl.dlsym(lib, :ctp_destroy), Cvoid, (Ptr{Cvoid},), handle)
        Libdl.dlclose(lib)
        rethrow()
    end
end

function Base.close(t::TraderClient)
    lock(t.lock) do
        if t.handle != C_NULL
            ccall(Libdl.dlsym(t.library, :ctp_destroy), Cvoid, (Ptr{Cvoid},), t.handle)
            t.handle = C_NULL
            Libdl.dlclose(t.library)
            t.library = C_NULL
            t.connected = false
            t.authenticated = false
            t.logged_in = false
            t.settlement_confirmed = false
            t.password = ""
        end
    end
    return nothing
end

_next_req!(t::TraderClient) = (t.request_id += Int32(1); t.request_id)

function connect!(t::TraderClient)
    isempty(t.front) && throw(ArgumentError("CTP Trader front address is required"))
    _locked(t) do
        rc = ccall(Libdl.dlsym(t.library, :ctp_connect), Int32,
                   (Ptr{Cvoid}, Int32, Cstring), t.handle, CTP_TRADER, t.front)
        rc >= 0 || error("ctp_connect(TRADER) failed: " * _last_error(t.library, t.handle))
    end
    return t
end

function _tr_auth!(t::TraderClient)
    _locked(t) do
        rc = ccall(Libdl.dlsym(t.library, :ctp_authenticate), Int32,
                   (Ptr{Cvoid}, Cstring, Cstring, Cstring, Cstring, Int32),
                   t.handle, t.broker, t.user, t.app_id, t.auth_code, _next_req!(t))
        rc >= 0 || error("ctp_authenticate failed: " * _last_error(t.library, t.handle))
    end
end

function _tr_login!(t::TraderClient)
    _locked(t) do
        rc = ccall(Libdl.dlsym(t.library, :ctp_login), Int32,
                   (Ptr{Cvoid}, Int32, Cstring, Cstring, Cstring, Int32),
                   t.handle, CTP_TRADER, t.broker, t.user, t.password, _next_req!(t))
        rc >= 0 || error("ctp_login(TRADER) failed: " * _last_error(t.library, t.handle))
    end
end

function _tr_settlement_confirm!(t::TraderClient)
    _locked(t) do
        rc = ccall(Libdl.dlsym(t.library, :ctp_settlement_confirm), Int32,
                   (Ptr{Cvoid}, Int32), t.handle, _next_req!(t))
        rc >= 0 || error("ctp_settlement_confirm failed: " * _last_error(t.library, t.handle))
    end
end

function poll_event!(t::TraderClient; timeout_ms::Integer=0)
    ev = _locked(t) do
        buf = Ref(CTPRawEvent())
        rc = ccall(Libdl.dlsym(t.library, :ctp_poll), Int32,
                   (Ptr{Cvoid}, Ref{CTPRawEvent}, UInt32, Int32),
                   t.handle, buf, sizeof(CTPRawEvent), Int32(timeout_ms))
        rc >= 0 || error("ctp_poll(TRADER) failed: " * _last_error(t.library, t.handle))
        return rc == 0 ? nothing : buf[]
    end
    ev === nothing && return nothing
    if ev.type == CTP_CONNECTED && ev.source == CTP_TRADER
        t.connected = true
        if !t.mock && !isempty(t.app_id) && !isempty(t.auth_code)
            _tr_auth!(t)
        else
            _tr_login!(t)
        end
    elseif ev.type == CTP_DISCONNECTED && ev.source == CTP_TRADER
        t.connected = false
        t.authenticated = false
        t.logged_in = false
        t.settlement_confirmed = false
    elseif ev.type == CTP_AUTHENTICATED && ev.source == CTP_TRADER
        ev.error_id != 0 && (t.last_error = "auth error $(ev.error_id): " * cstr(ev.message); error(t.last_error))
        t.authenticated = true
        _tr_login!(t)
    elseif ev.type == CTP_LOGIN && ev.source == CTP_TRADER
        ev.error_id != 0 && (t.last_error = "login error $(ev.error_id): " * cstr(ev.message); error(t.last_error))
        t.logged_in = true
        t.front_id = ev.front_id
        t.session_id = ev.session_id
        parsed = tryparse(Int64, strip(cstr(ev.order_ref)))
        parsed !== nothing && parsed > t.order_ref_seq && (t.order_ref_seq = parsed)
        _tr_settlement_confirm!(t)
    elseif ev.type == CTP_SETTLEMENT && ev.source == CTP_TRADER
        ev.error_id != 0 && (t.last_error = "settlement error $(ev.error_id): " * cstr(ev.message); error(t.last_error))
        t.settlement_confirmed = true
    elseif ev.type == CTP_ACCOUNT
        if ev.error_id == 0
            t.account["balance"] = ev.balance
            t.account["available"] = ev.available
            t.account["margin"] = ev.margin
            t.account["commission"] = ev.commission
            t.account["position_profit"] = ev.position_profit
        else
            t.last_error = "account query error $(ev.error_id): " * cstr(ev.message)
        end
        ev.is_last != 0 && (t.query_done[ev.request_id] = true)
    elseif ev.type == CTP_POSITION
        ev.error_id == 0 ? (!isempty(cstr(ev.instrument)) && push!(t.raw_positions, ev)) :
                           (t.last_error = "position query error $(ev.error_id): " * cstr(ev.message))
        ev.is_last != 0 && (t.query_done[ev.request_id] = true)
    elseif ev.type == CTP_ORDER
        oref = cstr(ev.order_ref)
        !isempty(oref) && (t.orders[oref] = ev)
        ev.request_id != 0 && ev.is_last != 0 && (t.query_done[ev.request_id] = true)
    elseif ev.type == CTP_TRADE
        (!isempty(cstr(ev.trade_id)) || ev.reserved1 == 0) && push!(t.trades, ev)
        ev.request_id != 0 && ev.is_last != 0 && (t.query_done[ev.request_id] = true)
    elseif (ev.type == CTP_ORDER_INSERT_RESPONSE || ev.type == CTP_ORDER_CANCEL_RESPONSE || ev.type == CTP_ERROR) && ev.error_id != 0
        t.last_error = "trader error $(ev.error_id): " * cstr(ev.message)
    end
    return ev
end

function wait_ready!(t::TraderClient; timeout::Real=20.0)
    deadline = time() + timeout
    while !(t.logged_in && t.settlement_confirmed)
        time() < deadline || error("timed out waiting for CTP Trader login & settlement confirm")
        poll_event!(t) === nothing && sleep(0.005)
    end
    return t
end

function poll_events!(t::TraderClient; max_events::Int=256)
    out = CTPRawEvent[]
    for _ in 1:max_events
        ev = poll_event!(t)
        ev === nothing && break
        push!(out, ev)
    end
    return out
end

function _run_query!(t::TraderClient, kind::Int32, instrument::AbstractString=""; timeout::Real=10.0)
    rid = _locked(t) do
        id = _next_req!(t)
        t.query_done[id] = false
        rc = ccall(Libdl.dlsym(t.library, :ctp_query), Int32,
                   (Ptr{Cvoid}, Int32, Cstring, Int32), t.handle, kind, String(instrument), id)
        rc >= 0 || error("ctp_query failed: " * _last_error(t.library, t.handle))
        return id
    end
    deadline = time() + timeout
    while !get(t.query_done, rid, false)
        time() < deadline || error("timed out waiting for CTP query response (kind=$kind)")
        isempty(poll_events!(t)) && sleep(0.005)
    end
    return rid
end

query_account!(t::TraderClient; timeout::Real=10.0) = (_run_query!(t, CTP_QUERY_ACCOUNT, ""; timeout=timeout); copy(t.account))
query_positions!(t::TraderClient; instrument::AbstractString="", timeout::Real=10.0) = (empty!(t.raw_positions); _run_query!(t, CTP_QUERY_POSITION, instrument; timeout=timeout); copy(t.raw_positions))
query_orders!(t::TraderClient; instrument::AbstractString="", timeout::Real=10.0) = (_run_query!(t, CTP_QUERY_ORDER, instrument; timeout=timeout); copy(t.orders))
query_trades!(t::TraderClient; instrument::AbstractString="", timeout::Real=10.0) = (_run_query!(t, CTP_QUERY_TRADE, instrument; timeout=timeout); copy(t.trades))

function insert_order!(t::TraderClient; instrument::AbstractString, exchange::AbstractString="",
                       direction::Integer, offset::Integer, volume::Integer, price::Real,
                       time_condition::Integer=0, volume_condition::Integer=0)
    t.order_ref_seq += 1
    oref = string(t.order_ref_seq)
    rid = _next_req!(t)
    if t.dry_run
        push!(t.dry_run_log, Dict{String,Any}(
            "action" => "insert", "request_id" => rid, "order_ref" => oref,
            "instrument" => String(instrument), "exchange" => String(exchange),
            "direction" => Int(direction), "offset" => Int(offset),
            "volume" => Int(volume), "price" => Float64(price),
        ))
        return oref
    end
    req = CTPOrderReq(
        request_id=Int32(rid), volume=Int32(volume), direction=Int32(direction),
        offset=Int32(offset), time_condition=Int32(time_condition),
        volume_condition=Int32(volume_condition), price=Float64(price),
        instrument=cbytes(instrument, Val(64)), exchange=cbytes(exchange, Val(16)),
        order_ref=cbytes(oref, Val(32)),
    )
    _locked(t) do
        rc = ccall(Libdl.dlsym(t.library, :ctp_order_insert), Int32,
                   (Ptr{Cvoid}, Ref{CTPOrderReq}, UInt32), t.handle, req, sizeof(CTPOrderReq))
        rc >= 0 || error("ctp_order_insert failed: " * _last_error(t.library, t.handle))
    end
    return oref
end

function cancel_order!(t::TraderClient; instrument::AbstractString, exchange::AbstractString="",
                       order_ref::AbstractString="", order_sys_id::AbstractString="",
                       front_id::Integer=t.front_id, session_id::Integer=t.session_id)
    t.action_ref_seq += Int32(1)
    rid = _next_req!(t)
    if t.dry_run
        push!(t.dry_run_log, Dict{String,Any}(
            "action" => "cancel", "request_id" => rid, "instrument" => String(instrument),
            "exchange" => String(exchange), "order_ref" => String(order_ref),
            "order_sys_id" => String(order_sys_id),
        ))
        return rid
    end
    req = CTPCancelReq(
        request_id=Int32(rid), front_id=Int32(front_id), session_id=Int32(session_id),
        action_ref=t.action_ref_seq, instrument=cbytes(instrument, Val(64)),
        exchange=cbytes(exchange, Val(16)), order_ref=cbytes(order_ref, Val(32)),
        order_sys_id=cbytes(order_sys_id, Val(32)),
    )
    _locked(t) do
        rc = ccall(Libdl.dlsym(t.library, :ctp_order_cancel), Int32,
                   (Ptr{Cvoid}, Ref{CTPCancelReq}, UInt32), t.handle, req, sizeof(CTPCancelReq))
        rc >= 0 || error("ctp_order_cancel failed: " * _last_error(t.library, t.handle))
    end
    return rid
end

function mock_push!(t::TraderClient, ev::CTPRawEvent)
    t.mock || throw(ArgumentError("mock_push! requires mock=true"))
    _locked(t) do
        rc = ccall(Libdl.dlsym(t.library, :ctp_mock_push), Int32,
                   (Ptr{Cvoid}, Ref{CTPRawEvent}, UInt32), t.handle, ev, sizeof(CTPRawEvent))
        rc >= 0 || error("ctp_mock_push failed: " * _last_error(t.library, t.handle))
    end
    return t
end

trader_status(t::TraderClient) = Dict{String,Any}(
    "mock" => t.mock, "dry_run" => t.dry_run, "open" => t.handle != C_NULL,
    "connected" => t.connected, "authenticated" => t.authenticated,
    "logged_in" => t.logged_in, "settlement_confirmed" => t.settlement_confirmed,
    "front_id" => t.front_id, "session_id" => t.session_id,
    "orders_count" => length(t.orders), "trades_count" => length(t.trades),
    "dry_run_count" => length(t.dry_run_log), "last_error" => t.last_error,
)

end # module
