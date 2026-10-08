#!/usr/bin/env python3
"""Deterministic sample-data generator for track-finance comparisons.

Household: one earner (Jordan Rivera), renting, one car.
Period: 2026-01-01 .. 2026-09-30.
Accounts: Checking, Savings (bank), Credit Card (ccard).

Outputs (next to this script):
  sample.qif          multi-account QIF (GnuCash 5.x QIF importer compatible)
  checking_sep.ofx    OFX 1.02 SGML bank statement, checking, September 2026
  statement_sep.txt   September checking statement summary (for reconcile)
  budget_2026.csv     monthly budget per expense category, Jan-Dec 2026
  transactions.csv    flat canonical ledger (full GnuCash account names) for tests

Category convention: QIF L/S lines use Quicken-style names ("Food:Groceries");
GnuCash's importer prefixes them with "Expenses:" / "Income:" (driven by the
!Type:Cat income flag), giving "Expenses:Food:Groceries". CSV files use the
full "Parent:Child" names directly.

Run:  python gen_sample.py   (re-running produces byte-identical output)
"""
from __future__ import annotations

import calendar
import csv
import datetime as dt
import hashlib
import random
from dataclasses import dataclass, field
from pathlib import Path

SEED = 20260101
OUT = Path(__file__).resolve().parent
START = dt.date(2026, 1, 1)
END = dt.date(2026, 9, 30)

CHK, SAV, CC = "Checking", "Savings", "Credit Card"
ACCOUNTS = [
    (CHK, "Bank", "First Community Bank checking ...4417"),
    (SAV, "Bank", "First Community Bank high-yield savings ...8802"),
    (CC, "CCard", "Visa Rewards card ...3391"),
]
OPENING = {CHK: 4218_37, SAV: 12_500_00, CC: -612_40}  # cents; CC negative = owed

INCOME_CATS = {
    "Salary": "Gross salary",
    "Bonus": "Annual bonus",
    "Interest": "Savings interest",
    "Other Income": "Misc income / reimbursements",
}
EXPENSE_CATS = {
    "Housing:Rent": "Monthly rent",
    "Housing:Renters Insurance": "",
    "Utilities:Electric": "",
    "Utilities:Gas": "",
    "Utilities:Water": "",
    "Utilities:Internet": "",
    "Utilities:Phone": "",
    "Food:Groceries": "",
    "Food:Dining Out": "",
    "Food:Coffee": "",
    "Auto:Fuel": "",
    "Auto:Insurance": "",
    "Auto:Maintenance": "",
    "Auto:Parking": "",
    "Subscriptions:Streaming": "",
    "Subscriptions:Software": "",
    "Subscriptions:News": "",
    "Shopping:Household": "",
    "Shopping:Clothing": "",
    "Shopping:Online": "",
    "Health:Gym": "",
    "Health:Medical": "Copays",
    "Health:Pharmacy": "",
    "Health:Insurance": "Payroll health premium",
    "Personal Care": "",
    "Entertainment": "",
    "Gifts": "",
    "Travel": "",
    "Cash": "ATM withdrawals",
    "Bank Fees": "",
    "Taxes:Federal": "Federal income tax withholding",
    "Taxes:State": "State income tax withholding",
    "Taxes:Social Security": "",
    "Taxes:Medicare": "",
}


def full_name(cat: str) -> str:
    if cat.startswith("["):
        return cat
    return ("Income:" if cat in INCOME_CATS else "Expenses:") + cat


@dataclass
class Split:
    cat: str          # category or [Account]
    amt: int          # cents, sign from the account's perspective
    memo: str = ""


@dataclass
class Txn:
    date: dt.date
    acct: str
    payee: str
    amt: int                      # cents; + inflow to acct (CC: + = payment/refund)
    cat: str = ""                 # category or [Account]; empty when split
    memo: str = ""
    num: str = ""
    splits: list[Split] = field(default_factory=list)
    bank_desc: str = ""           # how the bank describes it (OFX NAME)
    post_lag: int = 0             # days until it posts at the bank
    seq: int = 0


