"""Conservative written forms for spoken aviation numbers, independent of traffic."""

import re

DIGITS = dict(
    zip("ZERO ONE TWO THREE FOUR FIVE SIX SEVEN EIGHT NINE".split(), "0123456789")
)
DIGITS.update(NINER="9", TREE="3", FIFE="5")
TEENS = {
    word: str(n)
    for n, word in enumerate(
        "TEN ELEVEN TWELVE THIRTEEN FOURTEEN FIFTEEN SIXTEEN SEVENTEEN EIGHTEEN NINETEEN".split(),
        10,
    )
}
TENS = {
    word: str(n)
    for n, word in enumerate(
        "TWENTY THIRTY FORTY FIFTY SIXTY SEVENTY EIGHTY NINETY".split(), 2
    )
}
PART = "|".join([*DIGITS, *TEENS, *TENS])
SEQUENCE = re.compile(rf"\b(?:{PART})(?:[ -]+(?:{PART}))*\b", re.I)


def spoken(match):
    parts = re.split("[ -]+", match[0].upper())
    before = match.string[: match.start()].upper()
    after = match.string[match.end() :].upper()
    if re.search(r"\d-$", before):
        return match[0]
    # Do not rewrite incidental single words such as "one more" or "tree".
    if len(parts) == 1 and not (
        re.search(r"\b(?:RUNWAY|HEADING|POINT|DECIMAL|FLIGHT LEVEL) $", before)
        or re.match(r" (?:THOUSAND|HUNDRED|MILES|KNOTS|FEET)\b", after)
    ):
        return match[0]
    chunks = []
    i = 0
    while i < len(parts):
        part = parts[i]
        i += 1
        if part in TENS:
            unit = "0"
            if i < len(parts) and parts[i] in DIGITS:
                unit = DIGITS[parts[i]]
                i += 1
            chunks.append(TENS[part] + unit)
        else:
            chunks.append(DIGITS.get(part) or TEENS[part])
    # Preserve repetitions such as "one zero ten thousand".
    if len("".join(chunks)) > 2 and after.startswith(" THOUSAND"):
        return match[0]
    return "".join(chunks)


def canonical(text):
    text = re.sub(r"(?<=\d)-(?=\d)|(?<=\d),(?=\d{3}\b)", "", text)
    text = SEQUENCE.sub(spoken, text)
    text = re.sub(
        r"\b(\d{1,2}) thousand(?: (\d) hundred)?\b",
        lambda m: str(int(m[1]) * 1000 + int(m[2] or 0) * 100),
        text,
        flags=re.I,
    )
    text = re.sub(r"\b(\d{1,2}) hundred\b", r"\g<1>00", text, flags=re.I)
    text = re.sub(
        r"\b(1\d\d) (?:point|decimal) (\d{1,3})\b", r"\1.\2", text, flags=re.I
    )
    text = re.sub(
        r"\b1\d\d\.\d{1,3}\b", lambda m: m[0][:5] + m[0][5:].rstrip("0"), text
    )

    def runway(m):
        return m[1] + m[2].zfill(2) + (m[3] or "")[:1].upper()

    return re.sub(
        r"\b(runway )(0?[1-9]|[12]\d|3[0-6])(?: ?(left|right|center|[LRC]))?\b",
        runway,
        text,
        flags=re.I,
    )


# FAA Pilot/Controller Glossary, 2026-12-24. Keep aliases separate from
# canonical(), which also feeds the training export. No fuzzy substitutions.
PCG_ALIASES = {
    "AREA NAVIGATION": "RNAV",
    "R NAV": "RNAV",
    "INSTRUMENT LANDING SYSTEM": "ILS",
    "GLIDE SLOPE": "GLIDESLOPE",
    **{" ".join(code): code for code in ("ILS", "GPS", "VOR", "LOC", "LDA", "DME")},
}
PCG_PATTERN = re.compile(
    r"\b(?:" + "|".join(re.escape(alias) for alias in PCG_ALIASES) + r")\b"
)


def glossary(text):
    """Match complete token sequences in uppercase scoring text only."""
    text = re.sub(
        rf"\b({PART})(?= DEGREES\b)",
        lambda m: (
            TENS[m[1]] + "0" if m[1] in TENS else DIGITS.get(m[1]) or TEENS[m[1]]
        ),
        text,
    )
    text = PCG_PATTERN.sub(lambda m: PCG_ALIASES[m[0]], text)
    return re.sub(r"\bLOCALIZER(?= (?:APPROACH|RUNWAY)\b)", "LOC", text)
