#!/usr/bin/env python3
"""Generates the sample receipts, bills and statements in data/receipts/ (Pillow).

The fixture attaches them to transactions of the same amount (see addAttachments in
src/core/Fixture.cpp); no amount in the book changes. Run once; the outputs are committed.
"""
import os
import random

from PIL import Image, ImageDraw, ImageFilter, ImageFont

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "receipts")
FONTS = r"C:\Windows\Fonts"


def font(name, size):
    return ImageFont.truetype(os.path.join(FONTS, name), size)


MONO = lambda s: font("consola.ttf", s)
MONOB = lambda s: font("consolab.ttf", s)
SANS = lambda s: font("arial.ttf", s)
SANSB = lambda s: font("arialbd.ttf", s)


def torn_receipt(lines, width=380, logo=None, logo_color=(0, 0, 0), seed=1, out=None, bg=(232, 230, 226)):
    """A thermal-paper receipt on a light background, torn top and bottom edges."""
    rnd = random.Random(seed)
    lh = 22
    h = 70 + len(lines) * lh + (60 if logo else 0) + 40
    W, H = width + 60, h + 40
    img = Image.new("RGB", (W, H), bg)
    paper = Image.new("L", (W, H), 0)
    pd = ImageDraw.Draw(paper)
    top, bot = 20, H - 20
    pts = [(30, top)]
    x = 30
    while x < 30 + width:
        x += rnd.randint(6, 12)
        pts.append((min(x, 30 + width), top + rnd.randint(-4, 4)))
    pts.append((30 + width, bot))
    x = 30 + width
    while x > 30:
        x -= rnd.randint(6, 12)
        pts.append((max(x, 30), bot + rnd.randint(-4, 4)))
    pd.polygon(pts, fill=255)
    shadow = paper.filter(ImageFilter.GaussianBlur(6))
    img.paste((205, 202, 196), (3, 5), shadow.point(lambda v: int(v * 0.55)))
    img.paste((253, 252, 249), (0, 0), paper)
    d = ImageDraw.Draw(img)
    y = top + 26
    cx = 30 + width // 2
    if logo:
        f = SANSB(30)
        tw = d.textlength(logo, font=f)
        d.text((cx - tw / 2, y), logo, font=f, fill=logo_color)
        y += 56
    for ln in lines:
        style = "n"
        if isinstance(ln, tuple):
            ln, style = ln
        f = MONOB(17) if style in ("b", "cb") else MONO(16)
        if style in ("c", "cb"):
            tw = d.textlength(ln, font=f)
            d.text((cx - tw / 2, y), ln, font=f, fill=(38, 38, 38))
        elif style == "r":  # label .... amount
            left, right = ln.split("|")
            d.text((48, y), left, font=f, fill=(38, 38, 38))
            tw = d.textlength(right, font=f)
            d.text((30 + width - 18 - tw, y), right, font=f, fill=(38, 38, 38))
        elif style == "rb":
            left, right = ln.split("|")
            f = MONOB(18)
            d.text((48, y), left, font=f, fill=(20, 20, 20))
            tw = d.textlength(right, font=f)
            d.text((30 + width - 18 - tw, y), right, font=f, fill=(20, 20, 20))
        elif style == "bar":
            for i in range(60):
                w = rnd.choice([1, 1, 2, 3])
                xx = 70 + i * 4
                if xx + w > 30 + width - 60:
                    break
                d.rectangle([xx, y, xx + w - 1, y + 34], fill=(30, 30, 30))
            y += 18
        else:
            d.text((48, y), ln, font=f, fill=(38, 38, 38))
        y += lh
    img = img.convert("P", palette=Image.ADAPTIVE, colors=64)
    img.save(os.path.join(OUT, out), optimize=True)


def letter_pdf(draw_fn, out, pages=1):
    W, H = 850, 1100  # 8.5 x 11 in at 100 dpi
    imgs = []
    for p in range(pages):
        img = Image.new("RGB", (W, H), (255, 255, 255))
        d = ImageDraw.Draw(img)
        draw_fn(d, img, p)
        imgs.append(img)
    imgs[0].save(os.path.join(OUT, out), "PDF", resolution=100.0, save_all=True, append_images=imgs[1:], quality=70)


