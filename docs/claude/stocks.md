# Stocks (mellagui-stocks) and its desktop card

Shares, funds and crypto: a watchlist with today's price, change and curve, a chart of one of them (1D 5D 1M 6M 1Y 5Y), the holdings in euros, a
search by name. The card `mellagui-gadget stocks` shows the first rows of the same list. Asked for on 11.12.2026 ("stocks ehk aktsiad"): the user chose
a program + a card, the markets USA, Tallinn (Nasdaq Baltic), Europe (Xetra, Helsinki ...) and crypto, and first no price alerts; then the same day
"hinnateavitused tee ka" (price alerts too, see below) and "watchlist palun paindlikuks", which meant the rows can be dragged to another place (the divider between the list and the detail was made draggable first, and stayed).

## Files

* `client/stocks.[ch]` - the data: the list (`stocks.conf`), the fetches, the cache, the parsers, the rates. Shared by the window and the card.
* `client/mellagui-stocks.c` - the window.
* `client/mellagui-gadget.c` `G_STOCKS` - the card (`paint_stocks`, `stocks_tick`, `stocks_dump`); the window's C button = `deskcard_toggle("stocks", "300x230", ...)`
  (`client/deskcard.c`, pid file `$XDG_RUNTIME_DIR/mellagui-stocks-card.pid`). A double click on the card's body opens `mellagui-stocks` (`open_program`, the
  weather card's opener made general).
* Launcher: `Stocks = [stocks] mellagui-stocks` in `src/dock.c`; icon `LM_DOCKICON_STOCKS` (three bars and a line that dips and climbs to an arrow's head),
  theme colour `icon-stocks`; name hints `mellagui-stocks`, `stocks`, `stock market`, `portfolio`.

## Where the prices come from

Yahoo Finance's public endpoints, without a key (unofficial: they may change or refuse; tried 11.12.2026 with a browser-like User-Agent):

* `/v8/finance/spark?symbols=A,B,...&range=1d&interval=15m` - today's curve and the close before, up to 20 symbols a call (`ST_BATCH`; up to 4 batches
  `spark-K.json`). No name, no currency.
* `/v8/finance/chart/SYM?range=1d&interval=1d` - the meta once a day a symbol (`meta.txt`, a line a symbol, tab separated): name (longName, else shortName
  without its padding), currency, exchange, type, the regular session's start / end, day's high / low, 52 weeks, volume, `priceHint` (decimals). A symbol
  the service does not know (404 "Not Found") is written with no name and no currency: it is not asked for again for a day, and the price round does not wait
  for it.
* `/v8/finance/chart/SYM?range=R&interval=I` - the chart of the chosen one: 1D 1d/5m, 5D 5d/15m, 1M 1mo/60m, 6M 6mo/1d, 1Y 1y/1d, 5Y 5y/1wk, kept as
  `chart-SYM-RANGE.json`; fresh for 5 min (1D), 10 min (5D), 30 min (1M), 6 h (the rest). The chart's meta also refreshes `meta.txt`.
* `/v1/finance/search?q=Q&quotesCount=12&newsCount=0` - the search (350 ms after the last key, or at once with Enter).

The rates: for every currency in the list but EUR the pair `{CUR}EUR=X` goes into the spark batches (GBp / GBX, ILA, ZAc are the minor units: the rate / 100).
`st_eur(s, currency)` is NAN until the rate is known (the holdings then say "N of M without a price or a rate yet").

Rounds: the window every 60 s, the card every 120 s (`st_init(s, every)`), 120 s after a failure; at once when a symbol is added (`st_add`) or F5
(`st_refresh`); one more round when the set of wanted symbols changed (`spark_hash`: the rates come after the first meta). Fetches are `curl` children
(fork, own process group, PR_SET_PDEATHSIG, `-o FILE.PID.part`, renamed when the answer is one), polled with WNOHANG: the loop never waits.
`$MELLAGUI_STOCKS_URL` replaces `https://query1.finance.yahoo.com`, `$MELLAGUI_STOCKS_CURL` replaces curl (the tests). The tests' setUpModule sets
`MELLAGUI_STOCKS_URL=http://127.0.0.1:9` so no test ever goes to the network.

Cache `$XDG_CACHE_HOME/mellagui/stocks/`, shared by the window and the card; files are seen as changed by their nanosecond mtime (a file written twice in
one second was missed with seconds: that was a real bug the tests found). The list `$XDG_CONFIG_HOME/mellagui/stocks.conf`: `SYMBOL [QUANTITY [PRICE_PAID]]`
a line, in the list's order, re-read on change (the card follows the window). The first start (no file) writes a list of one of each market: AAPL NVDA
SAP.DE NOKIA.HE LHV1T.TL TAL1T.TL BTC-USD ETH-USD.