rng = random.Random(SEED)
txns: list[Txn] = []
_seq = 0


def add(t: Txn) -> Txn:
    global _seq
    _seq += 1
    t.seq = _seq
    txns.append(t)
    return t


def cents(lo: float, hi: float) -> int:
    return int(round(rng.uniform(lo, hi) * 100))


def months():
    for m in range(1, 10):
        yield m


def last_day(m: int) -> int:
    return calendar.monthrange(2026, m)[1]


def bizday(d: dt.date) -> dt.date:
    """Roll weekend dates back to the previous Friday (payroll style)."""
    while d.weekday() >= 5:
        d -= dt.timedelta(days=1)
    return d


def transfer(date, frm, to, amt, payee, memo="", bank_desc="", lag=0):
    """Both sides, Quicken-style; GnuCash pairs them on import."""
    add(Txn(date, frm, payee, -amt, f"[{to}]", memo, bank_desc=bank_desc, post_lag=lag))
    add(Txn(date, to, payee, amt, f"[{frm}]", memo))


def rand_days(m: int, n: int, lo: int = 1, hi: int | None = None) -> list[int]:
    hi = hi or last_day(m)
    return sorted(rng.sample(range(lo, hi + 1), n))


# ---------------------------------------------------------------- opening
for name, _, _ in ACCOUNTS:
    add(Txn(START, name, "Opening Balance", OPENING[name], f"[{name}]"))

# ---------------------------------------------------------------- checking
check_no = 1041
GROSS = 4807_69  # ~$115.4k/yr gross, paid semi-monthly


def payroll(date: dt.date, gross: int, cat: str, memo: str, desc: str):
    fed = round(gross * 0.118)
    state = round(gross * 0.046)
    ss = round(gross * 0.062)
    med = round(gross * 0.0145)
    health = 186_40 if cat == "Salary" else 0
    splits = [Split(cat, gross, memo), Split("Taxes:Federal", -fed),
              Split("Taxes:State", -state), Split("Taxes:Social Security", -ss),
              Split("Taxes:Medicare", -med)]
    if health:
        splits.append(Split("Health:Insurance", -health, "Medical/dental premium"))
    net = sum(s.amt for s in splits)
    add(Txn(date, CHK, "Northwind Analytics", net, "", memo, splits=splits,
            bank_desc=desc))


