#!/usr/bin/env python3
"""Summarise soak runs of dev/soak.sh: one row per run with what the corporate layer did.

Usage (from the repository root):
    python dev/soak_summary.py build/soak/<run> [build/soak/<run> ...]
    python dev/soak_summary.py --pair build/soak/<new run> build/soak/<baseline run> ...

Counts come from the corporate debug log at level 1 (newgame.log): bond issues, loans between companies made
and defaulted on (a payment missed), auctions that drew a winning bid, arrears started, restructurings settled,
liquidations, tender offers launched, succeeded and contested (rival offers), mergers, the credit grades of
the last year, and the founders' net worth at the end (living founders and those who retired).
With --pair, every second run is the baseline of the one before it and the table shows the net worth ratio.
"""

import re
import sys
from collections import Counter, defaultdict
from pathlib import Path

GRADES = ["AAA", "AA", "A", "BBB", "BB", "B", "CCC", "CC", "C", "D"]
MONEY = re.compile(r"^(-?)(\d+)(?:\.(\d))?([kM]?)$")


def parse_money(text):
    """Parse a FormatLogMoney() amount: 8500, 120k, -1.3M."""
    match = MONEY.match(text.strip().rstrip(","))
    if not match:
        return 0
    sign, whole, tenth, unit = match.groups()
    value = int(whole) + (int(tenth) / 10 if tenth else 0)
    value *= {"": 1, "k": 1_000, "M": 1_000_000}[unit]
    return -value if sign else value


def read_meta(run):
    meta = {}
    path = run / "soak.txt"
    if path.exists():
        for line in path.read_text().splitlines():
            key, _, value = line.partition(" ")
            meta[key] = value
    return meta


def summarise(run):
    run = Path(run)
    log = (run / "newgame.log").read_text(encoding="utf-8", errors="replace").splitlines()
    meta = read_meta(run)
    counts = Counter()
    missed_loans = set()
    contested_targets = set()
    tender_targets = set()
    grades_by_year = defaultdict(dict)
    worth_by_year = defaultdict(dict)
    founders_line = {}
    retired = 0.0
    director_actions = Counter()
    phase_by_year = {}
    debt_by_year = defaultdict(float)
    worth_by_personality = defaultdict(dict)
    for line in log:
        text = line.split("] ", 2)[-1] if "] " in line else line
        if "Debt: company" in text:
            if " issues bond " in text:
                counts["bonds"] += 1
            elif " borrows loan " in text:
                counts["loans"] += 1
            elif " misses a payment of #" in text and ", company " in text.split(":", 2)[1]:
                missed = re.search(r"company (\d+) misses a payment of #(\d+)", text)
                if missed:
                    missed_loans.add(missed.groups())
            elif re.search(r"claim settled by the court: #\d+, company \d+", text) or " lender keeps collateral of loan" in text:
                counts["loan_defaults"] += 1
            elif " collateral seized under lien" in text:
                counts["seizures"] += 1
            elif " auction won:" in text:
                counts["auctions_won"] += 1
            elif " auction opened:" in text:
                counts["auctions"] += 1
        elif text.startswith("Bank: company") and re.search(r"Bank: company \d+: arrears ", text):
            counts["arrears"] += 1
        elif text.startswith("Insolvency: company"):
            if " restructuring settled" in text:
                counts["restructurings"] += 1
            elif " liquidation opened" in text:
                counts["liquidations"] += 1
            elif " files for restructuring" in text:
                counts["filings"] += 1
        elif text.startswith("Tender: company"):
            target = re.search(r"for company (\d+)", text)
            if " launches offer " in text:
                counts["tenders"] += 1
                if target:
                    tender_targets.add(target.group(1))
            elif " launches a rival offer " in text:
                counts["tenders"] += 1
                counts["rival_offers"] += 1
                if target:
                    contested_targets.add(target.group(1))
            elif " offer succeeded:" in text:
                counts["tender_success"] += 1
            elif " raises offer " in text:
                counts["raises"] += 1
        elif text.startswith("Stock: company") and " merges company " in text:
            counts["mergers"] += 1
        elif text.startswith("Stock: company") and " closed (" in text:
            match = re.search(r"retires with (-?[\d.]+[kM]?)", text)
            if match:
                retired += parse_money(match.group(1))
        elif text.startswith("Insolvency: company") and " sold as a whole" in text:
            counts["sold_whole"] += 1
        credit = re.match(r"Credit (\d{4}): company (\d+) (AAA|AA|A|BBB|BB|B|CCC|CC|C|D) score", text)
        if credit:
            grades_by_year[int(credit.group(1))][credit.group(2)] = credit.group(3)
        director = re.match(r"Director (\d{4}): company (\d+) .* net worth (-?[\d.]+[kM]?),", text)
        if director:
            worth_by_year[int(director.group(1))][director.group(2)] = parse_money(director.group(3))
        founders = re.match(r"Director (\d{4}): founders' net worth (-?[\d.]+[kM]?) \(living", text)
        if founders:
            founders_line[int(founders.group(1))] = parse_money(founders.group(2))
        climate = re.match(r"Climate (\d{4}): (\w+) ", text)
        if climate:
            phase_by_year[int(climate.group(1))] = climate.group(2)
        debt = re.match(r"Director (\d{4}): company (\d+) \((\w+),.*; rated \w+, debt .* \(union (-?[\d.]+[kM]?), meridian (-?[\d.]+[kM]?), bonds \d+ of (-?[\d.]+[kM]?), owes companies (-?[\d.]+[kM]?), lent", text)
        if debt:
            year = int(debt.group(1))
            debt_by_year[year] += sum(parse_money(debt.group(i)) for i in range(4, 8))
            worth = re.search(r"net worth (-?[\d.]+[kM]?),", text)
            if worth:
                worth_by_personality[debt.group(3)][year] = worth_by_personality[debt.group(3)].get(year, 0) + parse_money(worth.group(1))
        action = re.match(r"Director (\d+) \((\w+)\): (\w+)", text)
        if action:
            director_actions[(action.group(2), action.group(3))] += 1
    last_year = max(grades_by_year) if grades_by_year else None
    spread = Counter(grades_by_year[last_year].values()) if last_year else Counter()
    years_seen = sorted(set(grades_by_year) | set(worth_by_year))
    rating_years = Counter()
    for year in grades_by_year:
        for grade in grades_by_year[year].values():
            rating_years[grade] += 1
    worth_year = max(worth_by_year) if worth_by_year else None
    if worth_year in founders_line:
        net_worth = founders_line[worth_year]
    else:
        net_worth = sum(worth_by_year[worth_year].values()) + retired if worth_year else 0
    return {
        "run": run.name,
        "seed": meta.get("seed", "?"),
        "ais": meta.get("ais", "?"),
        "map": meta.get("map", "?"),
        "aggression": {"0": "passive", "1": "normal", "2": "aggressive"}.get(meta.get("aggression", ""), "?"),
        "years": f"{years_seen[0]}-{years_seen[-1]}" if years_seen else "?",
        "bonds": counts["bonds"],
        "loans": counts["loans"],
        "loan_defaults": f"{len(missed_loans)}/{counts['loan_defaults']}",
        "auctions": f"{counts['auctions_won']}/{counts['auctions']}",
        "arrears": counts["arrears"],
        "restructurings": counts["restructurings"],
        "liquidations": counts["liquidations"],
        "tenders": f"{counts['tenders']}/{counts['tender_success']}/{len(contested_targets)}",
        "mergers": counts["mergers"],
        "spread": " ".join(f"{grade}:{spread[grade]}" for grade in GRADES if spread[grade]),
        "rating_years": " ".join(f"{grade}:{rating_years[grade]}" for grade in GRADES if rating_years[grade]),
        "net_worth": net_worth,
        "actions": director_actions,
        "debt_by_phase": debt_by_phase(phase_by_year, debt_by_year),
        "worth_by_personality": {p: years[max(years)] for p, years in worth_by_personality.items() if years},
    }


