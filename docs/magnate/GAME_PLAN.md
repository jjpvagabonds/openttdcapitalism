# Magnate — Game Design & Development Plan

*Working title. A fork of OpenTTD 15.3 (GPL v2). This document is the single source of truth for
what we are building, why, and in which order. Engineering rules for contributors live in
[`CLAUDE.md`](../../CLAUDE.md).*

---

## 1. Vision

> **You start with a loan and a lorry. You end by owning the mines, the bank's goodwill, half the
> town council and a controlling stake in your rival — unless they get yours first.**

OpenTTD is a superb logistics game whose economy stops at "deliver cargo, get paid". Magnate keeps
that logistics core untouched and builds a **corporate layer** on top of it: capital markets,
industry ownership, the state, crime and corporate conflict.

### Design pillars

| # | Pillar | What it means in practice |
|---|--------|---------------------------|
| 1 | **The map is the engine** | Every new system takes its inputs from things that physically happen on the map (cargo moved, industries served, towns connected) and pays out in things that change the map. No detached spreadsheet minigames. |
| 2 | **Every tool has a price** | Each source of power comes with a matching exposure: equity → dilution and takeover risk; debt → default; monopoly → antitrust; bribery → scandal; sabotage → retaliation and lawsuits. There must be no dominant strategy. |
| 3 | **Readable causality** | The player can always find out *why* a number moved: breakdown panels, a financial newspaper, charts. Hidden dice are allowed, hidden rules are not. |
| 4 | **Rise, crisis, comeback** | A business cycle creates tension and release. Leaders become exposed (regulators, raiders, envy); the fallen get a way back (restructuring, white knights, cheap assets in a slump). |
| 5 | **Opt-in depth** | Every system has a settings toggle; with all of them off the game plays like OpenTTD. Systems unlock through natural prerequisites, so complexity arrives when the player is ready for it. |
| 6 | **Same rules for humans and machines** | Every action is a deterministic network-safe command. AI companies participate through a built-in *finance director* that uses exactly the same commands. |

### Non-goals

* Replacing or rebalancing OpenTTD's construction, vehicle and pathfinding gameplay.
* A real-time-strategy game. Private armies are **real units on the map** (§5.7), but they are
  vehicles in the OpenTTD sense — bought, given orders and paid for like any other — and combat
  resolves automatically. There is no unit micro-management and no base building.
* Realistic simulation for its own sake. Whenever realism and a clear decision conflict, the clear decision wins.

---

## 2. Player journey

| Act | Name | Typical years | The player is… | Systems that open up |
|-----|------|---------------|----------------|----------------------|
| I | **Hauler** | 0 – 3 | building first profitable routes on bank credit | Banks, credit rating, security basics, insurance |
| II | **Public company** | 3 – 10 | listing on the exchange, raising capital, paying dividends | Stock exchange, bonds, tenders |
| III | **Industrialist** | 8 – 25 | buying the industries they serve, integrating supply chains, riding the business cycle | Industry ownership, commodity prices, liens, lobbying |
| IV | **Magnate** | 20+ | fighting for control: takeovers, cartels, courts, covert operations, private armies in the field, international trade | Takeovers, antitrust, lawsuits, diplomacy, corporate wars and offensive units |

Unlocks are **prerequisites that make sense in the fiction** (e.g. "two audited financial years
before a listing", "credit rating BB or better to issue bonds"), never arbitrary level gates. Each
unlock is announced by a newspaper item that explains what just became possible — this is the
tutorial.

---

## 3. Game loops

### 3.1 The loops at each time scale

| Loop | Real time at 1× | Player activity | Reward / feedback |
|------|-----------------|-----------------|-------------------|
| **Moment** | seconds | Build track, buy vehicles, fix a jammed junction, react to an incident | Trains run, income floats up from stations |
| **Month** | ~1 min | Watch cash flow; pay interest; industry profit statements; theft/security reports | Monthly statement, share price ticks |
| **Quarter** | ~3.5 min | **Earnings report** → share price reaction → dividend paid → credit rating review | Newspaper headline, price jump, rating change |
| **Year** | ~13 min | Tax bill, annual report, strategic capital decision (issue / borrow / buy back / acquire), contract tenders | League table of founders' net worth, new unlocks |
| **Cycle** | 1–2 h | Position for boom or bust: lever up or deleverage, buy distressed assets, defend or raid | Surviving a crash; buying a rival at the bottom |
| **Game** | whole session | Become the richest founder / last magnate standing / fulfil scenario goal | End-of-game ranking and title |

### 3.2 The core capital loop

```
            ┌──────────────────────────────────────────────────────────────┐
            │                                                              │
            ▼                                                              │
   TRANSPORT & INDUSTRY ──► EARNINGS ──► SHARE PRICE + CREDIT RATING ──► ACCESS TO CAPITAL
   (the map: routes,        (quarterly     (how the world values       (shares, bonds, loans:
    owned industries)        report)        and trusts you)             how much, how cheap)
            ▲                                                              │
            │                                                              ▼
            └────────────── EXPANSION ◄──────────── CAPITAL ALLOCATION DECISION
                 (routes, industry purchases,    (grow? pay dividends and bank score?
                  takeovers, influence)           buy back? pay down debt? attack?)
```

Every quarter the player answers the same interesting question — *what do I do with my capital?* —
and every answer has a visible consequence one or two quarters later.

### 3.3 The power loop (mid and late game)

```
   MARKET POWER ──► higher margins, pricing power, cheap capital
        │                         │
        ▼                         ▼
   SCRUTINY (antitrust,      ENVY (raiders, covert ops,
   taxes, public opinion)    alliances against the leader)
        │                         │
        ▼                         ▼
   POLITICS (lobby, bribe,   DEFENCE (security, insurance,
   litigate — costs money     buybacks, allies — costs money
   and creates Heat)          and attention)
```

This loop is the brake on the capital loop: the bigger you are, the more you spend holding on to
what you have. It is what keeps the late game contested.

### 3.4 Sources and sinks

| Money sources | Money sinks |
|---------------|-------------|
| Cargo delivery income (vanilla) | Construction, vehicles, running costs (vanilla) |
| Industry operating profit | Interest, bond coupons, broker and underwriting fees |
| Share and bond issues (one-off) | Dividends to outside shareholders |
| Dividends and interest from holdings | Corporate and property tax |
| Government contracts and subsidies | Security, insurance premiums, legal fees, fines |
| Export sales, damages won in court | Lobbying, bribes, covert operations |

New sinks scale with company size (tax, security, regulation), so late-game cash does not pile up
uselessly — a known weakness of vanilla OpenTTD's endgame.

---

## 4. The five meters

A company is described by five numbers the player learns to read. All are visible to their owner
with a full breakdown; rivals see them at reduced precision (exact values through espionage or a
large shareholding).

| Meter | Range | Driven by | Used by |
|-------|-------|-----------|---------|
| **Cash** | money | everything | everything |
| **Founder's net worth** (the score) | money | founder's stake × share price + banked *fortune* (dividends received) | League table, victory |
| **Credit rating** | AAA … D (10 grades) | leverage, interest cover, profit trend, liquidity, track record | Loan limits and rates, bond coupons, share sentiment |
| **Reputation** | 0 – 1000 | service quality, scandals, lawsuits lost, defaults, treaty breaches | Share sentiment, tender scoring, permits, bank appetite, AI attitudes |
| **Influence** | points, local (per town) and national | lobbying, donations, contracts fulfilled, HQ presence; decays yearly | Tax relief, antitrust leniency, permits, tenders, tariffs |

A sixth, hidden-ish value, **Heat**, accumulates from illegal acts (bribes, covert ops, cartel
pacts) and sets the yearly chance of an investigation. It is shown to its owner as a coarse
gauge ("quiet / whispers / under suspicion / investigation imminent") and cools over time.

---

## 5. Systems

Each system below lists its purpose, rules, the decisions it creates, its counterplay, and how it
interlocks with the others. Numbers are starting points for balancing; the authoritative values
live in code (`src/corporate/*_balance.h`), see §11.

### 5.1 Economic climate (macro)

**Purpose.** Give the world a pulse. Create the timing game: *when* you borrow, issue, buy and sell
matters as much as *what*.

* A business-cycle state machine: **Recovery → Expansion → Boom → Recession → Depression**, each
  phase lasting a random 1–5 years within per-phase bounds. Vanilla's "recession" fluctuation is
  folded into this.
* The climate exposes a small set of indices used by every other system:
  **base interest rate**, **market sentiment** (share P/E multiple), **demand factor** (cargo
  payment and commodity prices), **credit appetite** (bank limits), **crime pressure**.
* **Leading indicators** are published monthly in the newspaper (yield-curve hint, order books,
  bank lending survey). An attentive player sees a recession coming two to four quarters ahead;
  a careless one is surprised. This is a skill test, not a dice roll.
* **Crises** are rare, named events layered on the cycle: stock-market crash, credit crunch (no new
  loans for a year, aggressive lenders call loans), bank failure, commodity shock, trade war,
  inflation spike. Each has a headline, a visible duration and a clear rule change.

**Decisions.** Lever up in a recovery; deleverage and hoard cash in a boom; buy industries and
rivals' shares in a depression.

### 5.2 Stock exchange

**Purpose.** Turn company performance into a tradeable price; make ownership and control contestable.

**Share structure.** A company is founded with 10,000 **founder shares** (the player's stake, never
sold). Other shares are held by the **public** (anonymous NPC investors providing liquidity) or by
**other companies** (strategic stakes).

**Listing and issues.**
* *IPO*: allowed after two full financial years and with positive book value. The company creates
  new shares (5–40 % of the post-issue total) and sells them to the public at fair value less a
  10 % IPO discount and a 3 % underwriting fee. Cash goes to the company. The new listing opens at
  its market value (the fair value with the proceeds), not at the discounted offer price: the
  subscribers gain the discount, a raider buying afterwards pays the market.
* *Follow-on issue*: up to 20 % of shares outstanding per year; discount grows with size, taken off
  the fair value or, in a cool market, off the lower market price. An issue and a buyback must be
  at least twelve months apart.
* *Buyback*: the company buys public shares at the market (with its own price impact), but never
  below fair value, and cancels them. It does not move the founder's score.
* *Founder capital injection*: the founder may pay banked fortune into the company in return for
  new founder shares at the market price (never below fair value) — the anti-dilution and rescue
  lever.

**Price formation** (daily, deterministic, integer maths). One price, the *settled price*, is
quoted, charted, used for every valuation of holdings and for the score.
* *Fair value per share* = book value **plus** 60 % of trailing four-quarter earnings × a P/E
  multiple. (Book value counts in full: weighting cash at less than its face value would make
  paying it out as dividends raise the score.) Book value takes vehicles at sale value, omits
  stations, and counts shareholdings at the issuer's fair value.
  The multiple depends on the climate's P/E, the profit trend, the dividend record, credit rating
  and reputation. The dividend record's bonus (up to 8 %) grows with its length (full after three
  years) and with the share of earnings it pays out (full at 50 %): a token dividend earns nothing.