for m in months():
    # Payroll: 15th and last day, rolled back to Friday
    for day, label in ((15, "mid"), (last_day(m), "end")):
        d = bizday(dt.date(2026, m, day))
        payroll(d, GROSS, "Salary", f"Payroll {d:%b} {label}-month",
                "NORTHWIND ANALYT PAYROLL PPD")

    # Rent by check on the 1st
    add(Txn(dt.date(2026, m, 1), CHK, "Maple Court Apartments", -2150_00,
            "Housing:Rent", f"Rent {dt.date(2026, m, 1):%B}", num=str(check_no),
            bank_desc=f"CHECK {check_no}", post_lag=2))
    check_no += 1

    # Utilities (autopay)
    elec = {1: 128, 2: 117, 3: 96, 4: 78, 5: 84, 6: 121, 7: 162, 8: 171, 9: 133}[m]
    add(Txn(dt.date(2026, m, 6), CHK, "Pacific Power & Light",
            -(elec * 100 + rng.randint(0, 99)), "Utilities:Electric",
            bank_desc="PACIFIC POWER LIGHT AUTOPAY"))
    gas = {1: 92, 2: 84, 3: 66, 4: 41, 5: 29, 6: 22, 7: 19, 8: 20, 9: 26}[m]
    add(Txn(dt.date(2026, m, 9), CHK, "Cascade Natural Gas",
            -(gas * 100 + rng.randint(0, 99)), "Utilities:Gas",
            bank_desc="CASCADE NAT GAS WEB PMT"))
    if m % 2 == 0:  # water bimonthly
        add(Txn(dt.date(2026, m, 18), CHK, "City Water Utility",
                -cents(64, 88), "Utilities:Water", bank_desc="CITY OF PORTLAND WATER"))
    add(Txn(dt.date(2026, m, 12), CHK, "Comcast Xfinity", -79_99, "Utilities:Internet",
            bank_desc="COMCAST XFINITY 800-266-2278"))
    add(Txn(dt.date(2026, m, 21), CHK, "Verizon Wireless", -(84_17 if m < 6 else 89_17),
            "Utilities:Phone", bank_desc="VERIZON WIRELESS PAYMENTS"))
    add(Txn(dt.date(2026, m, 3), CHK, "Geico", -142_50, "Auto:Insurance",
            bank_desc="GEICO AUTO PAYMENT"))
    add(Txn(dt.date(2026, m, 3), CHK, "Lemonade Insurance", -14_00,
            "Housing:Renters Insurance", bank_desc="LEMONADE INS"))

    # Savings transfer on the 16th
    transfer(bizday(dt.date(2026, m, 16)), CHK, SAV, 1500_00 if m >= 4 else 1200_00,
             "Transfer to Savings", "Monthly auto-save",
             bank_desc="ONLINE TRANSFER TO SAV ...8802")

    # ATM withdrawal (1-2 per month)
    for d in rand_days(m, 1 + (m % 3 == 0), 2, 27):
        add(Txn(dt.date(2026, m, d), CHK, "ATM Withdrawal",
                -rng.choice([60_00, 80_00, 100_00, 120_00]), "Cash",
                memo="Cash", bank_desc="ATM WITHDRAWAL 1420 NE BROADWAY"))

    # A few debit-card purchases straight from checking
    for d in rand_days(m, 2, 2, 28):
        p, c, lo, hi, desc = rng.choice([
            ("Fred Meyer", "Food:Groceries", 24, 96, "DEBIT FRED-MEYER #0371"),
            ("Walgreens", "Health:Pharmacy", 9, 38, "DEBIT WALGREENS #4412"),
            ("Powell's Books", "Entertainment", 14, 48, "DEBIT POWELLS BOOKS"),
            ("Great Clips", "Personal Care", 22, 32, "DEBIT GREAT CLIPS #8821"),
        ])
        add(Txn(dt.date(2026, m, d), CHK, p, -cents(lo, hi), c, bank_desc=desc,
                post_lag=rng.choice([1, 1, 2])))

    # Savings interest (last day)
    add(Txn(dt.date(2026, m, last_day(m)), SAV, "Interest Paid", 0, "Interest",
            memo="Monthly interest"))  # amount filled later from balance

# Bonus (March 13) - split
payroll(dt.date(2026, 3, 13), 6000_00, "Bonus", "2025 annual bonus",
        "NORTHWIND ANALYT BONUS PPD")
# Park most of the bonus in savings
transfer(dt.date(2026, 3, 16), CHK, SAV, 3000_00, "Transfer to Savings", "Bonus to savings",
         bank_desc="ONLINE TRANSFER TO SAV ...8802")
# Gym membership by debit monthly
for m in months():
    add(Txn(dt.date(2026, m, 5), CHK, "Rose City Climbing Gym", -69_00, "Health:Gym",
            bank_desc="ROSE CITY CLIMBING ACH"))
# A one-off check: car repair in May; birthday gift check in Sep (outstanding at stmt)
add(Txn(dt.date(2026, 5, 19), CHK, "Eastside Auto Repair", -684_22, "Auto:Maintenance",
        "Brakes + rotors", num=str(check_no), bank_desc=f"CHECK {check_no}", post_lag=3))
check_no += 1
add(Txn(dt.date(2026, 9, 28), CHK, "Alex Rivera", -150_00, "Gifts",
        "Birthday gift", num=str(check_no), bank_desc=f"CHECK {check_no}", post_lag=5))
check_no += 1
# Expense reimbursement from employer (June)
add(Txn(dt.date(2026, 6, 24), CHK, "Northwind Analytics", 412_86, "Other Income",
        "Conference travel reimbursement", bank_desc="NORTHWIND ANALYT EXP REIMB"))
