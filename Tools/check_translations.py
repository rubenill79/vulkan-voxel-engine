#!/usr/bin/env python3
"""Checks the game's Spanish table (Game/Src/Translations.cpp) against the text the code asks `tr()` for.

    python Tools/check_translations.py

Finds every `tr("...")` (a run of string literals directly inside the call) and every list given to `Localization::translateItems("a\\0b\\0")` in `Game/Src` and
`Core/Src`, and says which of them have no row in the table. For each row it checks that the translation has the same printf specifiers in the same order and the same
number of line breaks as the English text, since the texts are given to printf-like functions and to windows laid out by their lines. Rows nobody asks for by a literal are
listed too (many are right: the texts that reach `tr()` through a variable, such as the presets' and the blocks' names). Exit status 1 when a text is missing or a row is
wrong. Plain Python, no libraries.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TABLE = ROOT / 'Game' / 'Src' / 'Translations.cpp'
SPECIFIER = re.compile(r'%[-+ #0]*\d*(?:\.\d+)?(?:hh|h|ll|l|z|j|t|L)?[diouxXeEfFgGcspn%]')


def read_literal(text, i):
    """Returns the end of the string literal that starts at text[i]."""
    i += 1
    while i < len(text):
        if text[i] == '\\':
            i += 2
        elif text[i] == '"':
            return i + 1
        else:
            i += 1
    raise ValueError('unterminated literal')


def skip_space(text, i):
    while i < len(text):
        if text[i].isspace():
            i += 1
        elif text.startswith('//', i):
            j = text.find('\n', i)
            i = len(text) if j < 0 else j + 1
        elif text.startswith('/*', i):
            j = text.find('*/', i)
            i = len(text) if j < 0 else j + 2
        else:
            break
    return i


def literal_run(text, i):
    """The joined text of the string literals that follow one another from text[i], and where they end."""
    parts = []
    while i < len(text) and text[i] == '"':
        j = read_literal(text, i)
        parts.append(text[i + 1:j - 1])
        i = skip_space(text, j)
    return ''.join(parts), i


def label(key):
    i = key.find('##')
    return key if i < 0 else key[:i]


def asked_for(paths):
    keys = {}
    for path in paths:
        text = path.read_text(encoding='utf-8')
        for m in re.finditer(r'(?<![A-Za-z0-9_:.])tr\(\s*(?=")', text):
            key, end = literal_run(text, m.end())
            if end < len(text) and text[end] == ')':
                keys.setdefault(key, path.name)
        for m in re.finditer(r'translateItems\(\s*(?=")', text):
            joined, end = literal_run(text, m.end())
            for item in joined.split('\\0'):
                if item:
                    keys.setdefault(item, path.name)
    return keys


def action_texts():
    """The texts of the key actions' table and the names of keys (Core/Src/KeyBindings.cpp), which reach tr() through variables."""
    keys = {}
    path = ROOT / 'Core' / 'Src' / 'KeyBindings.cpp'
    text = path.read_text(encoding='utf-8')
    start = text.index('ACTIONS[ACTION_COUNT] = {')
    end = text.index('};', start)
    i = start
    while True:
        m = re.compile(r'\{\s*(?=")').search(text, i, end)
        if not m:
            break
        fields = []
        j = m.end()
        for _ in range(4):
            if text.startswith('nullptr', j):
                fields.append(None)
                j += len('nullptr')
            else:
                value, j = literal_run(text, j)
                fields.append(value)
            j = skip_space(text, j)
            assert text[j] == ',', 'a row of the actions: ' + str(fields)
            j = skip_space(text, j + 1)
        for field in fields[1:]:
            if field:
                keys.setdefault(field, path.name)
        i = j
    for m in re.finditer(r'add\([^"]*,\s*"[^"]*",\s*"([^"]*)",\s*true\)', text):
        keys.setdefault('key.' + m.group(1), path.name)
    # The objectives (the content folder's goals.ini): their titles and texts are shown through tr(). The models' names (models.ini, or the file's name) too.
    goals = ROOT / 'Game' / 'Resources' / 'Content' / 'goals.ini'
    if goals.exists():
        for line in goals.read_text(encoding='utf-8').splitlines():
            m = re.match(r'^\s*(title|text)\s*=\s*(.+?)\s*$', line)
            if m:
                keys.setdefault(m.group(2), goals.name)
    # The biomes' names (Game/Src/Biomes.cpp): shown in the status line through tr().
    biomes = ROOT / 'Game' / 'Src' / 'Biomes.cpp'
    for m in re.finditer(r'^\s*\{"([A-Za-z ]+)",', biomes.read_text(encoding='utf-8'), re.M):
        keys.setdefault(m.group(1), biomes.name)
    return keys


def table_rows():
    rows = {}
    text = TABLE.read_text(encoding='utf-8')
    for m in re.finditer(r'^\s*\{(?=")', text, re.M):
        english, end = literal_run(text, m.end())
        end = skip_space(text, end)
        assert text[end] == ',', 'row without a comma after the English text: ' + english
        spanish, _ = literal_run(text, skip_space(text, end + 1))
        rows[english] = spanish
    return rows


def main():
    sources = sorted(p for d in ('Game/Src', 'Core/Src') for p in (ROOT / d).glob('*.cpp') if p.name not in ('Translations.cpp', 'Localization.cpp'))
    asked = asked_for(sources)
    asked.update(action_texts())
    rows = table_rows()
    problems = 0

    for key, where in asked.items():
        if not label(key):
            continue
        if key not in rows and label(key) not in rows:
            print(f'missing   {where}: "{key}"')
            problems += 1

    for english, spanish in rows.items():
        if SPECIFIER.findall(english) != SPECIFIER.findall(spanish):
            print(f'specifier "{english}" -> "{spanish}"')
            problems += 1
        if english.count('\\n') != spanish.count('\\n'):
            print(f'newlines  "{english}" -> "{spanish}"')
            problems += 1

    labels = {label(key) for key in asked}
    unused = [english for english in rows if english not in asked and label(english) not in labels]
    print(f'{len(asked)} texts asked for by a literal, {len(rows)} rows, {len(unused)} rows nobody asks for by a literal (they reach tr() through variables), {problems} problems')
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