## The window

The divider between the list and the detail (`divider_x`, the middle of the 18 px gap; a 3 px accent line only under the pointer or while dragged) is
dragged (`split_event`; LIST_MIN 200, the detail keeps DETAIL_MIN 300; a double click puts back the share of the window, 36 % between 260 and 430) and is
kept in `$XDG_CONFIG_HOME/mellagui/stocks-window.conf` (`list-width=PX`, 0 = the share; `window_conf_read` / `_save`). A row's curve grows with the list
(`spark_w`: none under 290 px, 64 at 340, up to 200); without it the name has its room. A drag clears the double click's first press (a second drag soon
after was taken for a double click).

Rail: Watchlist (1), Holdings (2), Add (A / Ctrl+F), Card (C), Fetch again (F5 / Ctrl+R), Help (F1, 3 pages). The list (rows of symbol, name, today's
curve with the dashed close before, price, change pill; a dot after a symbol you hold, a bell when it has alerts - amber while one waits, dim when all fired;
wlsbar) and the detail: name with Alerts... (B), Holding... (H) and Remove (Del) at the top right (round picture buttons - bell, pencil, cross - when the detail
is under 660 px), exchange, currency, Market open / closed, "Alert above X, below Y, move P%" for the ones that wait exchange, currency, Market open / closed (crypto always open; the regular period of the meta's day, unknown 18 h
after it), the big price and today's change, the range buttons (Left / Right, the wheel over the chart), the change over the range, the chart (area, grid with
prices, the close before for 1D, time labels as many as fit, the point under the pointer with its time and price; the nights and weekends take no room: x is
the point's index), the facts (day's range, 52 weeks, previous close, volume) and the holding (how many at what price, worth in euros, today, gain and %).
A low window drops the facts first, then the holding (the chart keeps 110 px); narrow ones put the facts two in a row. Ctrl+Up / Down move the chosen
one in the list, and so does a drag of its row ("paindlik" meant this: `rdrag`, `row_drag_to`; a press chooses the row, past 6 px it follows the pointer
row by row with `st_move`, brighter with an accent edge, above / below the list it goes one further and the list scrolls; saved on release; a click without
a drag only chooses; test `test_a_row_is_dragged_to_another_place`), Delete removes it, Ctrl+Z puts it back where it was.

The total of all holdings in euros is also in the list's header (`total_box`: right of "Watchlist N", "Worth" before it when there is room, "~" when some
holding has no price or rate yet; a click opens the Holdings view; none without holdings; dump `total X Y W H`). Added 11.12 when the user, who has many
holdings, asked for the total value.

The currency of the totals: EUR or USD (`st_total_cur`, `st_total_rate`, `st_total_sign`, `st_total_set` in stocks.h). The window's Holdings
view has "Show in EUR | USD" at the top right (`curbtn`); the choice is `total=EUR|USD` in `stocks-window.conf` (`st_wconf_get` / `st_wconf_put`: KEY=VALUE
lines, the other keys stay; the window's `list-width=` lives there too), so the window and the card agree (`st_tick` rereads it by mtime). Not chosen: USD
when most of the holdings whose currency is known are quoted in USD, else EUR. Everything in the Holdings view, the detail's holding block, the list
header and the card's title pill is converted: a holding's value x its currency's rate to EUR / the rate of the chosen one (`holding_eur`, whose name is
older than this); `wanted()` also asks for the rate of the chosen currency. The prices themselves stay in their own currency. Dump `cur CUR X Y W H X Y W H`;
test `test_the_totals_are_in_dollars_when_the_holdings_are_and_the_switch_changes_it`. Only EUR and USD (other currencies for the totals: not done).

The Holdings view: worth, today (and %), gain on the price paid (and %); a bar of the shares; a table (quantity, paid, price, worth, today, gain %) with a
wlsbar; a click on a row goes to it in the list.