# Vacation funded from savings (July)
transfer(dt.date(2026, 7, 6), SAV, CHK, 2000_00, "Transfer from Savings",
         "Vacation funds")

# ---------------------------------------------------------------- credit card
GROCERS = [("Trader Joe's", 38, 120), ("Safeway", 25, 140), ("New Seasons Market", 30, 110),
           ("Whole Foods Market", 20, 95)]
DINING = [("Chipotle", 11, 19), ("Pok Pok Noi", 28, 64), ("Pizza Schmizza", 18, 42),
          ("Lardo", 14, 31), ("Andina", 68, 142), ("Thai Peacock", 24, 58),
          ("Burgerville", 10, 24), ("DoorDash", 26, 52)]
COFFEE = [("Stumptown Coffee", 4.5, 12), ("Starbucks", 5, 14), ("Coava Coffee", 4.5, 11)]
FUEL = [("Shell", 38, 62), ("Chevron", 40, 66), ("Costco Gas", 36, 58)]
MISC = [("Target", "Shopping:Household", 18, 96), ("REI", "Shopping:Clothing", 35, 180),
        ("Uniqlo", "Shopping:Clothing", 25, 110), ("Home Depot", "Shopping:Household", 15, 140),
        ("AMC Theatres", "Entertainment", 16, 42), ("Moda Center Box Office", "Entertainment", 45, 160),
        ("SmartPark", "Auto:Parking", 6, 18), ("Ulta Beauty", "Personal Care", 18, 60)]
SUBS = [(4, "Netflix", "Subscriptions:Streaming", 15_49), (7, "Spotify", "Subscriptions:Streaming", 11_99),
        (11, "Apple iCloud", "Subscriptions:Software", 2_99),
        (14, "New York Times", "Subscriptions:News", 17_00),
        (22, "Adobe Creative Cloud", "Subscriptions:Software", 22_99)]

for m in months():
    nd = last_day(m)
    for d in rand_days(m, rng.randint(7, 9)):
        p, lo, hi = rng.choice(GROCERS)
        add(Txn(dt.date(2026, m, d), CC, p, -cents(lo, hi), "Food:Groceries"))
    for d in rand_days(m, rng.randint(6, 9)):
        p, lo, hi = rng.choice(DINING)
        add(Txn(dt.date(2026, m, d), CC, p, -cents(lo, hi), "Food:Dining Out"))
    for d in rand_days(m, rng.randint(4, 6)):
        p, lo, hi = rng.choice(COFFEE)
        add(Txn(dt.date(2026, m, d), CC, p, -cents(lo, hi), "Food:Coffee"))
    for d in rand_days(m, rng.randint(3, 4)):
        p, lo, hi = rng.choice(FUEL)
        add(Txn(dt.date(2026, m, d), CC, p, -cents(lo, hi), "Auto:Fuel"))
    for d in rand_days(m, rng.randint(2, 4)):
        add(Txn(dt.date(2026, m, d), CC, "Amazon", -cents(12, 85), "Shopping:Online",
                memo=rng.choice(["Household supplies", "Phone charger", "Books",
                                 "Kitchen items", "Gift", "Vitamins", "Cables"])))
    for d in rand_days(m, rng.randint(2, 4)):
        p, c, lo, hi = rng.choice(MISC)
        add(Txn(dt.date(2026, m, d), CC, p, -cents(lo, hi), c))
    for day, p, c, a in SUBS:
        add(Txn(dt.date(2026, m, min(day, nd)), CC, p, -a, c))
    # Costco run with a split (groceries + household), every other month
    if m % 2 == 1:
        g, h = cents(110, 190), cents(40, 95)
        add(Txn(dt.date(2026, m, rng.randint(8, 26)), CC, "Costco", -(g + h), "",
                "Monthly stock-up", splits=[Split("Food:Groceries", -g, "Food"),
                                            Split("Shopping:Household", -h, "Paper goods, detergent")]))