* A *private* (unlisted) company is valued on the same fundamentals, less a 5 % private-company
  discount on the earnings part (nobody can buy or sell its shares; the book value counts in full,
  so paying dividends to its founder changes nothing). Listing removes the discount but sells new
  shares below fair value and opens the company to raiders: it is a trade-off of capital and
  liquidity against dilution and exposure, and a company whose value is mostly book value gains
  nothing by it.
* *Settled price* = fair value × (1 + the company's **market sentiment**). The sentiment is a slow,
  bounded opinion of the market (±25 % in all), saved per company and moved by the game's random
  generator: a *mood* that drifts daily with climate-dependent noise and fades only over decades
  (±20 %), plus a *news* part (±10 %) that fades by 3 % a month and comes from readable events — a
  dividend raised (if the earnings cover it), cut or missed; quarterly earnings well above or below
  the trend the earlier quarters extrapolate to ("earnings surprise": steady growth is no news, only a
  change of pace is); a disclosed stake whose holder could win control (takeover
  speculation, and its fading when the stake is sold); a merger (the acquirer's market doubts the
  price). The shares window shows the sentiment in words ("warm", "gloomy"), the latest news with
  their effect, and where the news part leaves the price in a year.
* Why so slow: if the price returned to fair value faster than the fees, "buy below fair value,
  sell at fair value" would be a sure gain. Played over 200 seeded ten-year runs it loses 3.9 %
  after fees; the best remaining edge (buy ≥ 10 % below fair, hold until fair) earns 1.6 % over
  ten years, less than a year of the lowest base rate.
* Trades execute against the public float with a price impact proportional to trade size / float,
  plus a 1 % broker fee. The impact is the trader's own: it raises (or lowers) only that trader's
  further trades in the month and leaves the price everyone else sees alone, so buying cannot pump
  a score and a large sale leaves no dip to pick up. A monthly volume cap (5 % of total shares per trader and company, buys and
  sells together) means stake-building takes time and is visible: control from nothing takes most
  of a year, and the 5 / 10 / 25 / 50 % disclosures arrive months apart, so the target can react.
  (A daily cap, as first planned, let a raider reach control within a real minute.)

**Dividends.** The board sets a dividend per share per quarter. Payments go to all shares:
the public's part leaves the economy, other companies' part is their investment income, and the
**founder's part is banked as fortune** — permanent score that survives bankruptcy and takeover.
Dividends are paid **out of retained earnings only** (operating profit kept, less dividends paid;
share issues, injections and loans never count), and out of cash: a company cannot borrow to pay
out, and the order dialog says how much its profits can pay. Maintaining a real dividend builds
the record (multiple); raising it is good news, cutting or missing it bad news (sentiment).

> **Core tension:** money left in the company compounds but is at risk; money paid out is safe
> score but no longer works for you.

**Stakes and control.**

| Holding | Effect |
|---------|--------|
| ≥ 5 % | Public disclosure (newspaper item) — the target is warned |
| ≥ 10 % | Insider view: full financial statements of the target |
| ≥ 25 % | May launch a **tender offer** for the public float at a premium, announced in advance so the target can respond *(arrives with M2, when credit makes large bids affordable)* |
| > 50 % | **Control**: may execute a merger. Minority holders are bought out at market + 15 %, and never below fair value; the founder is paid out for their shares into fortune; the acquirer absorbs all assets *and all debts*. The merger is one transaction: the target's own cash (not held in escrow) pays its part of the buy-out, and the acquirer covers any overdraft of the target *(M2 review)* |

*Tender offers, as built (M2-C1):* from 25 % a holder announces an offer for shares the public and the
other holders own, at least 10 % above the market price without any offer and at most the price at which
the whole float is expected to tender (about 30 % above the higher of market and fair value; more buys no
shares and would only be a gift, M2 review; beating a rival by the minimum step is always allowed), for 5 %
or more of the shares,
optionally on condition of ending above a stake (50 % = control). The whole price is held in escrow from
the launch (the cash stays on the bidder's balance sheet but nothing may spend it); Union and Meridian
may finance part of it against the shares it will buy, which are pledged to them at the close. It is
open for about three months; nobody trades the target meanwhile, the target issues no shares and cannot
be merged; its price moves towards the offer by the offer's chance (90 % at most) but the founder's score
does not. Once a company is in play anyone may compete: a rival or a raise beats the best offer by 3 %,
three raises per offer, every offer for the target closes on the same day, extended to at least the
month after next by a rival or a raise but never beyond six months after the first launch. At the close
the public tenders by how good the price is against the higher of market and fair value (with a loyalty
for a reliable dividend payer and an eagerness for a poor rating, ±10 % random), holders tender what they
chose; the best offer whose condition is met buys (pro rata if over-subscribed), outside the monthly cap
and the broker fee; failed, outbid and withdrawn offers (withdrawal only once outbid) pay 1 % and wait a
year before bidding for the same company. A merger after a leveraged bid ends the pledge of the cancelled
shares and repays the bank whatever the merged company's limit does not cover.

A founder who never lets their stake fall below 50 % cannot be taken over — but can raise only
limited equity. Going below 50 % is the price of fast growth; debt-for-equity swaps in a
restructuring (§5.3) can force it.

**Defences.** Buyback, founder capital injection, a dividend rise, a white-knight placement to an
ally (§5.7), litigation to delay a bid (§5.5), antitrust review of the merger (§5.5).
*As built (M2-C1):* during an offer an injection and a buyback are priced at the price the bid lifted
(so they cost the founder's score), a dividend rise reaches the public only through the record, quarter
by quarter, an issue is refused (it would frustrate the offer), and a white knight is a rival offer with
real money behind it.

**Interlocks.** Climate → multiples. Credit rating and reputation → sentiment. Industry profits →
earnings. Takeover → antitrust. Cross-holdings pay dividends → portfolio income as a strategy.

### 5.3 Banking and credit

**Purpose.** Replace the single flat loan with a credit market that rewards good stewardship and
punishes over-reach, and replace "game over" bankruptcy with a dramatic but survivable process.

* **Central bank base rate** from the climate (≈ 2 – 10 %), stepping monthly.
* **Three competing banks** with distinct characters:

  | Bank | Character | Limit | Rate | Behaviour |
  |------|-----------|-------|------|-----------|
  | Crown Savings Bank | conservative | the vanilla max loan | base + (vanilla interest setting − 5.25 %), at least 0.5 % | Available to everyone from day one, also in arrears; never calls the loan. *This is the vanilla loan and the safety net.* |
  | Union Commercial Bank | relationship lender | total debt up to 40 % of asset value, rating ≥ BB | base + 2 % + rating spread | Committed line, annual review; reduces the line when the rating falls; an excess is due within six months |
  | Meridian Capital | aggressive | total debt up to 60 % of asset value (80 % against liens, M2-B1), rating ≥ CCC | base + 5 % + rating spread | Covenants (rating ≥ CCC, leverage ≤ 70 %, the secured part not counted); calls the loan on a breach with three months' notice; seizes collateral as soon as the company defaults (M2-B1) |

  *As built (M2-A):* the Crown's margin is set so that its rate averages the vanilla interest
  setting over a cycle (the base rate averages about 5 %, so base − 3.25 % for the default 2 %: from
  0.5 % in a slump to about 5.75 % late in a boom); the plan's "base + 1 %" would have doubled the
  vanilla cost of every script AI's loan. Asset value = vehicles at sale value + shareholdings +
  four years of earnings before interest; the limits apply to the **total** debt (so the banks
  cannot be stacked) and scale with the climate's credit appetite (Meridian half again as strongly);
  cash is not an asset to lend against (borrowed cash must not raise what can be borrowed). Rates are
  re-priced monthly; interest accrues on the daily balance and is charged monthly.

* **Credit rating** (AAA … D), reviewed quarterly and on credit events (draw, repayment, arrears,
  cure, call). Score components: leverage 35 %, interest cover 25 %, profit trend 15 %, liquidity
  10 %, track record 15 %. The rating window shows each component and what would move it.
  *As built (M2-A):* leverage = net debt / asset value; liquidity = months of running costs that cash
  and what the banks would still lend cover, so borrowing never improves the rating; a new company
  starts at BB and grows into its measures over two years; grades move only when the score leaves
  their band by 20 points (no flapping); D is given only for a default (arrears beyond the grace
  period). A weak rating also lowers the share valuation's multiple (AAA +5 % … D −35 %).
* **Bonds**: listed companies rated BB or better issue fixed-coupon bonds (5 / 10 / 20 years,
  coupon = base + rating spread + term premium, semi-annual coupons, bullet repayment). Cheap,
  long and not callable — but the principal falls due on a fixed date, possibly in the middle of a
  credit crunch (refinancing risk).
  *As built (M2-B1):* early redemption is allowed at a premium (max(1 %, 0.5 % per year left)), so a
  fall in rates of more than that is worth refinancing; total debt after an issue ≤ 50 % of the
  asset value; 2 % underwriting fee; at least £50,000, at most six bonds outstanding; a missed coupon
  or principal is arrears (one record with the banks') and costs coupon + 2 %.
* **Liens**: owned industries (later also property and rolling stock) can be pledged for a higher
  limit and lower rate. Pledged assets cannot be sold; on default they are seized and **auctioned
  to all companies** — a rival's default is your opportunity.
  *As built (M2-B1):* shareholdings in other companies are the first pledgeable class (industries
  join in M3 through one interface). Pledged to a bank they raise its limit only (Union to 50 %,
  Meridian to the plan's 80 % of the asset value, up to 50 % / 60 % of the shares' value); a lower
  rate for secured debt was left out: a rate set monthly on a pledge that can be released is
  gameable. Auctions run a month with sealed bids; the reserve is the value less 20 % (the price the
  public pays without a bid); the defaulter, its creditors and the issuer of the shares may not bid;
  an auction bypasses the monthly trading cap (it is announced) but not disclosure.
* **Company-to-company loans**: offer (amount, rate, term, optional lien) → accept. Default gives
  the lender the collateral or a claim convertible into shares. Lending to a weak rival is a
  legitimate takeover strategy.
  *As built (M2-B1):* a borrower may also ask a named company; rate between the base rate and base
  + 20 %; security is shares of a third company (never the lender's own, M2 review); the lender chooses
  at the offer whether it keeps the collateral (shares worth what is owed)
  or has it auctioned; the conversion of a claim into shares belongs to restructuring (M2-B2).
  Interest received is not earnings (circular lending must not create any); a loan to a shaky
  borrower is worth less than its face value on the lender's balance sheet: what its grade promises,
  but never more than its assets cover of its whole debt (M2 engineering review: a brand-new or already
  indebted borrower, rated BB by assumption, counted at 95 % of face whatever it owed). A server may switch
  loans between companies off.
* **Insolvency ladder** (replaces vanilla's silent three-quarter countdown):
  1. **Arrears** — a missed payment starts a three-month grace period; rating drops to C (D once the
     grace period has passed); news; no dividends and no new credit but the Crown's until paid. The
     banks collect overdue amounts from the cash as it comes in. *(Built in M2-A; upstream's
     bankruptcy still works as in vanilla meanwhile, on the Crown loan only.)*
  2. **Restructuring** — chosen by the player or forced. Creditors take a 30–50 % haircut, part of
     the debt converts into new shares for creditors (dilution; can cost the founder control),
     the rest is termed out. For three years: no dividends, buybacks or acquisitions. Reputation
     hit. Available once per decade.
  3. **Liquidation** — rivals may bid for the whole company (vanilla mechanism), otherwise assets
     are auctioned piecemeal. The founder's banked fortune remains as score.

  *As built (M2-B2):* while banking is on the ladder replaces upstream's bankruptcy entirely (with
  banking off upstream's is untouched). An overdraft beyond what the Crown would still lend counts
  as arrears to the Crown. The default (three months of arrears) opens restructuring proceedings,
  settled on the first of a month at least 28 days later; a company may instead file at any time it
  is in distress (in arrears, or more due within three months than its cash and Crown headroom), and
  a filing is settled **at once, exactly as the preview showed it**. The haircut is not a fixed
  30–50 %: it follows from **absolute priority**. Cash above a month's costs pays senior claims
  first; up to half of what is left becomes one restructured term loan, no more than half of the
  company's EBIT can serve (24–96 monthly installments after 12 months of interest only, base + 1 %); the
  rest is cancelled for new shares worth the equity the cancellation creates, less what the old
  shareholders keep (their positive equity, else a 10 % floor); only what those shares cannot pay
  for is written off, junior claims first. A company that could pay therefore loses control rather
  than its creditors losing money. Bank and bond claims' shares go to the public float, a lending
  company gets a holding (an unlisted company is listed by the court for it); with the exchange
  closed only the shortfall is written off and the rest is termed out. The founder's dividends of
  the last four quarters are clawed back up to the negative equity. Probation lasts three years: no
  dividends, buybacks, mergers or purchases of companies, no borrowing but a Crown working line of
  three months' costs, rating capped at CCC → B → BB with each clean year. A default on probation,
  or within a decade of the last restructuring, is liquidation: two months of upstream's sale of the
  whole company at its going-concern value (secured creditors first), else a month of auctions of
  its holdings and seized collateral, then the estate pays claims by seniority, the residual goes
  to the shareholders, and the company is removed through upstream's deletion; a human player
  becomes a spectator.

  *As built (M2-C1):* a default must be material and genuine. In the month the arrears would become a
  default, the company's shareholdings free of pledges are sold first (just enough), trivial overdue sums
  (at most £1,000 or 1 % of a quarter's costs) are collected even into an overdraft, and arrears still
  trivial never become a default. Once proceedings open the court stays every creditor: nothing is charged,
  collected or accrued until the settlement, which is the one shown at the opening.

  *As built (M2 review):* a company gives away only the cash it holds beyond all its debts and its escrow
  (upstream kept back only its own loan: borrowed money could be handed to a friend before a default); a
  filing ends the tender offers for the filer as a default does; a company bought outside the exchange pays
  its creditors exactly what the buyer paid; the restructured loan's holiday spares the principal, not the
  interest.

  *As built (M2 engineering review):* the creditors' new shares are priced on the company **as it will be**
  after the settlement: its book value with the cancelled debt gone, and its earnings without the claims'
  interest (plus the restructured loan's) at the multiple of the probation's first grade (CCC) instead of the
  default's D. Priced on the company before, the old shareholders' floor was worth several times what was
  intended once the market saw the result, and creditors wrote off claims the company could carry. The
  preview shows the shareholders' equity before → after, and a filing is still settled exactly as previewed.
  A company in arrears merges nothing. Costs the ledger books as capital but that are real losses (bond
  underwriting fees and redemption premiums, a tender offer's fees and a failed bid's cost) are charged to
  the retained earnings, so dividends cannot pay them out. A draw on the Crown loan through upstream's loan
  command (the finance window, scripts) is reviewed as borrowing, like a draw at the other banks.

**Decisions.** Loans are flexible but variable-rate and callable; bonds are cheap but rigid; equity
is permanent but dilutive. Each crisis type punishes a different financing mix.

### 5.4 Industry ownership

**Purpose.** Let the player own what they serve, capture the supply chain's margin, and create
physical strategic assets worth fighting over.

* Every industry has an **owner**: initially *independent proprietors* (NPC). Companies buy an
  industry at valuation + 10 % and can sell it back to the market at valuation − 15 % (no
  profitable flipping). Rival-owned industries change hands by negotiated offer, auction, lien
  seizure or takeover.
* **Valuation** = max(replacement cost fraction, 8 × trailing-12-month operating profit), scaled by
  climate.
* **Commodity prices**: one global price per cargo type, moving with climate demand, the world
  supply/demand balance over the last year, and noise. Published as a commodities page with charts.
* **Industry profit statement** (monthly):
  * revenue = output cargo *actually transported away* × commodity price
    (for final consumers such as power stations: input processed × value-added price);
  * costs = input cargo delivered × commodity price + fixed upkeep scaled to capacity.
  Flows to and from independent proprietors go to "the outside world". **Only transported cargo
  earns** — an industry without transport service is a liability, which keeps pillar 1 honest.
* **Vertical integration**: owning both the mine and the mill means you pay the input price to
  yourself. The benefit is real but emergent — full-chain ownership captures the whole value added
  and removes exposure to a rival's pricing.
* **Capacity investment**: pay to expand an owned industry; after a construction period production
  capacity rises one step. A separate *modernisation* investment lowers upkeep. Owned industries do
  not close at random; their owner may close them.
* **Haulage terms** (per owned industry): *Open* (anyone hauls), *Toll* (third-party hauliers pay
  the owner a share of their delivery income for cargo sourced here), *Exclusive* (only the owner's
  stations receive cargo).
* **Pricing power**: a company controlling ≥ 50 % of world production of a cargo may set a markup
  of up to +25 % on its price. Rival processors pay more; antitrust attention rises sharply.

**Decisions.** Buy the mine you already serve (safe, synergistic) or the mill your rival depends on
(aggressive)? Expand in a boom at high prices or in a slump at low cost? Toll or lock out?

### 5.5 The state: tax, competition law, contracts, permits, politics, courts

**Purpose.** A slow, predictable, corruptible counterweight to market power — the main anti-snowball
mechanism, and a system of rules a clever player can use against rivals.

* **Taxes.** Corporate income tax on annual net profit, payable in the first quarter (two brackets,
  15 % / 25 %, bracket threshold indexed to inflation; three-year loss carry-forward). A small annual
  property tax on owned industries, paid to the local authority. Tax bills must be planned for —
  profit is not cash.
* **Antitrust authority.** Tracks a *dominance index* per cargo (share of deliveries and of owned
  production capacity) and per town (share of stations). Above 50 %: watch-list (public). Above
  65 %: investigation lasting 6–12 months → fine, behavioural remedy (forced Open haulage, markup
  cap) or structural remedy (divest within a year or face a forced auction). Mergers that would
  exceed 40 % combined share need approval. Everything is announced in advance; nothing is a
  surprise.
* **Public contracts.** Each quarter the government and towns publish **tenders** (passenger
  service between two towns, supply of a cargo to an industry or town, a strategic delivery by a
  date). Companies submit sealed bids (requested subsidy); the award weighs price, reputation,
  local rating and influence spent. Winners post a performance bond, receive milestone payments
  and pay penalties for failure. Replaces and extends vanilla subsidies.
* **Building permits.** Only large projects (airports, industry founding and expansion,
  headquarters) need a permit from the local authority. Instant with a good local rating;
  otherwise a fee and a waiting time, which influence can shorten — and a rival's influence can
  lengthen. Ordinary track and station building is never slowed down.
* **Lobbying** (legal, slow, expensive). Buys **influence**, with diminishing returns. Influence is
  spent on: tax relief, antitrust leniency, a tender bonus, permit expediting or blocking, tariff
  changes, a regulatory inspection of a rival.
* **Corruption** (illegal, fast, cheap). A bribe buys the same effects at a third of the cost and
  adds **Heat**. A yearly audit may expose it: fine of several times the bribe, reputation loss,
  loss of local influence, and a state prosecution. Generalises vanilla's "bribe the local
  authority".
* **Courts.** A lawsuit has a plaintiff, defendant, legal ground, claimed amount, evidence
  strength, a legal budget on each side and a duration of 6–18 months. Grounds arise from game
  events only: operatives caught (§5.6), breach of treaty or contract, unpaid debt, abuse of
  dominance (private antitrust action with multiplied damages). Either side may offer a
  settlement at any time. A court can grant an **injunction** — e.g. freezing a takeover bid for
  the duration of the case.

**Decisions.** Grow past the antitrust thresholds and pay for protection, or stay just under them?
Lobby patiently or bribe and hope? Sue to win, or sue to delay?

### 5.6 Security, crime and insurance

**Purpose.** Put assets at risk so that protecting them is a decision, and give companies deniable
ways to hurt each other — with consequences.

* **Background crime.** Each station and industry inherits a local crime level from its town and
  the climate (crime rises in a depression). A monthly roll may cause **cargo theft** (a few
  percent of that station's income) or petty vandalism.
* **Security is physical** (units: §5.7). Protection is a matter of *coverage on the map*:
  a **guard post** protects the station, depot or industry it is built at; a **patrol unit**
  protects every site and vehicle within its radius as it drives its route. A company-wide
  **security doctrine** (Basic / Professional / Elite) sets the quality of all its units, at a
  cost per unit. Coverage lowers incident chance *and* raises the chance of catching
  perpetrators, which produces evidence for court. An overlay shows covered and exposed assets —
  yours, and your rivals'.
* **Insurance.** Policies for cargo (theft), property (sabotage, disasters), fleet (crashes) and
  liability (damages). Premium = rate × insured value × risk modifiers (security tier, claims
  history). Deductibles; no-claims bonus; an insurer may cancel after excessive claims.
* **Covert operations** against rivals, bought through a fixer: *espionage* (reveal cash, sealed
  bids, pending takeover plans, their own covert ops), *theft ring* (skim a rival station's
  income for some months), *sabotage* (halt an industry's production, a breakdown wave at a
  depot, a station closed for repairs), *smear campaign* (reputation), *strike agitation*.
  Each has a price, a success chance reduced by the target's security, and an exposure roll.
  Exposure means evidence, a lawsuit, fines, reputation loss and Heat.
* **Counter-intelligence.** Pay to investigate an incident and identify the sponsor.

**Decisions.** How much to spend on protection versus insurance versus nothing. Whether a rival's
weak point is worth the legal tail risk. Never permanent destruction of track or vehicles —
effects are temporary and always reported to the victim, so the player is challenged rather than
griefed.

### 5.7 Diplomacy and corporate warfare

**Purpose.** Make relationships between companies explicit, tradeable and breakable.

* **Relations**: each pair of companies has a standing (for AI: an opinion score driven by
  competition overlap, past deals and hostile acts).
* **Treaties** (fixed duration, breach has a reputation cost and creates a legal ground):
  *non-aggression pact*; *trade agreement* (waive haulage tolls, preferential loans);
  *alliance* (white-knight right of first refusal in a takeover, standstill on each other's
  shares, joint tender bids); *cartel pact* (coordinated pricing on a cargo — illegal, adds Heat,
  and either member can turn informer to the antitrust authority for leniency: a deliberate
  prisoner's dilemma).
* **Corporate war**: a declared state of hostility. Covert operations against the enemy become
  cheaper and carry no public reputation penalty; both sides suffer a share-sentiment discount
  while it lasts. Ends with a negotiated peace (reparations, asset transfer, standstill).
  War is also what unlocks the offensive use of private armies (below).

#### Private armies: units on the map

Private armies are **actual units that exist, move and fight on the game map.** They are built on
OpenTTD's vehicle machinery, so they are bought in depots, follow orders, use the road network (or
fly), cost upkeep, show up in vehicle lists and are visible to every player. A raid is something
you can *watch approaching* — and intercept.

**Unit types**

| Unit | Moves | Role |
|------|-------|------|
| **Guard post** | static (built at a site) | Garrison of one station, depot or industry. Cheap, strong on defence, cannot move. |
| **Patrol** | road | Armoured vehicle on a patrol route. Protects sites and vehicles within its radius; first responder to a raid nearby. |
| **Strike team** | road | Offensive ground unit: raids, blockades, roadblocks. Cheap and strong, but needs a road to the target. |
| **Helicopter** | air | Fast, expensive, goes anywhere: reinforces a site under attack, or raids sites no road reaches. |

Armoured trains and patrol boats (rail and sea interdiction) are possible later additions on the
same framework.

**Orders.** The ordinary order list, plus: *guard* (stay and garrison), *patrol* (cycle a route),
*raid* a site, *blockade* a site, set a *roadblock* on a tile, *return to base*. That is the whole
control surface — the player decides where forces go, not how they fight.

**Combat.** Automatic and deterministic. Each unit has strength, armour (hit points), speed and
coverage radius, scaled by the company's security doctrine and the unit's veterancy. When hostile
units meet, or a raid reaches a garrisoned site, the engagement resolves in daily rounds
(formula + game RNG), with smoke, explosions and a newspaper report. A beaten unit is disabled and
must be recovered to a depot for costly repair; at zero armour it is lost.

**What force can achieve** — always temporary, never destruction of track, stations or civilian
vehicles:

* **Blockade**: an occupied station or industry handles no cargo for its owner.
* **Seizure**: cargo waiting at an occupied site is looted and sold.
* **Roadblock**: enemy vehicles are held at a tile until the block is cleared.
* **Occupation as leverage**: a site held when peace is negotiated is a bargaining chip
  (reparations or transfer of the asset in the treaty).

**Rules of engagement.** In peacetime units are defensive: they guard, patrol and detain thieves
and saboteurs. Offensive orders are only available against a company you are at **corporate war**
with. Fighting inside a town's zone draws the **state police** (NPC units) and fines for the
aggressor, softened by influence; out in the countryside nobody intervenes — geography matters.

**Limits and cost.** Force size is capped by company size and headquarters level. Every unit has a
purchase price and monthly upkeep, so a standing army is a permanent drain that must be justified
by what it protects or wins. War also depresses both sides' share prices (above).

**Fairness.** A setting disables offensive units ("peaceful competition") for servers that want
the economy without the fighting. AI companies run their forces through the same orders.

### 5.8 International trade

**Purpose.** A world beyond the map: a price-taker market that rewards reading the cycle and makes
ports strategic.

* **Trade terminals** (international ports on the coast, border terminals at the map edge) accept
  export cargo at the **world price** and supply import cargo.
* World prices follow the commodity model with larger swings and **trade shocks**. **Tariffs** per
  cargo are set by the government and can be moved by national influence (protect your own
  industry; expose a rival's).
* Port concessions are awarded by tender (§5.5).

### 5.9 Score and victory

* **Score = founder's net worth** = banked fortune + founder's stake × settled share price (while
  unlisted, the private value per share: fair value with a 5 % discount on the earnings part,
  §5.2). One function prices it, and the league, the footer and the retired founders all read it.
  Order pressure never enters it: no buyback, friendly purchase or price impact moves a score, and
  a dividend can only be paid from profits, so borrowing to bank fortune is impossible. Shown in
  the league table next to vanilla's performance rating.
* Being taken over ends your company but pays out your stake — you can lose control and still
  place well. Bankruptcy without banked dividends is the only true zero.
* Default goal: richest founder at the end year. Optional goals: reach a target net worth, last
  company standing, control a share of the world's industry.

### 5.10 AI rivals

Script AIs (NoAI) know nothing of the corporate layer, so every AI company is additionally run by a
built-in **finance director** (C++, deterministic). Once a month it reviews the company and issues
ordinary commands: list when it needs capital or a listing pays the founder, issue or buy back,
set dividends its profits cover, pick banks, invest in rivals whose dividend and sentiment outlook
promise clearly more than the fees (a share below fair value is no bargain for that alone; it holds
an investment at least a year and sells only well below its buying threshold), attempt and defend
against takeovers, buy the
industries it serves, and later lobby, bid for tenders and react to hostility. Each AI gets a **personality** (Conservative,
Opportunist, Raider; Politician with M5), drawn so that a game's AIs differ, and the directors share
an aggression setting (passive: no raids; normal: raids on AI and human companies whose founders
gave up control; aggressive: sooner and with more cash). The director never spends borrowed money
or the cash its transport business needs. The script API is extended later so script AIs can take
these decisions themselves.

*As built (M2-C2, director v2):* the director lives in the credit economy through ten rule modules run in a
fixed priority (distress, liquidity, obligations, answers, defence, capital structure, board meeting,
takeovers, lending, investments) over one budget (own money, cash at hand beyond the reserve and the
escrow, borrowing room below the personality's debt ceiling), so no two rules spend the same money. Each
personality has a debt target per phase of the cycle (conservative 10–15 % of the asset value, opportunist
10–40 %, raider 25–50 %) and a ceiling (25 / 45 / 60 %). It supplies capital in tranches when the script AI
has spent its cash and its Crown loan and the business earns more on its vehicles than the debt costs (a
bond while rates are low and the company may sell one, else the cheapest bank, Meridian only for the bold,
else a rival's loan), takes it back when cash piles up, pays down to the target late in a boom, keeps its
maturities apart and refinances them in good time, and keeps clear of Meridian's covenants. Cash-rich
directors lend idle cash to rivals that would take it (unsecured to sound ones, against shares to weaker ones;
a company that declined is not asked again for a year) and answer offers and requests on their merits; raiders borrow to build stakes, lend to weak rivals to win
them, bid for auction lots of their targets, buy companies in liquidation and launch tender offers priced
from the bankers' estimate below what control is worth to them, raising in a contest and withdrawing when
outbid; boards fight cheap bids and let shareholders decide on generous ones. Passive directors still
borrow, lend and invest but never prey. In arrears the director cures first (the Crown, holdings, the
founder's fortune) or files when nothing can pay. See DEV_NOTES "Finance director".

### 5.11 Interface

* One new main-toolbar menu, **Corporate**, opening: Stock Exchange, Banking, Industries,
  Government, Security, Diplomacy. Nothing else is added to the toolbar.
* The company finance window gains a balance-sheet view and a link to the rating breakdown.
* New news categories (Finance, Politics, Crime) with per-category display settings, as for
  vanilla news.
* Every derived number has a breakdown window ("why is my rating BBB?").
* First-time contextual tips delivered as news items when a system unlocks.

---

## 6. Feedback-loop audit

| Loop | Type | Risk | Brake built into the design |
|------|------|------|-----------------------------|
| Profit → valuation → cheap capital → growth | reinforcing | runaway leader | Antitrust thresholds; progressive tax; issuing shares dilutes the score; lenders tighten in booms |
| Market share → pricing power → profit | reinforcing | monopoly lock-in | Markup raises antitrust attention; rivals may sue; informers in cartels |
| Influence → leniency → more dominance | reinforcing | untouchable incumbent | Influence decays; lobbying has diminishing returns; rivals can lobby against |
| Debt → interest → losses → rating fall → dearer debt | reinforcing (downward) | death spiral | Crown Savings never calls; restructuring resets the spiral once; founder injection |
| Size → attack surface → security and legal cost | balancing | — | This is the intended late-game drag |
| Slump → cheap assets → buyers with cash recover first | balancing | — | Rewards prudence; creates comeback moments |
| Price below fair value → buy → price returns | balancing | sure-thing arbitrage | Sentiment returns slowly (the mood over decades, news over about two years), so waiting for it pays less than the fees; a trade's price impact is the trader's own and leaves no dip or spike behind |
| Dividend → record → multiple → score | reinforcing | pay out borrowed money or a token dividend for a higher price | Dividends only out of retained earnings; the record's bonus scales with the share of earnings paid out |
| Covert ops → retaliation → corporate war | escalating | griefing | Effects are temporary; exposure has heavy cost; war depresses both share prices |
| Army → blockades → rival's income falls → bigger army | reinforcing | military snowball | Upkeep per unit; force cap; police in towns; units are visible, so defence can be positioned; nothing is destroyed permanently |

---

## 7. Coverage of the original feature brief

| Brief item | Where | Adjustment made for the sake of the loops |
|------------|-------|-------------------------------------------|
| Transport and logistics | vanilla + pillar 1 | Unchanged; all new income depends on transported cargo |
| Share issues and trading; price development and charts | §5.2 | Public float as NPC counterparty so trading works with any player count |
| Dividends | §5.2 | Dividends bank permanent score — the central risk/reward dial |
| Hostile takeovers | §5.2 | Control threshold, tender offers, defences, antitrust review |
| Bond issues | §5.3 | Fixed-rate bullet bonds as the counterpart to variable callable loans |
| Investment in industrial enterprises | §5.4 | Direct ownership (fractional stakes deferred) |
| Buying factories, mines, refineries; income from production | §5.4 | Revenue only for transported cargo |
| Expanding production capacity | §5.4 | Capacity and modernisation investments with build time |
| Setting raw-material prices | §5.4 | Haulage terms per industry + pricing power at ≥ 50 % share |
| Vertical integration | §5.4 | Emergent from input/output accounting, not a flat bonus |
| Competing banks; variable interest rates | §5.3, §5.1 | Three banks with different behaviour under stress |
| Credit ratings | §5.3 | Transparent component breakdown |
| Loans to other players; liens on assets | §5.3 | Collateral auctions make defaults a multiplayer event |
| Insolvency and restructuring | §5.3 | Three-step ladder instead of silent bankruptcy |
| Hiring private security; protecting strategic sites | §5.6, §5.7 | Guard posts and patrol units give visible coverage on the map; doctrine sets their quality |
| Theft of cargo; sabotage of infrastructure | §5.6 | Temporary, reported effects; never permanent track destruction |
| Insurance against damage | §5.6 | Premiums respond to security and claims |
| Taxes | §5.5 | Annual, bracketed, planned-for |
| Public contracts | §5.5 | Sealed-bid tenders replacing subsidies |
| Corruption; lobbying | §5.5 | Two routes to the same favours: slow and legal, or fast with Heat |
| Building permits | §5.5 | Only large projects, never routine building |
| Antitrust authority | §5.5 | Announced thresholds, staged remedies |
| Lawsuits between companies | §5.5 | Event-based grounds, settlements, injunctions |
| Private armies; corporate wars | §5.7 | Real units on the map (guard posts, patrols, strike teams, helicopters) with automatic combat; effects are temporary |
| Diplomacy | §5.7 | Treaties incl. an unstable cartel pact |
| State regulation | §5.5 | Antitrust, permits, tariffs |
| Economic crises | §5.1 | Business cycle with leading indicators + named crises |
| International trade | §5.8 | Trade terminals, world prices, tariffs |

---

## 8. Technical architecture

### 8.1 Principles

1. **Small, tagged footprint in upstream code.** New systems live in `src/corporate/`. Upstream
   files only receive one-line calls into the module, each marked with a `// MAGNATE:` comment so
   that `git grep "MAGNATE:"` lists every touchpoint. This keeps upstream merges tractable.
2. **Functional core, imperative shell.** All formulas (pricing, rating, valuation, interest,
   tax, probabilities) are pure functions of plain input structs in `*_calc.h/.cpp` with no access
   to globals. They are unit-tested. A thin layer gathers inputs from game state and applies
   results.
3. **Determinism.** Game state changes only inside commands or game-loop timers. Integer and
   fixed-point maths only (`Money`, basis points); no floating point in game logic. `Random()` only
   in game-loop context; `InteractiveRandom()` in GUI. Pools and arrays iterated in index order.
4. **Data-driven balance.** Every tunable is a named constant in a per-system `*_balance.h` or a
   game setting — never a magic number in logic.
5. **One direction of dependency.** `calc` ← `state/logic` ← `commands` ← `gui`. Systems talk to
   each other through small query functions declared in `*_func.h` (e.g. the stock system asks the
   climate for the sentiment index; it does not read climate internals).

### 8.2 Layout

```
src/corporate/
  corporate_type.h         shared strong types: basis points, share counts, IDs
  corporate_hooks.h/.cpp   the only functions upstream code calls (company created/removed/merged,
                           periodic ticks, afterload)
  corporate_settings       game settings for the layer (toggles, difficulty)
  climate_*                §5.1   (type, calc, base, func, balance, gui)
  stock_*                  §5.2   (type, calc, base, cmd, func, balance, gui)
  bank_*, bond_*, credit_* §5.3
  industry_ownership_*     §5.4
  state_*, tender_*, court_*  §5.5
  security_*, insurance_*, covert_*  §5.6
  diplomacy_*              §5.7
  forces_*                 §5.7 units: roles, orders, coverage, combat resolution
  trade_*                  §5.8
  finance_director_*       §5.10
src/saveload/corporate_sl.cpp   fork-owned savegame chunks
src/widgets/*_widget.h          widget enums for new windows (upstream convention)
src/tests/corporate_*.cpp       unit tests for the calc layer
src/table/settings/corporate_settings.ini
docs/magnate/                   this plan, per-system notes
dev/                            build / test / smoke scripts
```

File-suffix conventions follow upstream (`_type.h`, `_base.h`, `_func.h`, `_cmd.h/.cpp`,
`_gui.cpp`), and all code follows `CODINGSTYLE.md`.

### 8.3 Integration contracts

| Concern | Rule |
|---------|------|
| **Commands** | Every player action is a `Cmd*` function registered in the command table (test + exec, `CommandType::MoneyManagement` or similar). `Commands` is a `uint8_t` enum with ~110 free slots: each system gets a small number of commands and multiplexes actions through an enum parameter. |
| **Savegames** | All fork state is stored in **fork-owned table chunks** (named fields, so fields can be added without format breaks). Upstream chunk descriptors are not modified and `SaveLoadVersion` is not bumped. A header chunk records the fork's own save version for semantic migrations. Loading a vanilla 15.x save initialises fork state to defaults. |
| **Per-company state** | Kept in fork-owned structures indexed by `CompanyID`, created and destroyed through `corporate_hooks`. `CompanyProperties` is not extended. |
| **Money** | All transfers go through the corporate ledger gateway (`ledger_func.h`): cash moves through upstream's bookkeeping as `EXPENSES_OTHER` (so the finance window, cheats and bankruptcy stay consistent) and is recorded per fork category, which also feeds quarterly earnings for operating categories. `ExpensesType` cannot be extended: the company chunk saves `yearly_expenses` as a fixed-size array. |
| **Strings** | English only, added in one contiguous block at the end of `src/lang/english.txt`. |
| **Settings** | `_settings_game.corporate.*`, with a master switch per system; exposed in a new "Corporate economy" settings page. |
| **Timers** | `IntervalTimer<TimerGameEconomy>` with explicit priorities; daily work must be O(companies), never O(map). |
| **Networking** | The fork reports its own revision string and uses its own personal directory, so it never mixes saves, configs or servers with stock OpenTTD. |
| **Units** | Private-army units reuse upstream vehicle types (road vehicles, aircraft) with a fork-owned *role*, so pathfinding, orders, depots and vehicle lists come for free; guard posts are site-bound state. Combat is a pure, unit-tested resolution function. Unit graphics are the one exception to "no new assets": a bundled sprite set, starting from the earlier "Corporate Warfare" unit sprites (`media/magnate/units/`) and base-set sprites (armoured truck, helicopter). A technical spike at the start of M6 must prove the approach before the design depends on it. |

### 8.4 Verification

* **Unit tests** (Catch2, `openttd_test`) for every calc module: boundary values, monotonicity
  (e.g. more debt never improves a rating), conservation (money paid = money received + fees).
* **Headless smoke run**: a null-video game with AI companies for several in-game years must
  finish without assertion, and save → load → save must be stable.
* **Review pass** by a fresh agent at the end of every milestone: architecture rules, determinism,
  exploit hunting (money duplication, negative amounts, overflow, acting on another company).

---

## 9. Roadmap

Each milestone is a **vertical slice**: playable, saved, tested, with AI participation and UI. A
milestone is done when its acceptance criteria hold on a clean build.

| # | Name | Delivers | Acceptance |
|---|------|----------|------------|
| **M0** | Foundation | Upstream import; Windows build and test scripts; `CLAUDE.md`; `src/corporate/` skeleton with hooks, settings page, fork savegame header, Corporate toolbar menu; own personal directory and revision string | Game builds, runs, saves and loads; vanilla save loads; unit tests and smoke run pass |
| **M1** | Going Public | Climate v1 (cycle, sentiment, base rate); share registry; IPO, issue, buyback, trading; price model with history and chart; dividends and founder fortune; stakes, disclosure, merger at > 50 %; founder net-worth league; finance director v1 | A full game can be played in which an AI lists, the player builds a stake and takes it over, and vice versa; price reacts visibly to earnings and climate |
| **M2** | Leverage | Three banks; credit rating with breakdown; variable rates; bonds; liens (framework); company-to-company loans; insolvency ladder; balance-sheet view; tender offers and debt-financed takeovers | A company can be driven through arrears → restructuring → recovery; a credit crunch is survivable with prudent finance and fatal without |
| **M3** | Industrialist | Industry ownership, valuation, purchase and sale; commodity prices; industry profit statements; capacity and modernisation investment; haulage terms; pricing power; liens on industries and collateral auctions | Owning a served chain is clearly more profitable than hauling alone, and clearly riskier in a slump |
| **M4** | Boom and Bust | Full climate: leading indicators, named crises, newspaper coverage; climate effects wired into every earlier system | Three consecutive cycles in a soak test show plausible, readable swings and no system breaks |
| **M5** | The State | Taxes; reputation; influence and lobbying; corruption and Heat; antitrust authority; tenders; permits; courts and injunctions | A dominant company is measurably slowed by the state; each remedy has a legal and an illegal answer |
| **M6** | Shadow War | Unit framework spike; **defensive units on the map** (guard posts, patrols), coverage overlay, security doctrine; background crime; insurance; covert operations; evidence → lawsuits | Attacks are profitable only against an uncovered target; coverage gaps are visible on the map; no permanent map damage |
| **M7** | Alliances and Wars | Relations, treaties, cartel pact with informer mechanic, corporate war state and peace negotiation | AI rivals form and break pacts; a war has a visible start, cost and negotiated end |
| **M8** | Private Armies | **Offensive units** (strike teams, helicopters), raid / blockade / roadblock orders, automatic combat with veterancy, state police, occupation as treaty leverage, unit sprite set, AI force management | A raid can be watched crossing the map and stopped by well-placed defence; a war is winnable by force but never cheap |
| **M9** | World Stage | Trade terminals, world prices, tariffs; scenario goals and end-of-game summary; script API for the corporate layer; onboarding tips; balance pass | A new player can learn the layer from the in-game tips alone |

Order rationale: M1 gives the fastest complete loop (earnings → price → capital → growth) on top
of data vanilla already tracks. M2 adds the risk side of capital. M3 gives capital something
physical to buy. M4 then has three systems to shake. M5–M7 add the brakes and the conflict once
there is something worth fighting over.

---

## 10. Development workflow

* **Orchestrator** (lead agent): owns this plan, writes task briefs, sequences work, verifies every
  result on a clean build, and makes all git commits.
* **Worker agents** each implement one narrowly-scoped task from a brief that names the plan
  section, the files to own, the interfaces to honour and the acceptance checks. They read
  `CLAUDE.md` first, build and test before reporting, and return a short report (what changed,
  upstream touchpoints, open issues).
* **Slice sequence** inside a milestone: (A) calc + state + commands + saveload + unit tests →
  (B) GUI + strings + news → (C) finance director + integration → (D) independent review and fixes.
  Tasks run sequentially on the main branch unless they are provably file-disjoint.
* **Git**: one commit per verified task, imperative subject line prefixed with the system
  (`Stock: add share registry and IPO command`). Upstream history is preserved; upstream releases
  are merged, never rebased over.
* **Definition of done** for a task: builds without new warnings; unit tests pass; smoke run
  passes; save/load round-trips; no magic numbers; every upstream touchpoint tagged; strings in
  English; plan or per-system notes updated if behaviour deviates from this document.

---

## 11. Balance appendix (initial values)

| Area | Parameter | Initial value |
|------|-----------|---------------|
| Stock | Founder shares at founding | 10,000 |
| Stock | IPO eligibility | 2 full financial years, positive book value |
| Stock | IPO size / discount / fee | 5–40 % of post-issue shares / 10 % / 3 % |
| Stock | Follow-on issue cap | 20 % of shares outstanding per year |
| Stock | Broker fee / monthly volume cap | 1 % / 5 % of total shares per trader and company |
| Stock | Fair value | book value + 60 % × earnings × P/E |
| Stock | Private-company discount | 5 % of the earnings part of the fair value |
| Stock | P/E by climate | Depression 6 · Recession 8 · Recovery 11 · Expansion 13 · Boom 16 |
| Stock | Market sentiment: mood / news / total | ±20 %, fades 0.6 %/month, daily noise ±0.2–0.5 % / ±10 %, fades 3 %/month / ±25 % |
| Stock | Sentiment news | dividend raise +yield added (≤ 3 %), cut −1 % − yield removed (≤ 5 %), miss −5 %; earnings vs the extrapolated trend (least squares over up to 7 quarters) beyond ±5 %: ×10 % (≤ 2.5 %); takeover speculation ±1 % per threshold; acquirer −3 % |
| Stock | Price impact of a trade | 50 % × shares / float, the trader's own, reset monthly |
| Stock | Dividend record bonus | up to 8 % of the multiple: × min(streak, 12 quarters) / 12 × min(payout, 50 %) / 50 % |
| Stock | Dividends | at most the retained earnings (and the cash) |
| Stock | Disclosure / tender / control thresholds | 5 % / 25 % / > 50 % |
| Stock | Merger buy-out premium | 15 % over market, floor at fair value |
| Stock | Gap between an issue and a buyback | 12 months |
| Climate | Phase length | 1–5 years (boom and depression shorter) |
| Climate | Base rate range | 2 – 10 %, 0.25 % monthly steps |
| Credit | Rating spread | AAA +0 % · AA +0.25 % · A +0.5 % · BBB +1 % · BB +2 % · B +4 % · CCC +8 % · CC +10 % · C +12 % · D +15 % |
| Credit | Score (0–1000) and grades | components 350/250/150/100/150; AAA ≥ 850, AA ≥ 750, A ≥ 650, BBB ≥ 550, BB ≥ 450, B ≥ 350, CCC ≥ 250, CC ≥ 150, C below, D for a default; hysteresis 20 points |
| Credit | Component scales | leverage 5 % (full) – 60 % (none); interest cover 1× – 8×; profit trend −30 % – +20 %; liquidity 0 – 6 months; track record 5 years, recovering over 3 years after arrears |
| Credit | Share valuation by grade | AAA +5 % · AA +3 % · A +1 % · BBB 0 · BB −3 % · B −7 % · CCC −12 % · CC −18 % · C −25 % · D −35 % of the multiple |
| Credit | Arrears | grade C at once, D after 3 months |
| Banks | Crown / Union / Meridian margin over base | interest setting − 5.25 % (floor 0.5 %) / +2 % / +5 % |
| Banks | Limits (total debt, share of asset value) | — (vanilla max loan) / 40 % (50 % with liens) / 60 % (80 % with liens) |
| Banks | Union line review / excess period | 12 months / 6 months |
| Banks | Meridian covenants / notice | rating ≥ CCC, leverage ≤ 70 % / 3 months |
| Climate | Credit appetite targets | Recovery 115 % · Expansion 110 % · Boom 85 % · Recession 75 % · Depression 70 % (50–125 %) |
| Credit | Bond terms | 5 / 10 / 20 years, term premium +0.5 % per step |
| Credit | Bond issue (as built M2-B1) | rating ≥ BB, listed, total debt after ≤ 50 % of asset value, fee 2 %, ≥ £50,000; early redemption premium max(1 %, 0.5 % per year left, counted in months so a leap day adds no year) |
| Credit | Loans between companies (as built M2-B1) | £10,000+, 6–120 months, base rate to base + 20 %; offers lapse after 45 days; seizure after 3 months in arrears |
| Credit | Liens (as built M2-B1) | Union: to 50 % of asset value against 50 % of the pledged value, seizes 3 months into a default; Meridian: to 80 % against 60 %, seizes at the default |
| Credit | Auctions (as built M2-B1) | open one month, sealed bids, reserve = value − 20 %, fee 2 % |
| Credit | Receivables on the lender's books | owed × recovery by the borrower's grade (100 % to BBB … 25 % at D), capped by the borrower's asset value over its net debt (M2 engineering review), or the collateral's forced-sale value, never above face |
| Credit | Restructuring haircut / lock-up | 30–50 % / 3 years |
| Credit | Restructuring (as built M2-B2) | haircut by absolute priority (not fixed); ≤ 50 % termed out, debt service ≤ 50 % of EBIT, 24–96 installments after 12 months of interest only (M2 review: the holiday was interest-free) at base + 1 %; new shares priced on the company after the settlement (no old interest, grade CCC; M2 engineering review); old shareholders keep ≥ 10 %; probation 36 months, ceiling CCC → B → BB yearly, Crown line 3 months' costs; once per 10 years; settled ≥ 28 days after a default, at once on a filing |
| Credit | Liquidation (as built M2-B2) | sale of the whole company 2 months at the auction reserve of its going-concern value; auctions 1 month; claw-back of the founder's dividends of the last 4 quarters |
| Credit | Material default (as built M2-C1) | trivial arrears ≤ max(£1,000, 1 % of a quarter's costs) collected; free holdings sold before a default; no accrual or collection during proceedings |
| Stock | Tender offers (as built M2-C1) | from 25 %; premium ≥ 10 % over the market, price ≤ where the whole float tenders (or the step over a rival; M2 review); ≥ 5 % of the shares; open 3 months; rival/raise step 3 %, 3 raises, answer window to the month after next, contest ≤ 6 months; fee 1 %, failure cost 1 %, a year's wait; public: 20 % at the reservation price + 2.5 % per 1 % premium, ≤ 95 %, noise ±10 %; loyalty = record bonus + ½ rating adjustment, ±10 %; price moves ≤ 90 % towards the offer by its chance |
| AI | Director debt target by phase (recovery / expansion / boom / recession / depression) and ceiling, of the asset value (as built M2-C2) | conservative 15/15/10/10/10 % ≤ 25 %; opportunist 40/35/10/20/30 % ≤ 45 %; raider 50/45/25/30/45 % ≤ 60 %; +5 % when aggressive |
| AI | Director credit (as built M2-C2) | a tranche of two cash reserves when the script AI spent its cash and Crown loan and earns its rate plus 5 / 3 / 0 %; bonds while the base rate ≤ 6 / 5 / 8 %; lends 40 / 25 / 0 % of spare cash (≥ 4 reserves) to BBB / BB (to B against 150 % in shares), 0.5 % below the borrower's bank; a raider lends ≤ 30 % of a B–CCC rival's value |
| AI | Director tender offers (as built M2-C2) | for 55 % on condition of control, at the lowest price the bankers give 65 % (raider) / 80 % (opportunist), never above fair + 30 % / 15 %; interest cover ≥ 3× afterwards; 12 months between deals; boards fight bids below fair + 40 / 20 / 30 % |
| Industry | Purchase premium / resale discount | +10 % / −15 % |
| Industry | Valuation multiple | 8 × trailing-year operating profit |
| Industry | Pricing-power threshold / max markup | 50 % of world production / +25 % |
| State | Corporate tax brackets | 15 % / 25 % |
| State | Antitrust watch / investigation / merger review | 50 % / 65 % / 40 % |
| State | Bribe cost versus lobbying | one third |
| Crime | Theft loss per incident | 1–5 % of station income |

---

## 12. Decisions taken and open questions

Decisions taken by default (cheap to change now, expensive later — say so if you disagree):

1. **Working title "Magnate".** Used in window titles, the personal directory and docs only; code
   uses the neutral module name `corporate`.
2. **Base version: OpenTTD 15.3** (latest stable; 16.0 is at release-candidate stage and can be
   merged when final).
3. **The company is the only actor.** There is no separate tradeable personal portfolio; the
   founder's *fortune* is score that can only be reinvested into the founder's own company.
4. **Being taken over eliminates the company** (as vanilla's buy-out does), with a payout to score.
5. **English only**; translations fall back to English strings.

Decided by the project owner:

* **Private armies are actual units on the game map**, not an abstraction (2026-11-28). See §5.7.
* **Unit artwork**: the sprite file of the earlier "Corporate Warfare" build may be reused
  (2026-11-29). It is kept in `media/magnate/units/`; base-set sprites fill any gaps.

Open questions for later milestones: fractional industry stakes; armoured trains and patrol boats; whether script AIs or the built-in director should have
priority when both want to act; multiplayer etiquette settings (e.g. disabling covert operations
or offensive units on public servers). *(Settled in the M2 review: an earnings surprise is measured
against the extrapolated trend, so steady growth is no news; a growing company's price no longer sits
above its fair value on average.)*

Findings to act on, from the M2 director simulations (eight 45-year games):

* **Idle cash keeps the credit economy small.** Script AIs accumulate far more money than they
  can spend, so they borrow little, stay rated AAA and almost never reach the insolvency ladder
  in free play. This is stock OpenTTD's late-game weakness showing through. Industry purchases
  (M3), crises (M4) and taxes (M5) are the intended answers; re-run the director simulations and
  re-tune after M3 rather than forcing distress through director rules now.
* **Merger cash timing** (decided; built in the M2 review): a company with control may count the
  target's own cash (less what it holds in escrow) towards the buy-out of the minority and the banks'
  repayment, because the merger is one transaction and the acquirer already controls that cash; an
  overdrawn target's overdraft must be covered by the acquirer's cash as well.
* **Contested tenders never arise**, because a first bidder who already holds 45–50 % cannot be
  beaten. Revisit with diplomacy (M7: white knights by treaty).

Engineering to do before M3 (M2 engineering review; industries become pledgeable assets with accounts of
their own):

* **Generalise the pledge layer first.** `AssetRef` names an issuer as a `CompanyID` saved as 8 bits and the
  commands, the collateral dialog and `LienRegistry::WithAsset()` take "issuer, shares"; an industry needs
  "kind, 32-bit id, quantity" everywhere, with a fork save version. Per-kind behaviour (transfer, describe,
  quantity step, holdings, value) belongs in `PledgeableAssetClass`; shares are still hard-coded in the debt
  shell, its news and console, the court's estate and the directors' gathering.
* **Split `debt_market.cpp`** (1,760 lines: bonds, loans, liens, auctions, restructured loans, seizure,
  removal) by instrument before liens and auctions grow.
* **Stored valuations only inside loops.** An industry's value must be a stored monthly figure (deterministic,
  no recursion); asset totals are summed by hand in six places: one `GetNonCashAssets()` first. The per-period
  vehicle table of the M2 engineering review is the pattern for per-industry accounts.
* **Previews copy whole models** (a tender preview copies four markets): measure before adding industry
  state to them, or preview on narrower copies.
* **One definition of "in arrears"** (the record's flag, live arrears, and both are used today).
* Can wait: the duplicated helpers (months between dates ×7, months per quarter ×5, the lender loop ×20, the
  news name formatters ×5); documenting that models may include other models for atomic settlements.
