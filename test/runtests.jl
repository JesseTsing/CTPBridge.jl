using Test
using CTPBridge

@testset "CTPBridge ABI & Mock Lifecycle" begin
    @test sizeof(CTPRawEvent) == 688
    @test sizeof(CTPDepthEvent) == 520
    @test sizeof(CTPOrderReq) == 152
    @test sizeof(CTPCancelReq) == 160

    @testset "MdClient mock + full_depth (46 fields)" begin
        md = MdClient(; front="tcp://127.0.0.1:1", broker="9999",
                      instruments=["rb2701"], mock=true, full_depth=true)
        @test has_full_depth(md)
        connect!(md)
        wait_ready!(md; timeout=5.0)
        @test md.connected && md.logged_in

        mock_push_depth!(md, CTPDepthEvent(
            update_millisec=500, volume=100,
            bid_volume1=10, ask_volume1=12, bid_volume5=50, ask_volume5=60,
            last_price=3076.0, pre_settlement_price=3060.0,
            open_price=3070.0, highest_price=3085.0, lowest_price=3065.0,
            turnover=3.07e6, open_interest=570000.0,
            close_price=floatmax(Float64), average_price=30740.0,
            bid_price1=3075.0, ask_price1=3076.0, bid_price5=3071.0, ask_price5=3080.0,
            instrument=cbytes("rb2701", Val(88)),
            exchange_id=cbytes("SHFE", Val(16)),
            trading_day=cbytes("20261207", Val(16)),
            action_day=cbytes("20261207", Val(16)),
            update_time=cbytes("21:05:00", Val(16)),
        ))

        d = poll_depth!(md)
        @test d !== nothing
        @test cstr(d.instrument) == "rb2701"
        @test cstr(d.action_day) == "20261207"
        @test d.open_price == 3070.0
        @test d.pre_settlement_price == 3060.0
        @test d.bid_price5 == 3071.0 && d.ask_volume5 == 60
        @test isnan(sanitize_price(d.close_price))
        @test poll_depth!(md) === nothing
        close(md)
    end

    @testset "TraderClient mock + dry_run" begin
        tr = TraderClient(; front="tcp://127.0.0.1:1", broker="9999",
                          user="u", password="p", mock=true)
        connect!(tr)
        wait_ready!(tr; timeout=5.0)
        @test tr.connected && tr.logged_in && tr.settlement_confirmed

        acct = query_account!(tr; timeout=5.0)
        @test isempty(acct) || haskey(acct, "balance")
        @test isempty(query_positions!(tr; timeout=5.0))

        oref = insert_order!(tr; instrument="rb2705", exchange="SHFE",
                             direction=CTP_BUY, offset=CTP_OFFSET_OPEN,
                             volume=1, price=3030.0)
        @test !isempty(oref)
        evs = poll_events!(tr)
        @test any(e -> e.type == CTP_ORDER && cstr(e.order_ref) == oref, evs)

        cancel_order!(tr; instrument="rb2705", exchange="SHFE", order_ref=oref)
        evs2 = poll_events!(tr)
        @test any(e -> e.type == CTP_ORDER && cstr(e.order_ref) == oref && e.order_status == Int32('5'), evs2)
        close(tr)

        tr_dry = TraderClient(; front="tcp://127.0.0.1:1", broker="9999",
                              user="u", password="p", mock=true, dry_run=true)
        connect!(tr_dry)
        wait_ready!(tr_dry; timeout=5.0)
        insert_order!(tr_dry; instrument="rb2705", exchange="SHFE",
                      direction=CTP_SELL, offset=CTP_OFFSET_CLOSE_TODAY,
                      volume=1, price=3040.0)
        @test length(tr_dry.dry_run_log) == 1
        @test tr_dry.dry_run_log[1]["instrument"] == "rb2705"
        close(tr_dry)
    end

    @testset "GBK / UTF-8 message decoding" begin
        @test decode_gbk(UInt8[]) == ""
        @test decode_gbk(UInt8[0x00, UInt8('a')]) == ""
        @test cstr((UInt8('o'), UInt8('k'), 0x00, UInt8('x'))) == "ok"
        @test decode_gbk(Vector{UInt8}(codeunits("你好UTF8"))) == "你好UTF8"
        # GBK bytes for "40:已撤单"
        gbk_bytes = UInt8[0x34, 0x30, 0x3a, 0xd2, 0xd1, 0xb3, 0xb7, 0xb5, 0xa5]
        @test decode_gbk(gbk_bytes) == "40:已撤单"
        gbk_tuple = ntuple(i -> i <= length(gbk_bytes) ? gbk_bytes[i] : UInt8(0), 256)
        @test cstr(gbk_tuple) == "40:已撤单"
    end
end