def bill(d, brand, color, lines_left, due, due_date, account, period, usage=None, extra=None):
    W = 850
    d.rectangle([0, 0, W, 120], fill=color)
    d.text((60, 36), brand, font=SANSB(40), fill=(255, 255, 255))
    d.text((60, 86), "Customer statement", font=SANS(18), fill=(235, 240, 245))
    d.text((520, 40), "Account " + account, font=SANS(18), fill=(255, 255, 255))
    d.text((520, 66), "Statement period " + period, font=SANS(16), fill=(235, 240, 245))
    y = 170
    d.text((60, y), "Alex Morgan", font=SANSB(20), fill=(30, 30, 30))
    d.text((60, y + 28), "2418 SE Alder St", font=SANS(18), fill=(60, 60, 60))
    d.text((60, y + 52), "Portland, OR 97214", font=SANS(18), fill=(60, 60, 60))
    # amount due box
    d.rounded_rectangle([500, 160, 790, 290], 12, outline=color, width=3, fill=(248, 250, 252))
    d.text((524, 176), "Amount due", font=SANS(18), fill=(70, 70, 70))
    d.text((524, 204), "$" + due, font=SANSB(44), fill=(20, 20, 20))
    d.text((524, 258), "Due by " + due_date, font=SANS(17), fill=(70, 70, 70))
    y = 330
    d.text((60, y), "Summary of charges", font=SANSB(22), fill=(30, 30, 30))
    y += 40
    d.line([60, y, 790, y], fill=(200, 205, 212), width=2)
    y += 14
    for label, amt in lines_left:
        bold = label.startswith("*")
        label = label.lstrip("*")
        f = SANSB(19) if bold else SANS(19)
        d.text((60, y), label, font=f, fill=(40, 40, 40))
        tw = d.textlength(amt, font=f)
        d.text((790 - tw, y), amt, font=f, fill=(40, 40, 40))
        y += 34
        if bold:
            d.line([60, y - 6, 790, y - 6], fill=(220, 224, 230), width=1)
    if usage:
        y += 30
        d.text((60, y), usage[0], font=SANSB(20), fill=(30, 30, 30))
        y += 40
        vals = usage[1]
        mx = max(vals)
        for i, v in enumerate(vals):
            bh = int(160 * v / mx)
            x0 = 70 + i * 58
            d.rectangle([x0, y + 170 - bh, x0 + 38, y + 170], fill=color if i == len(vals) - 1 else (190, 200, 214))
            d.text((x0 + 2, y + 178), "JFMAMJJASOND"[i], font=SANS(16), fill=(90, 90, 90))
        y += 220
    if extra:
        extra(d, y)
    d.line([0, 1010, W, 1010], fill=color, width=4)
    d.text((60, 1030), "Please detach and return this portion with your payment.  Pay online or by phone anytime.", font=SANS(15),
           fill=(90, 90, 90))


