"""CSV cells safe to open in a spreadsheet: a text cell that starts with = + - @ (or a tab / CR) is a formula there
(CSV injection: a node label or a login name typed by anyone); it gets a "'" in front. A number stays a number
(an RSSI of -72). unquote() takes the "'" off again on import, so an export imports back as it was.
"""
import csv
import re

_FORMULA = ("=", "+", "-", "@", "\t", "\r")
_NUMBER = re.compile(r"^[+-]?(\d+(\.\d*)?|\.\d+)([eE][+-]?\d+)?$")


def _needs(s):
    """s would be read as a formula (or is a "'" that unquote() would take off)."""
    rest = s.lstrip("'")
    return rest.startswith(_FORMULA) and not _NUMBER.match(rest)


def cell(v):
    """A value for csv.writer: as it is, or a text that would start a formula with "'" in front."""
    if v is None or isinstance(v, (int, float)):
        return v
    s = str(v)
    return "'" + s if _needs(s) else s


def row(values):
    return [cell(v) for v in values]


class _Writer(object):
    def __init__(self, w):
        self.w = w

    def writerow(self, values):
        return self.w.writerow(row(values))


def writer(f, **kw):
    """csv.writer whose every cell goes through cell() (every CSV Canopy exports)."""
    return _Writer(csv.writer(f, **kw))


class reader(object):
    """csv.reader whose every cell goes through unquote() (every CSV Canopy imports); line_num as csv.reader's."""

    def __init__(self, f, **kw):
        self.r = csv.reader(f, **kw)

    def __iter__(self):
        return self

    def __next__(self):
        return [unquote(c) for c in next(self.r)]

    @property
    def line_num(self):
        return self.r.line_num


def unquote(s):
    """What cell() wrote, back (the "'" it put in front taken off)."""
    if isinstance(s, str) and s.startswith("'") and _needs(s[1:]):
        return s[1:]
    return s