# Medical copays
add(Txn(dt.date(2026, 2, 17), CC, "Providence Medical Group", -40_00, "Health:Medical", "Office visit copay"))
add(Txn(dt.date(2026, 7, 9), CC, "Providence Medical Group", -40_00, "Health:Medical", "Office visit copay"))
add(Txn(dt.date(2026, 8, 26), CC, "Pacific Dental", -75_00, "Health:Medical", "Dental cleaning copay"))
# Target split: groceries + clothing + pharmacy
add(Txn(dt.date(2026, 4, 11), CC, "Target", -138_47, "", "Weekend run",
        splits=[Split("Food:Groceries", -52_18), Split("Shopping:Clothing", -64_30, "Kids socks / tees"),
                Split("Health:Pharmacy", -21_99, "Allergy meds")]))
# Amazon refund
add(Txn(dt.date(2026, 5, 14), CC, "Amazon", 49_99, "Shopping:Online", "Refund - returned headphones"))
# Travel (July vacation), gifts in Dec-ish -> here a Mother's Day gift in May
add(Txn(dt.date(2026, 7, 8), CC, "Alaska Airlines", -612_40, "Travel", "PDX-SFO round trip x2"))
add(Txn(dt.date(2026, 7, 17), CC, "Hotel Zephyr", -748_20, "Travel", "3 nights"))
add(Txn(dt.date(2026, 7, 19), CC, "Lyft", -38_74, "Travel"))
add(Txn(dt.date(2026, 5, 7), CC, "1-800-Flowers", -64_99, "Gifts", "Mother's Day"))
# Annual fee
add(Txn(dt.date(2026, 3, 20), CC, "Annual Membership Fee", -95_00, "Bank Fees"))


# Credit-card payments: statement closes on the 20th, full balance paid on the 25th
def bal_through(acct: str, d: dt.date) -> int:
    return sum(t.amt for t in txns if t.acct == acct and t.date <= d)


for m in months():
    close = dt.date(2026, m, 20)
    stmt = -bal_through(CC, close)
    if stmt > 0:
        transfer(dt.date(2026, m, 25), CHK, CC, stmt, "Visa Card Payment",
                 f"Statement closing {close:%m/%d}", bank_desc="VISA CARD ONLINE PMT", lag=1)

# Savings interest: 3.75% APY-ish on average daily balance approximated by
# month-start balance (computed in date order, deterministic)
for t in sorted((t for t in txns if t.acct == SAV and t.payee == "Interest Paid"),
                key=lambda t: t.date):
    bal = bal_through(SAV, t.date.replace(day=1) - dt.timedelta(days=1)) if t.date.month > 1 else OPENING[SAV]
    t.amt = round(bal * 0.0375 / 12)

txns.sort(key=lambda t: (t.date, t.seq))


# ---------------------------------------------------------------- writers
def money(c: int) -> str:
    s = "-" if c < 0 else ""
    c = abs(c)
    return f"{s}{c // 100}.{c % 100:02d}"


def write_qif():
    L = ["!Option:AutoSwitch", "!Account"]
    for n, ty, desc in ACCOUNTS:
        L += [f"N{n}", f"T{ty}", f"D{desc}", "^"]
    L += ["!Clear:AutoSwitch"]
    # Category list with income/expense flags (drives GnuCash Income:/Expenses: mapping)
    L += ["!Type:Cat"]
    for c, d in INCOME_CATS.items():
        L += [f"N{c}", f"D{d}" if d else "D", "I", "^"]
    for c, d in EXPENSE_CATS.items():
        L += [f"N{c}", f"D{d}" if d else "D", "E", "^"]
    for n, ty, desc in ACCOUNTS:
        L += ["!Account", f"N{n}", f"T{ty}", f"D{desc}", "^", f"!Type:{ty}"]
        for t in (t for t in txns if t.acct == n):
            L.append(f"D{t.date.month:02d}/{t.date.day:02d}/{t.date.year}")
            L.append(f"T{money(t.amt)}")
            L.append(f"U{money(t.amt)}")
            # Through August is reconciled; September left uncleared for reconcile tests
            if t.date + dt.timedelta(days=t.post_lag) <= dt.date(2026, 8, 31):
                L.append("CX")
            if t.num:
                L.append(f"N{t.num}")
            L.append(f"P{t.payee}")
            if t.memo:
                L.append(f"M{t.memo}")
            if t.splits:
                L.append(f"L{t.splits[0].cat}")
                for s in t.splits:
                    L.append(f"S{s.cat}")
                    if s.memo:
                        L.append(f"E{s.memo}")
                    L.append(f"${money(s.amt)}")
            else:
                L.append(f"L{t.cat}")
            L.append("^")
    (OUT / "sample.qif").write_text("\n".join(L) + "\n", encoding="utf-8", newline="\r\n")