def debt_by_phase(phase_by_year, debt_by_year):
    """Average debt besides the Crown loan (all companies together) in the years of each phase of the cycle."""
    totals = defaultdict(list)
    for year, debt in debt_by_year.items():
        if year in phase_by_year:
            totals[phase_by_year[year]].append(debt)
    return {phase: sum(values) / len(values) for phase, values in totals.items()}


def format_money(value):
    if abs(value) >= 1_000_000:
        return f"{value / 1_000_000:.1f}M"
    if abs(value) >= 1_000:
        return f"{value / 1_000:.0f}k"
    return f"{value:.0f}"


def main(args):
    pair = args and args[0] == "--pair"
    runs = args[1:] if pair else args
    rows = [summarise(run) for run in runs]
    columns = ["run", "seed", "ais", "map", "aggression", "years", "bonds", "loans", "loan_defaults", "auctions", "arrears", "restructurings", "liquidations", "tenders", "mergers", "spread", "net_worth"]
    header = "| " + " | ".join(columns + (["vs baseline"] if pair else [])) + " |"
    print(header)
    print("|" + "---|" * (len(columns) + (1 if pair else 0)))
    for index, row in enumerate(rows):
        if pair and index % 2 == 1:
            continue
        cells = [format_money(row[c]) if c == "net_worth" else str(row[c]) for c in columns]
        if pair and index + 1 < len(rows):
            base = rows[index + 1]["net_worth"]
            cells.append(f"{format_money(base)} ({row['net_worth'] / base:.2f}x)" if base else "?")
        print("| " + " | ".join(cells) + " |")
    print()
    print("loan_defaults = loans with a missed payment / loans the court settled or whose collateral the lender kept,")
    print("auctions = won/opened, tenders = launched/succeeded/contested targets, spread = grades of the last year")
    for row in rows:
        print(f"{row['run']}: rating-years {row['rating_years']}")
        phases = ["Recovery", "Expansion", "Boom", "Recession", "Depression"]
        print("   debt besides the Crown by phase: " + ", ".join(f"{p} {format_money(row['debt_by_phase'][p])}" for p in phases if p in row['debt_by_phase']))
        print("   net worth by personality (last year): " + ", ".join(f"{p} {format_money(v)}" for p, v in sorted(row['worth_by_personality'].items())))
        top = sorted(row["actions"].items(), key=lambda item: -item[1])
        print("   " + ", ".join(f"{p} {verb} {n}" for (p, verb), n in top[:24]))


if __name__ == "__main__":
    main(sys.argv[1:])
