# Copy trader

Watches the official trade disclosures of Nancy Pelosi, Donald Trump and every other member of Congress, shows what
copying them would have returned, and places matching orders in a paper or Alpaca account. Runs on your own computer
and opens in the browser.

## Start

Needs Python 3.11 or newer. From this folder:

    python -m venv .venv
    .venv\Scripts\activate          (macOS and Linux: source .venv/bin/activate)
    pip install -r requirements.txt
    python -m app

Open http://127.0.0.1:8420, go to **Traders**, find a name and follow it. The app keeps checking for new filings only
while it is running.

The first load of Trump's filings is slow: they are scans, about 400 pages over two years, read on your computer at a
few seconds a page. Each filing is read once. To load less, lower *History to load* in Settings before following him.

## On your phone

The app keeps running on your computer; the phone opens it over your Wi-Fi.

1. Start it with `python -m app --phone`. If Windows asks about network access, allow it on private networks.
2. On the computer, open **Settings** and scan the QR code with the phone's camera.
3. Optional: use *Add to Home Screen* in the phone's browser menu to get an icon.

The code holds a private key, and anyone who has it can place orders, so don't share it. To sign every phone out, stop
the app, delete `data/phone.key` and start again. Without `--phone` the app accepts only this computer.

The connection is plain HTTP, so use it only on a Wi-Fi you trust, and don't forward the port on your router. Away from
home, install [Tailscale](https://tailscale.com) on both devices and replace the address in the link with the
computer's Tailscale address; that traffic is encrypted.

## Accounts

| `COPYTRADER_BROKER` | What happens |
|---|---|
| `paper` (default) | Simulated $100,000. Fills at the last price, with no fees or slippage. |
| `alpaca-paper` | Orders go to an Alpaca paper account. |
| `alpaca-live` | **Real money.** Also needs `COPYTRADER_ALLOW_LIVE=yes`. |

Both Alpaca modes read `ALPACA_KEY_ID` and `ALPACA_SECRET_KEY` from the environment. In PowerShell:

    $env:COPYTRADER_BROKER="alpaca-paper"; $env:ALPACA_KEY_ID="..."; $env:ALPACA_SECRET_KEY="..."; python -m app

## What gets copied

- **Ask me first** queues each trade on the Portfolio page. **Copy automatically** orders it within your limits,
  largest disclosed trades first. Anything over a limit waits in the queue.
- Only filings published after you start copying create orders. The Copy button on any older trade queues it by hand.
- Each filing gives at most one order per ticker: its buys and sells are netted.
- A full sale sells everything copied from that trader. A partial sale, or one of unstated size (all of Trump's), sells
  half.
- Call purchases can be copied as shares. Exercising those calls is then ignored, because the shares were already
  bought. Puts, bonds, funds without a ticker, and donated shares are never copied.

## Limits of the data

- Disclosures are late by law: up to 45 days after the trade, sometimes longer. *Copy return* starts at the first close
  after publication for that reason. It ignores fees, slippage and taxes, and past results don't predict future ones.
- Trump's reports have appeared up to 11 weeks after the trade, so buys are ignored only when older than 120 days
  (change it in Settings).
- Amounts are ranges, not exact figures.
- Trump's scans list company names without tickers. A row is dropped when any field is unclear, and a name without one
  certain match gets no ticker. The trader page shows both counts. Compare with the linked original before relying on one.
- Filings made on paper by members of Congress can't be read. The trader page links to them.

## Sources

House Clerk, Senate eFD, Office of Government Ethics, Yahoo Finance (prices and fund names) and the
`rreichel3/US-Stock-Symbols` list on GitHub (company names). No keys needed. The Senate site blocks fast clients, so
the app asks for one page every two seconds.

## Tests

    python -m unittest discover tests