def fitid(t: Txn) -> str:
    h = hashlib.sha1(f"{SEED}:{t.seq}:{t.date}:{t.amt}".encode()).hexdigest()[:10].upper()
    return f"2026{t.date:%m%d}{h}"


def sep_bank_items():
    """Checking items as the bank sees them for the Sep 1-30 statement period."""
    lo, hi = dt.date(2026, 9, 1), dt.date(2026, 9, 30)
    items = []
    for t in txns:
        if t.acct != CHK or t.payee == "Opening Balance":
            continue
        posted = t.date + dt.timedelta(days=t.post_lag)
        if lo <= posted <= hi:
            items.append((posted, t))
    return items


def write_ofx_and_statement():
    open_bal = bal_through(CHK, dt.date(2026, 8, 31))
    # Sanity: no August item posts in September (keeps opening balance = register Aug 31)
    late = [t for t in txns if t.acct == CHK and t.date.month == 8
            and (t.date + dt.timedelta(days=t.post_lag)).month == 9]
    items = sep_bank_items()
    # Include late-August items that posted in September in the bank's list,
    # and back them out of the opening balance.
    for t in late:
        open_bal -= t.amt
    # One bank-only item absent from the register: overdraft-protection courtesy
    # credit? Use a realistic small one: ATM fee rebate.
    rebate = Txn(dt.date(2026, 9, 30), CHK, "ATM Fee Rebate", 3_00, "Bank Fees")
    rebate.seq = 99999
    rebate.bank_desc = "ATM FEE REBATE"
    items.append((rebate.date, rebate))
    items.sort(key=lambda x: (x[0], x[1].seq))
    close_bal = open_bal + sum(t.amt for _, t in items)

    def ofxdate(d: dt.date) -> str:
        return f"{d:%Y%m%d}120000[-7:PDT]"

    body = []
    for posted, t in items:
        ttype = "CREDIT" if t.amt > 0 else "DEBIT"
        if t.num:
            ttype = "CHECK"
        elif t.payee == "ATM Withdrawal":
            ttype = "ATM"
        elif "PAYROLL" in t.bank_desc or "BONUS" in t.bank_desc:
            ttype = "DIRECTDEP"
        elif t.cat.startswith("[") or "AUTOPAY" in t.bank_desc or "ACH" in t.bank_desc:
            ttype = "XFER" if t.cat.startswith("[") else "DIRECTDEBIT"
        elif t.bank_desc.startswith("DEBIT "):
            ttype = "POS"
        body += ["<STMTTRN>", f"<TRNTYPE>{ttype}", f"<DTPOSTED>{ofxdate(posted)}",
                 f"<DTUSER>{ofxdate(t.date)}", f"<TRNAMT>{money(t.amt)}",
                 f"<FITID>{fitid(t)}"]
        if t.num:
            body.append(f"<CHECKNUM>{t.num}")
        body.append(f"<NAME>{(t.bank_desc or t.payee.upper())[:32]}")
        if t.memo and not t.num:
            body.append(f"<MEMO>{t.memo[:64]}")
        body.append("</STMTTRN>")

    hdr = ["OFXHEADER:100", "DATA:OFXSGML", "VERSION:102", "SECURITY:NONE",
           "ENCODING:USASCII", "CHARSET:1252", "COMPRESSION:NONE", "OLDFILEUID:NONE",
           "NEWFILEUID:NONE", ""]
    ofx = ["<OFX>", "<SIGNONMSGSRSV1>", "<SONRS>", "<STATUS>", "<CODE>0", "<SEVERITY>INFO",
           "</STATUS>", "<DTSERVER>20261001083000[-7:PDT]", "<LANGUAGE>ENG",
           "<FI>", "<ORG>First Community Bank", "<FID>10898", "</FI>", "</SONRS>",
           "</SIGNONMSGSRSV1>", "<BANKMSGSRSV1>", "<STMTTRNRS>", "<TRNUID>1001",
           "<STATUS>", "<CODE>0", "<SEVERITY>INFO", "</STATUS>", "<STMTRS>",
           "<CURDEF>USD", "<BANKACCTFROM>", "<BANKID>123006800", "<ACCTID>5550004417",
           "<ACCTTYPE>CHECKING", "</BANKACCTFROM>", "<BANKTRANLIST>",
           "<DTSTART>20260901000000[-7:PDT]", "<DTEND>20260930235959[-7:PDT]",
           *body, "</BANKTRANLIST>", "<LEDGERBAL>", f"<BALAMT>{money(close_bal)}",
           "<DTASOF>20260930235959[-7:PDT]", "</LEDGERBAL>", "<AVAILBAL>",
           f"<BALAMT>{money(close_bal)}", "<DTASOF>20260930235959[-7:PDT]",
           "</AVAILBAL>", "</STMTRS>", "</STMTTRNRS>", "</BANKMSGSRSV1>", "</OFX>"]
    (OUT / "checking_sep.ofx").write_text("\r\n".join(hdr + ofx) + "\r\n", encoding="ascii")

    deposits = [t for _, t in items if t.amt > 0]
    withdrawals = [t for _, t in items if t.amt < 0]
    sep_reg = [t for t in txns if t.acct == CHK and t.date.month == 9]
    posted_ids = {t.seq for _, t in items}
    outstanding = [t for t in sep_reg if t.seq not in posted_ids]
    reg_close = bal_through(CHK, END)
    s = [
        "First Community Bank - Checking ...4417 - Statement Summary",
        "Statement period:        2026-09-01 to 2026-09-30",
        f"Opening balance:         {money(open_bal)}",
        f"Deposits/credits:        {len(deposits)} items, {money(sum(t.amt for t in deposits))}",
        f"Withdrawals/debits:      {len(withdrawals)} items, {money(sum(t.amt for t in withdrawals))}",
        f"Closing balance:         {money(close_bal)}",
        f"Number of items:         {len(items)}",
        "",
        "Reconcile notes (not printed on a real statement):",
        f"  Register (QIF) balance at 2026-09-30: {money(reg_close)}",
        f"  Bank-only item to add: 2026-09-30 ATM FEE REBATE +3.00 (Expenses:Bank Fees)",
        "  Register items outstanding at statement end:",
        *[f"    {t.date} {t.num or '':>5} {t.payee:<28} {money(t.amt):>10}" for t in outstanding],
        f"  Check: register {money(reg_close)} + bank-only 3.00 - outstanding "
        f"{money(sum(t.amt for t in outstanding))} = {money(reg_close + 300 - sum(t.amt for t in outstanding))}",
    ]
    assert reg_close + 300 - sum(t.amt for t in outstanding) == close_bal, "reconcile mismatch"
    (OUT / "statement_sep.txt").write_text("\n".join(s) + "\n", encoding="utf-8")
    return open_bal, close_bal, len(items), outstanding