The add card: a text field (wltext, clipboard), the found rows (symbol, name, exchange, type, "already in the list"; wlsbar), Up / Down, Enter adds the
chosen row - or the typed text as a symbol when nothing was found. The holding card: How many, Price paid a piece (in the symbol's currency); "1 234,5" works
(spaces dropped, comma = point); Save, No holding, Cancel.

## Price alerts

Asked for after the first version ("eee... hinnateavitused tee ka"). Per symbol up to three, in `stocks.conf` after the quantity and price:
`SYMBOL [QTY [PAID]] [above=X] [below=Y] [move=P]` (`conf_read`, `st_save`); X and Y in the symbol's currency, P per cent of today's change from the last
close, up or down. The alerts card (B or the bell button, `paint_alert` / `alert_save` / `alert_pointer`): three fields (Tab / Up / Down, a comma works,
empty = none), "Now PRICE, today %"; "Fired" / "Fired today" beside a field that fired; Save, No alerts, Cancel; below >= above is refused.

Fired once: `$XDG_CACHE_HOME/mellagui/stocks/alerts-fired`, lines `SYM above|below LEVEL` and `SYM move LEVEL DAY` (`fired_read` by mtime ns, `fired_write`
keeps only lines whose alert is still in the conf with the same level: a new level arms it again; the move alert again the next day). `st_alert_fired`,
`st_alerts_armed` (one waits), `st_alert_take` (one due: the newest spark file not older than 15 min, a quote with its meta; above = price >= level,
below <= level, move |change %| >= level; the title "AAPL at 200.00 USD" / "BTC-USD +2.04% today", a body that says the level).

Who watches: `mellagui-stocks --alerts` (`st_alerts_daemon`), a process without a window like the TV's reminders (`client/tvremind.c`): pid file
`$XDG_RUNTIME_DIR/mellagui-stocks-alerts.pid` (`st_alerts_pid` checks the cmdline and that it is no zombie; a second one exits 0), its own `st_tick` rounds
(60 s; the spark files are shared, so with the window or card open their rounds count: `spark_hash` of the wanted symbols, a fresh file of the same set is not
fetched again; `read_sparks` keeps a wanted quote that another process's round left out), a notification by `mellagui-notify -t 30000 TITLE BODY` found beside
the program (`MELLAGUI_STOCKS_NOTIFY_MS` shortens it, the tests use 1000), every 500 ms a look; it ends on SIGTERM, when the session's socket is gone, when the
pid file names another, and by itself when no alert waits. Started (`st_alerts_spawn`: setsid, double fork, fds closed) by the window at its start and after
Save when one waits, and by the card (`stocks_tick`, every 60 s). So after MellaGUI starts again the alerts are watched only once the window was opened or
when the stocks card is on the desktop (it starts with the session).

Prices: `st_price_text` uses the meta's decimals, groups the thousands with a space and drops zeros after the second decimal ("3.1300" -> "3.13").

Dump `$MELLAGUI_STOCKS_DUMP`: `split x= list_w= spark=`, `state view= prompt= n= sel= sym= range= busy= card= failed= quotes= metas= armed=`,
`row I SYM X Y W H price= prev= qty= cost= above= below= move= fired=ABM|- name=`, `chart X Y W H n= hover=`, `rbtn NAME X Y W H`,
`dbtn holding|remove|alerts X Y W H`, the alerts card `card X Y W H`, `alerts above= below= move= focus=`, `cbtn K X Y`, `worth value= day= gain= paid= known= held=`, `prow I SYM X Y` (holdings),
`sbar list|holdings|found N VIS TOP X Y H ON`, `card X Y W H` + `query`, `searched`, `found K SYM X Y *|-` / `fields qty= cost= focus=`, `btn I X Y`, `msg`.

## The card

Title "Stocks" with the holdings' change of today in euros as a pill; a row a symbol (symbol first, then the curve in what is left, price, change pill);
"+N" when more than fit. Dump `$MELLAGUI_GADGET_DUMP.stocks`: `stocks n= rows= quotes= held= day= value= busy= failed= w= h= zoom=`, `srow I SYM price= prev=`.

## Tests

`TestStocks` (tests/fakes/stocks-curl answers from `$FAKE_STOCKS_DIR/quotes.json`, logs the URLs; `down` makes every fetch fail): selftest; the list, names,
rates, worth, chart and its ranges and hover; search, add, typed symbol, holding with a comma, Ctrl+Up, the holdings view, Delete / Ctrl+Z, the Remove button
(a low window: the 600 px test screen's dock covered the bottom: a click there opened the screen recorder); an unknown symbol and no network; the first
start's list; a long list (two batches, the scroll bar); help; the card; the divider (drag wider / to its limit / narrow, kept, a double click puts it back);
the alerts without a window (two of four fire, the texts, alerts-fired, one process only, no second time after a restart, it ends when nothing waits) and in the
window (the card's fields, below >= above refused, the conf, the process starts, the move alert fires at once, No alerts by the card's button, the process ends).
The alert tests use short notification cards and wait them out: a card at the top right covered the window's buttons (`launch` also waits for the focus: F1
went nowhere once). Also run with the ASan build (OK; the scratch build needs `mellagui-notify` beside it, `sibling` looks there).

## Tried and not

* Tried against the real Yahoo (11.12.2026, in a headless compositor): the first start's eight symbols got prices, names, the USD rate and the AAPL 1D chart;
  a search for "messe" listed real results. Not tried on the user's real screen.
* The alerts: tested only with the fake curl and the headless compositor's notification history; not with the real Yahoo nor on the real screen.
* Not done: dividends, news, several portfolios, a currency of the totals other than EUR and USD, alerts on the holdings' total.
