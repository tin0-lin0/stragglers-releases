"""The 18 Factions trophies, shared by the website and the launcher.

Trophy numbers are the game's own (the second trophy of the list is 1). The names
are the public names. The conditions are written for Stragglers. Sources and how
each number was matched are in docs/TROPHIES.md.
"""
from pathlib import Path

RECLAIMED = 'Wharf, Capitol, Coal Mine, Water Tower'
ABANDONED = 'Bookstore, Bus Depot, Hometown, Suburbs'
MAP = 'Finish a match on {map} with at least 5 downs or executions.'
MODE = 'Finish a match in {mode} on one of these maps: {maps}.'
JOURNEY = 'Complete all 12 weeks of the {side} journey.'
BASICS = 'Win a Supply Raid match and a Survivors match through Find Match.'
CLAN = 'Grow your clan to 40 people.'
GROUPS = ('Factions', 'Reclaimed Territories maps', 'Abandoned Territories maps')
POINTS = {'Bronze': 15, 'Silver': 30, 'Gold': 90}


def _row(number, name, grade, group, text, **values):
    return dict(id=number, name=name, grade=grade, group=GROUPS[group], text=text, values=values)


TROPHIES = (
    _row(20, 'Knowing the Basics', 'Bronze', 0, BASICS),
    _row(21, 'Populace', 'Bronze', 0, CLAN),
    _row(22, 'Firefly', 'Gold', 0, JOURNEY, side='Firefly'),
    _row(23, 'Hunter', 'Gold', 0, JOURNEY, side='Hunter'),
    _row(34, 'Wharf', 'Silver', 1, MAP, map='Wharf'),
    _row(35, 'Capitol', 'Silver', 1, MAP, map='Capitol'),
    _row(36, 'Coal Mine', 'Silver', 1, MAP, map='Coal Mine'),
    _row(37, 'Water Tower', 'Silver', 1, MAP, map='Water Tower'),
    _row(38, 'Recovered Supply Raider', 'Bronze', 1, MODE, mode='Supply Raid', maps=RECLAIMED),
    _row(39, 'Recovered Survivalist', 'Bronze', 1, MODE, mode='Survivors', maps=RECLAIMED),
    _row(40, 'Recovered Interrogator', 'Bronze', 1, MODE, mode='Interrogation', maps=RECLAIMED),
    _row(41, 'Bookstore', 'Silver', 2, MAP, map='Bookstore'),
    _row(42, 'Bus Depot', 'Silver', 2, MAP, map='Bus Depot'),
    _row(43, 'Hometown', 'Silver', 2, MAP, map='Hometown'),
    _row(44, 'Suburbs', 'Silver', 2, MAP, map='Suburbs'),
    _row(45, 'Forsaken Supply Raider', 'Bronze', 2, MODE, mode='Supply Raid', maps=ABANDONED),
    _row(46, 'Forsaken Survivalist', 'Bronze', 2, MODE, mode='Survivors', maps=ABANDONED),
    _row(47, 'Forsaken Interrogator', 'Bronze', 2, MODE, mode='Interrogation', maps=ABANDONED),
)
BY_ID = {row['id']: row for row in TROPHIES}
MAX_FILE = 65536
LATEST = 4102444800  # the year 2100: later times come from a damaged file and cannot be shown


def condition(row, tr=None):
    """The readable condition. Game modes are translated, map names are not."""
    if tr is None:
        return row['text'].format(**row['values'])
    values = {key: tr(value) if key == 'mode' else value for key, value in row['values'].items()}
    return tr(row['text'], **values)


def read_unlocks(path):
    """{trophy: unix time} from the game's trophy00.txt. Unreadable lines are skipped."""
    path = Path(path)
    try:
        if path.stat().st_size > MAX_FILE:
            return {}
        lines = path.read_text(encoding='ascii', errors='replace').splitlines()
    except OSError:
        return {}
    result = {}
    for line in lines:
        parts = line.split()
        if len(parts) != 2 or not all(p.isascii() and p.isdigit() and len(p) < 13 for p in parts):
            continue
        number, when = map(int, parts)
        if number in BY_ID:
            result[number] = min(when, result.get(number, when), LATEST)
    return result
# Stragglers Online changes on 2026-12-25. See CHANGES.md.