def write_budget():
    base = {  # monthly dollars
        "Housing:Rent": 2150, "Housing:Renters Insurance": 14,
        "Utilities:Electric": None, "Utilities:Gas": None, "Utilities:Water": 40,
        "Utilities:Internet": 80, "Utilities:Phone": 90,
        "Food:Groceries": 800, "Food:Dining Out": 350, "Food:Coffee": 45,
        "Auto:Fuel": 200, "Auto:Insurance": 143, "Auto:Maintenance": 75, "Auto:Parking": 20,
        "Subscriptions:Streaming": 28, "Subscriptions:Software": 26, "Subscriptions:News": 17,
        "Shopping:Household": 120, "Shopping:Clothing": 90, "Shopping:Online": 150,
        "Health:Gym": 69, "Health:Medical": 40, "Health:Pharmacy": 25,
        "Personal Care": 50, "Entertainment": 100, "Gifts": 60, "Travel": 150,
        "Cash": 150, "Bank Fees": 0,
    }
    elec = [130, 120, 100, 85, 85, 120, 165, 170, 135, 95, 110, 135]
    gas = [95, 85, 70, 45, 30, 25, 20, 20, 30, 50, 75, 95]
    rows = []
    for c, v in base.items():
        vals = [v] * 12
        if c == "Utilities:Electric":
            vals = elec
        elif c == "Utilities:Gas":
            vals = gas
        elif c == "Gifts":
            vals = [40, 60, 40, 40, 100, 40, 40, 40, 60, 40, 80, 400]
        elif c == "Travel":
            vals = [0, 0, 150, 0, 0, 200, 1400, 0, 0, 0, 350, 600]
        elif c == "Bank Fees":
            vals = [0, 0, 95] + [0] * 9
        rows.append([full_name(c)] + [f"{x:.2f}" for x in vals])
    with open(OUT / "budget_2026.csv", "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["category"] + [calendar.month_abbr[i] for i in range(1, 13)])
        w.writerows(rows)


def write_csv():
    with open(OUT / "transactions.csv", "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["id", "date", "account", "num", "payee", "memo", "amount",
                    "category", "split_index", "split_amount", "split_memo"])
        for t in txns:
            parts = t.splits or [Split(t.cat, t.amt, "")]
            for i, s in enumerate(parts):
                cat = s.cat[1:-1] if s.cat.startswith("[") else full_name(s.cat)
                if s.cat.startswith("["):
                    cat = "Equity:Opening Balances" if s.cat == f"[{t.acct}]" else f"[{cat}]"
                w.writerow([t.seq, t.date.isoformat(), t.acct, t.num, t.payee, t.memo,
                            money(t.amt), cat, i if t.splits else "", money(s.amt),
                            s.memo])


