# Julia Trader Demo (supports offline mock or live SimNow authenticate/login/query/order/cancel).
#
# Usage:
#   # Offline deterministic mock demo:
#   CTP_MOCK=1 julia --project=. examples/trader_demo.jl
#
#   # Live SimNow demo (dry-run by default; set CTP_DRY_RUN=0 & CTP_TEST_PRICE to insert+cancel 1 lot):
#   CTP_USER=<id> CTP_PASSWORD=<pwd> julia --project=. examples/trader_demo.jl

using CTPBridge

function main()
    use_mock = get(ENV, "CTP_MOCK", "0") == "1"
    front = get(ENV, "CTP_TRADER_FRONT", "tcp://182.254.243.31:30002")
    broker = get(ENV, "CTP_BROKER", "9999")
    user = get(ENV, "CTP_USER", use_mock ? "mock_user" : "")
    password = get(ENV, "CTP_PASSWORD", use_mock ? "mock_pass" : "")
    app_id = get(ENV, "CTP_APP_ID", "simnow_client_test")
    auth_code = get(ENV, "CTP_AUTH_CODE", "0000000000000000")
    dry_run = get(ENV, "CTP_DRY_RUN", "1") != "0"

    if !use_mock && (isempty(user) || isempty(password))
        println("CTP_USER / CTP_PASSWORD not set. Run with:")
        println("  CTP_MOCK=1 julia --project=. examples/trader_demo.jl")
        println("  CTP_USER=<id> CTP_PASSWORD=<pwd> julia --project=. examples/trader_demo.jl")
        return
    end

    tr = TraderClient(;
        front = use_mock ? "tcp://127.0.0.1:1" : front,
        broker = broker,
        user = user,
        password = password,
        app_id = app_id,
        auth_code = auth_code,
        mock = use_mock,
        dry_run = (!use_mock && dry_run),
    )

    try
        connect!(tr)
        wait_ready!(tr; timeout=20.0)
        println("Trader ready: ", trader_status(tr))

        acct = query_account!(tr; timeout=10.0)
        pos = query_positions!(tr; timeout=10.0)
        println("Account: ", acct)
        println("Positions count: ", length(pos))

        inst = get(ENV, "CTP_TEST_INST", "rb2705")
        exch = get(ENV, "CTP_TEST_EXCH", "SHFE")
        px_str = get(ENV, "CTP_TEST_PRICE", use_mock ? "3030.0" : "")
        if use_mock || (!dry_run && !isempty(px_str))
            px = parse(Float64, px_str)
            oref = insert_order!(tr; instrument=inst, exchange=exch,
                                 direction=CTP_BUY, offset=CTP_OFFSET_OPEN,
                                 volume=1, price=px)
            println("Inserted order_ref=", oref, " inst=", inst, " price=", px)
            sleep(0.3)
            poll_events!(tr)
            cancel_order!(tr; instrument=inst, exchange=exch, order_ref=oref)
            sleep(0.3)
            poll_events!(tr)
            println("Order snapshot: ", get(tr.orders, oref, nothing))
        else
            oref = insert_order!(tr; instrument=inst, exchange=exch,
                                 direction=CTP_BUY, offset=CTP_OFFSET_OPEN,
                                 volume=1, price=3030.0)
            println("Dry-run order logged (order_ref=", oref, "): ", tr.dry_run_log)
        end
        println("TRADER_DEMO_DONE")
    finally
        close(tr)
    end
end

main()