def main():
    os.makedirs(OUT, exist_ok=True)
    torn_receipt([
        ("Store #11207", "c"), ("3825 SE Hawthorne Blvd", "c"), ("Portland, OR 97214", "c"), ("(503) 230-0154", "c"), "",
        ("09/08/2026  6:42 PM", "c"), "",
        ("ALLERGY RELIEF 24HR 30CT|18.99", "r"), ("VITAMIN D3 2000IU|6.49", "r"), ("BANDAGES ASSORTED|3.29", "r"), "",
        ("SUBTOTAL|28.77", "r"), ("TAX 0.00%|0.00", "r"), ("RX COPAY|1.68", "r"), ("TOTAL|30.45", "rb"), "",
        ("VISA DEBIT ****4417|30.45", "r"), ("AUTH 08213C", "n"), "", ("myWalgreens savings  $2.40", "c"),
        ("Thank you for shopping!", "c"), ("", "bar"), "",
    ], logo="Walgreens", logo_color=(227, 24, 55), seed=4, out="walgreens_receipt.png")

    torn_receipt([
        ("Powell's City of Books", "c"), ("1005 W Burnside St", "c"), ("Portland, OR 97209", "c"), "",
        ("09/18/2026  2:15 PM   REG 07", "c"), "",
        ("THE OVERSTORY (USED)|9.95", "r"), ("BRAIDING SWEETGRASS|18.37", "r"), "",
        ("SUBTOTAL|28.32", "r"), ("TAX|0.00", "r"), ("TOTAL|28.32", "rb"), "",
        ("DEBIT ****4417|28.32", "r"), "", ("Books are for reading.", "c"), ("", "bar"), "",
    ], logo="POWELL'S", logo_color=(160, 30, 40), seed=9, out="powells_receipt.png")

    torn_receipt([
        ("The Home Depot #4007", "c"), ("1100 N Columbia Blvd", "c"), ("Portland, OR 97217", "c"), "",
        ("07/15/2026  10:04 AM", "c"), "",
        ("DRILL DRIVER 20V KIT|99.00", "r"), ("BIT SET 30PC|14.97", "r"), ("WOOD GLUE 8OZ|4.40", "r"), "",
        ("SUBTOTAL|118.37", "r"), ("TAX|0.00", "r"), ("TOTAL|118.37", "rb"), "",
        ("VISA ****3391|118.37", "r"), "", ("RETURN POLICY: 90 DAYS", "c"), ("", "bar"), "",
    ], logo="THE HOME DEPOT", logo_color=(240, 100, 20), seed=13, out="home_depot_receipt.png")

    # a check image (rent, check 1049)
    W, H = 760, 330
    img = Image.new("RGB", (W, H), (236, 242, 236))
    d = ImageDraw.Draw(img)
    for i in range(0, W, 6):
        d.line([i, 0, i - 120, H], fill=(228, 236, 229))
    d.rectangle([0, 0, W - 1, H - 1], outline=(150, 170, 152), width=2)
    d.text((24, 20), "ALEX MORGAN", font=SANSB(18), fill=(40, 50, 40))
    d.text((24, 44), "2418 SE Alder St, Portland, OR 97214", font=SANS(14), fill=(60, 70, 60))
    d.text((650, 20), "1049", font=SANSB(20), fill=(40, 50, 40))
    d.text((520, 70), "Date  09/01/2026", font=SANS(17), fill=(40, 50, 40))
    d.text((24, 112), "PAY TO THE", font=SANS(12), fill=(60, 70, 60))
    d.text((24, 126), "ORDER OF", font=SANS(12), fill=(60, 70, 60))
    d.text((110, 112), "Maple Court Apartments", font=font("segoeui.ttf", 24), fill=(20, 40, 120))
    d.rectangle([560, 108, 730, 142], outline=(120, 140, 122), width=2, fill=(250, 252, 250))
    d.text((574, 112), "$ 2,150.00", font=SANSB(22), fill=(20, 40, 120))
    d.text((24, 168), "Two thousand one hundred fifty and 00/100", font=font("segoeui.ttf", 21), fill=(20, 40, 120))
    d.line([24, 196, 640, 196], fill=(120, 140, 122), width=1)
    d.text((650, 176), "DOLLARS", font=SANS(13), fill=(60, 70, 60))
    d.text((24, 220), "First Community Bank", font=SANSB(15), fill=(40, 50, 40))
    d.text((24, 244), "MEMO  Rent September", font=SANS(15), fill=(40, 50, 40))
    d.line([420, 262, 730, 262], fill=(120, 140, 122), width=1)
    d.text((440, 226), "Alex Morgan", font=font("segoeui.ttf", 26), fill=(20, 40, 120))
    d.text((24, 290), "123000848   4417002231   1049", font=MONO(18), fill=(40, 40, 40))
    img = img.convert("P", palette=Image.ADAPTIVE, colors=48)
    img.save(os.path.join(OUT, "rent_check_1049.png"), optimize=True)

    letter_pdf(lambda d, img, p: bill(
        d, "Pacific Power & Light", (0, 94, 140),
        [("Previous balance", "$171.39"), ("Payment received 08/06 - thank you", "-$171.39"), ("*Balance forward", "$0.00"),
         ("Basic charge", "$11.00"), ("Energy charge  842 kWh @ $0.1324", "$111.48"), ("Public purpose charge", "$3.28"),
         ("Low income assistance", "$0.62"), ("City license fee", "$7.02"), ("*Current charges", "$133.40")],
        "133.40", "09/26/2026", "6620-418-09", "07/28 - 08/27/2026",
        usage=("Your monthly use (kWh)", [910, 880, 760, 690, 610, 590, 700, 980, 842])), "pacific_power_bill.pdf")

    letter_pdf(lambda d, img, p: bill(
        d, "verizon", (205, 4, 11),
        [("Previous balance", "$89.17"), ("Payment - thank you", "-$89.17"), ("*Balance forward", "$0.00"),
         ("Unlimited Plus  (2 lines)", "$70.00"), ("Device payment  iPhone 15  23 of 36", "$13.89"), ("Taxes, fees and surcharges", "$5.28"),
         ("*Total due", "$89.17")],
        "89.17", "10/14/2026", "0842913377-00001", "08/22 - 09/21/2026",
        usage=("Data used (GB)", [21, 18, 24, 19, 22, 25, 31, 28, 23])), "verizon_bill_sep.pdf")

    def rx(d, img, p):
        W = 850
        d.rectangle([0, 0, W, 110], fill=(227, 24, 55))
        d.text((60, 32), "Walgreens", font=SANSB(42), fill=(255, 255, 255))
        d.text((520, 44), "Prescription Summary", font=SANSB(22), fill=(255, 255, 255))
        d.text((60, 150), "Patient: Alex Morgan     DOB: 04/12/1990", font=SANS(19), fill=(40, 40, 40))
        d.text((60, 180), "For tax and insurance purposes  -  01/01/2026 to 09/08/2026", font=SANS(18), fill=(70, 70, 70))
        y = 240
        heads = ["Date", "Rx #", "Drug", "Qty", "Your cost"]
        xs = [60, 190, 300, 600, 700]
        for h, x in zip(heads, xs):
            d.text((x, y), h, font=SANSB(18), fill=(30, 30, 30))
        y += 34
        d.line([60, y, 790, y], fill=(200, 205, 212), width=2)
        rows = [("02/11/2026", "4471832", "Amoxicillin 500 mg cap", "21", "$4.20"),
                ("05/03/2026", "4471990", "Fluticasone 50 mcg spray", "1", "$6.85"),
                ("07/19/2026", "4472215", "Fluticasone 50 mcg spray", "1", "$6.85"),
                ("09/08/2026", "4472388", "Cetirizine 10 mg tab", "30", "$1.68")]
        y += 12
        for r in rows:
            for v, x in zip(r, xs):
                d.text((x, y), v, font=SANS(18), fill=(40, 40, 40))
            y += 34
        d.line([60, y, 790, y], fill=(200, 205, 212), width=1)
        y += 12
        d.text((300, y), "Total paid by you", font=SANSB(19), fill=(30, 30, 30))
        d.text((700, y), "$19.58", font=SANSB(19), fill=(30, 30, 30))
        d.text((60, 1030), "This summary is provided for your records. Keep it with your tax documents.", font=SANS(15), fill=(90, 90, 90))
    letter_pdf(rx, "walgreens_rx_summary.pdf")

    def itin(d, img, p):
        W = 850
        d.rectangle([0, 0, W, 120], fill=(1, 66, 106))
        d.text((60, 34), "ALASKA AIRLINES", font=SANSB(38), fill=(255, 255, 255))
        d.text((60, 82), "Receipt and itinerary", font=SANS(18), fill=(200, 225, 240))
        d.text((560, 46), "Confirmation  QXJ7WM", font=SANSB(20), fill=(255, 255, 255))
        y = 170
        for a, b in [("Travelers", "Alex Morgan, Sam Morgan"), ("Purchased", "07/08/2026"), ("Form of payment", "Visa ****3391")]:
            d.text((60, y), a, font=SANS(18), fill=(90, 90, 90))
            d.text((260, y), b, font=SANSB(18), fill=(30, 30, 30))
            y += 32
        y += 20
        for flt in [("Fri, Jul 17", "AS 1340", "PDX 7:05 AM", "SFO 9:01 AM"), ("Mon, Jul 20", "AS 1353", "SFO 6:40 PM", "PDX 8:32 PM")]:
            d.rounded_rectangle([60, y, 790, y + 80], 10, outline=(200, 210, 220), width=2, fill=(246, 249, 252))
            d.text((80, y + 14), flt[0], font=SANSB(19), fill=(30, 30, 30))
            d.text((80, y + 44), flt[1], font=SANS(17), fill=(90, 90, 90))
            d.text((330, y + 26), flt[2], font=SANSB(22), fill=(1, 66, 106))
            d.text((560, y + 26), flt[3], font=SANSB(22), fill=(1, 66, 106))
            y += 100
        y += 10
        for a, b in [("Base fare (2 travelers)", "$520.00"), ("Taxes and fees", "$92.40"), ("*Total charged", "$612.40")]:
            bold = a.startswith("*")
            f = SANSB(20) if bold else SANS(19)
            d.text((60, y), a.lstrip("*"), font=f, fill=(30, 30, 30))
            tw = d.textlength(b, font=f)
            d.text((790 - tw, y), b, font=f, fill=(30, 30, 30))
            y += 36
    letter_pdf(itin, "alaska_itinerary.pdf")


if __name__ == "__main__":
    main()