def report(open_bal, close_bal, nitems, outstanding):
    print("Transactions per account (QIF records incl. opening balance):")
    for n, _, _ in ACCOUNTS:
        cnt = sum(1 for t in txns if t.acct == n)
        print(f"  {n:<12} {cnt:4d}   ending {money(bal_through(n, END)):>10}")
    pairs = sum(1 for t in txns if t.cat.startswith("[") and t.payee != "Opening Balance") // 2
    print(f"  total records {len(txns)}  (transfer pairs: {pairs}, unique txns: {len(txns) - pairs})")
    # minimum balances
    for n, _, _ in ACCOUNTS:
        bal, lo, lod = 0, 10**12, None
        for t in txns:
            if t.acct == n:
                bal += t.amt
                if bal < lo:
                    lo, lod = bal, t.date
        print(f"  min {n:<12} {money(lo):>10} on {lod}")
    for m in months():
        print(f"  CC balance after payment {m:02d}/25: {money(bal_through(CC, dt.date(2026, m, 25)))}")
    print(f"Sep stmt: open {money(open_bal)} close {money(close_bal)} items {nitems} "
          f"outstanding {len(outstanding)}")


def check_splits():
    for t in txns:
        if t.splits:
            assert sum(s.amt for s in t.splits) == t.amt, t


if __name__ == "__main__":
    check_splits()
    write_qif()
    ob, cb, n, outst = write_ofx_and_statement()
    write_budget()
    write_csv()
    report(ob, cb, n, outst)
