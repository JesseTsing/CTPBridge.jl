# Julia Market Data Demo (supports offline mock or live SimNow / broker MD).
#
# Usage:
#   # Offline deterministic mock demo:
#   CTP_MOCK=1 julia --project=. examples/md_demo.jl
#
#   # Live SimNow MD demo (read-only):
#   julia --project=. examples/md_demo.jl

using CTPBridge

function main()
    use_mock = get(ENV, "CTP_MOCK", "0") == "1"
    front = get(ENV, "CTP_MD_FRONT", "tcp://182.254.243.31:30012")
    broker = get(ENV, "CTP_BROKER", "9999")
    inst_str = get(ENV, "CTP_INSTRUMENTS", "rb2701,rb2705,au2702")
    instruments = String.(filter!(!isempty, strip.(split(inst_str, ','))))
    secs = parse(Float64, get(ENV, "CTP_SMOKE_SECS", "5"))
    target = parse(Int, get(ENV, "CTP_TARGET_TICKS", "5"))

    md = MdClient(;
        front = use_mock ? "tcp://127.0.0.1:1" : front,
        broker = broker,
        instruments = instruments,
        mock = use_mock,
        full_depth = true,
    )

    try
        connect!(md)
        wait_ready!(md; timeout=15.0)
        println("MD ready: ", md_status(md))

        if use_mock
            mock_push_depth!(md, CTPDepthEvent(
                update_millisec=500, volume=12345, bid_volume1=30, ask_volume1=15,
                last_price=3038.0, open_price=3030.0, highest_price=3045.0, lowest_price=3025.0,
                pre_settlement_price=3028.0, open_interest=1530000.0,
                bid_price1=3037.0, ask_price1=3038.0,
                instrument=cbytes("rb2705", Val(88)),
                exchange_id=cbytes("SHFE", Val(16)),
                trading_day=cbytes("20261207", Val(16)),
                action_day=cbytes("20261207", Val(16)),
                update_time=cbytes("21:15:00", Val(16)),
            ))
        end

        received = 0
        deadline = time() + secs
        while received < target && (use_mock || time() < deadline)
            d = poll_depth!(md)
            if d === nothing
                use_mock && break
                sleep(0.05)
                continue
            end
            received += 1
            println("[tick ", received, "] ", cstr(d.instrument),
                    " td=", cstr(d.trading_day), " ut=", cstr(d.update_time), ".", lpad(d.update_millisec, 3, '0'),
                    " last=", sanitize_price(d.last_price),
                    " open=", sanitize_price(d.open_price),
                    " high=", sanitize_price(d.highest_price),
                    " low=", sanitize_price(d.lowest_price),
                    " pre_settle=", sanitize_price(d.pre_settlement_price),
                    " bid1=", sanitize_price(d.bid_price1), "x", d.bid_volume1,
                    " ask1=", sanitize_price(d.ask_price1), "x", d.ask_volume1,
                    " vol=", d.volume, " oi=", sanitize_price(d.open_interest))
        end
        println("MD_DEMO_DONE received=", received)
    finally
        close(md)
    end
end

main()
