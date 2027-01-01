"""Offline, window-scoped translation for Stragglers. English text is the fallback."""
from functools import lru_cache
import json
from pathlib import Path
from string import Formatter

LANGUAGES = ('pt', 'es', 'fr', 'de', 'it', 'pl', 'ru', 'ja')
CATALOGS = ('multiplayer', 'panels', 'diagnostics', 'updates', 'signin', 'trophies', 'voice', 'welcome', 'carryover', 'party')
DIRECTORY = Path(__file__).resolve().parent / 'locales'


def fields(message):
    return sorted((key, spec, conversion or '') for _, key, spec, conversion
                  in Formatter().parse(message) if key is not None)


@lru_cache(maxsize=len(LANGUAGES))
def _catalog(code):
    column = LANGUAGES.index(code)
    result = {}
    for name in CATALOGS:
        try:
            rows = json.loads((DIRECTORY / (name + '.json')).read_text(encoding='utf-8'))
        except (OSError, ValueError, RecursionError):
            continue
        if not isinstance(rows, dict):
            continue
        for key, variants in rows.items():
            if not isinstance(variants, list) or len(variants) != len(LANGUAGES):
                continue
            value = variants[column]
            if isinstance(value, str) and value.strip():
                try:
                    if fields(key) == fields(value):
                        result.setdefault(key, value)
                except ValueError:
                    continue
    return result


class Translator:
    def __init__(self, code='en'):
        self.code = code if code in LANGUAGES else 'en'
        self.messages = _catalog(self.code) if self.code != 'en' else {}

    def __call__(self, message, **values):
        # Never parse dynamic text such as an error, path or player name as a format string.
        text = self.messages.get(message, message)
        return text.format(**values) if values else text


tr = Translator()


def translator(parent):
    """Take a snapshot on open. A running session keeps its own language."""
    while parent is not None:
        local = getattr(parent, '_stragglers_tr', None)
        if isinstance(local, Translator):
            return local
        code = getattr(parent, 'language', None)
        if isinstance(code, str):
            return Translator(code)
        parent = getattr(parent, 'master', None)
    return tr
# Stragglers Online changes on 2026-12-20, 2026-12-25, 2026-12-26, 2026-12-29, 2027-01-01. See CHANGES.md.
