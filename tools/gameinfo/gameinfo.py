#!/usr/bin/env python3
"""
gameinfo: write /SAROO/gameinfo.txt and /SAROO/gameabout.txt from the LaunchBox Games Database.
The menu shows the player count, year and genre next to the language flags, and the About
page (Z) shows the description, developer, publisher, release date and rating.

  python gameinfo.py --metadata Metadata.zip --games E:/SAROO/ISO            # write both files
  python gameinfo.py --metadata Metadata.zip --games E:/SAROO/ISO --dry-run  # only report matches

Metadata.zip is LaunchBox's public database dump (https://gamesdb.launchbox-app.com/Metadata.zip,
about 110 MB); the extracted Metadata.xml works too. Only "Sega Saturn" entries are used, and
their alternate names (often the Japanese title) count as well.

Folders listed in aliases.txt (next to the ISO folder, "folder<TAB>match as") are matched
under their alias, and the menu shows them under it too ("GRANDIA_1" as "Grandia", Disc 1,
with the flag its tags give).

A game folder matches an entry when their titles agree ignoring case, spaces, punctuation,
a leading/trailing "The" and II/2-style numerals; failing that, when they agree without their
subtitles (the part after " - " or ":"), if only one game has that shortened title ("Sega Ages"
alone matches nothing). Tags such as "(Japan) (Disc 1)" are ignored. --match GAME=NAME looks a
folder up as NAME instead (e.g. LaunchBox's spelling of the title) without changing what the
menu shows.

gameinfo.txt (UTF-8, TAB-separated, "-" for an empty field, editable by hand):
  # comment
  players  year  genre     rating  about  display name  game folder
  2        1995  Platform  3.9     1234   -             Astal (USA)
"rating" is LaunchBox's community rating out of 5; "about" is the byte offset of the game's
entry in gameabout.txt. The menu still reads older lines: "players<TAB>game folder" and the
six-field version without the rating.

gameabout.txt: one entry per game, each starting with a line "@@ <game folder>"; the offset
in gameinfo.txt points just past that line. An entry is a few "Key: value" lines, a blank
line, then the description. Text is limited to Latin-1, which the menu's font covers.
"""

import argparse
import os
import re
import sys
import unicodedata
import xml.etree.ElementTree as ET
import zipfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'snaptool'))
from snaptool import find_games, load_aliases, title_key   # noqa: E402

PLATFORM = 'Sega Saturn'
INFO_HEADER = ('# SAROO game info v3: players, year, genre, rating, about, display name, game. '
               'Made by tools/gameinfo from the LaunchBox Games Database.\n')
ABOUT_HEADER = '# SAROO game descriptions, from the LaunchBox Games Database. Made by tools/gameinfo.\n'
OVERVIEW_MAX = 2400        # characters; the menu reads 4 KB per entry
GENRE_MAX = 14             # characters on the carousel's info row

# Long LaunchBox genres, shortened for the info row (the About page shows the full list).
GENRE_SHORT = {
    'Construction and Management Simulation': 'Management',
    'Flight Simulator': 'Flight Sim',
    'Life Simulation': 'Life Sim',
    'Vehicle Simulation': 'Vehicle Sim',
    'Visual Novel': 'Visual Novel',
    'Beat \'em Up': 'Beat \'em Up',
}

PUNCT = {'\u2018': "'", '\u2019': "'", '\u201a': "'", '\u201b': "'", '\u2032': "'",
         '\u201c': '"', '\u201d': '"', '\u201e': '"', '\u2033': '"',
         '\u2013': '-', '\u2014': '-', '\u2015': '-', '\u2212': '-', '\u2026': '...',
         '\u00a0': ' ', '\u2022': '-', '\u00b7': '-', '\u2122': '(TM)', '\u2190': '<-', '\u2192': '->'}


def latin1(text):
    """Text the menu font can draw: Latin-1 kept, punctuation simplified, accents stripped
    from anything else, the rest dropped."""
    out = []
    for ch in text:
        ch = PUNCT.get(ch, ch)
        if len(ch)==1 and ord(ch)>=0x100:
            ch = ''.join(c for c in unicodedata.normalize('NFKD', ch) if ord(c)<0x100 and not unicodedata.combining(c))
        out.append(ch)
    text = ''.join(out)
    return ''.join(c for c in text if c in '\n\t' or (ord(c)>=0x20 and not 0x7f<=ord(c)<0xa0))


def open_metadata(path):
    if zipfile.is_zipfile(path):
        z = zipfile.ZipFile(path)
        return z.open('Metadata.xml')
    return open(path, 'rb')


def short_key(name):
    """title_key of the title without its subtitle: "Sakura Taisen 2: Kimi..." -> "sakurataisen2"."""
    title = re.split(r'\s[\(\[]', name, maxsplit=1)[0]
    return title_key(re.split(r'\s+-\s+|:\s*', title, maxsplit=1)[0])


FIELDS = ('Name', 'MaxPlayers', 'ReleaseDate', 'ReleaseYear', 'Genres', 'Developer', 'Publisher',
          'CommunityRating', 'CommunityRatingCount', 'Overview')


def read_database(path):
    """Saturn games {DatabaseID: {field: text}}, and lookups {title key: DatabaseID} by full
    and by subtitle-less title (main and alternate names)."""
    games = {}
    alts = []         # (DatabaseID, alternate name)
    depth = 0
    root = None
    with open_metadata(path) as f:
        for event, el in ET.iterparse(f, events=('start', 'end')):
            if event=='start':
                if root is None:
                    root = el
                depth += 1
                continue
            depth -= 1
            if depth!=1:          # only the entries directly under <LaunchBox>
                continue
            if el.tag=='Game' and el.findtext('Platform')==PLATFORM:
                games[el.findtext('DatabaseID')] = {k: (el.findtext(k) or '').strip() for k in FIELDS}
            elif el.tag=='GameAlternateName':
                alts.append((el.findtext('DatabaseID'), el.findtext('AlternateName') or ''))
            root.clear()          # keep memory flat: the file is ~500 MB of XML

    def rank(dbid):
        g = games[dbid]
        votes = int(g['CommunityRatingCount']) if g['CommunityRatingCount'].isdigit() else 0
        return (g['MaxPlayers']!='', g['Overview']!='', votes)

    by_key, short_ids = {}, {}
    def add(dbid, name):
        k = title_key(name)
        if k and (k not in by_key or rank(dbid)>rank(by_key[k])):
            by_key[k] = dbid
        k = short_key(name)
        if k:
            short_ids.setdefault(k, set()).add(dbid)
    for dbid, g in games.items():
        add(dbid, g['Name'])
    for dbid, name in alts:
        if dbid in games:
            add(dbid, name)

    # A short title only counts when one game has it: "Sega Ages" alone says nothing.
    by_short = {k: ids.pop() for k, ids in short_ids.items() if len(ids)==1}
    return games, by_key, by_short


def year_of(g):
    for v in (g['ReleaseDate'], g['ReleaseYear']):
        if re.match(r'\d{4}', v):
            return v[:4]
    return ''


def rating_of(g):
    """Community rating with one decimal ("3.9"), or "-" without votes."""
    try:
        if int(g['CommunityRatingCount'] or 0)>0:
            return '%.1f' % float(g['CommunityRating'])
    except ValueError:
        pass
    return '-'


def short_genre(g):
    genre = g['Genres'].split(';')[0].strip()
    genre = GENRE_SHORT.get(genre, genre)
    return latin1(genre)[:GENRE_MAX].strip()


def about_entry(g, players):
    """The About text: facts, a blank line, the description."""
    facts = []
    if g['Developer']:
        facts.append('Developer: ' + g['Developer'])
    if g['Publisher'] and g['Publisher']!=g['Developer']:
        facts.append('Publisher: ' + g['Publisher'])
    released = g['ReleaseDate'][:10] if re.match(r'\d{4}-\d\d-\d\d', g['ReleaseDate']) else year_of(g)
    if released:
        facts.append('Released: ' + released)
    if g['Genres']:
        facts.append('Genre: ' + g['Genres'].replace(';', ',').replace(' ,', ','))
    if players:
        facts.append('Players: ' + ('1' if players==1 else '1-%d' % players))
    try:
        rating = float(g['CommunityRating'])
        votes = int(g['CommunityRatingCount'] or 0)
        if votes>0:
            facts.append('Rating: %.1f / 5 (%d vote%s)' % (rating, votes, '' if votes==1 else 's'))
    except ValueError:
        pass

    text = latin1(g['Overview'].replace('\r\n', '\n').replace('\r', '\n'))
    text = re.sub(r'[ \t]+\n', '\n', text)
    text = re.sub(r'\n{3,}', '\n\n', text).strip()
    text = re.sub(r'^@@', '@ @', text, flags=re.M)       # can't be taken for the next entry
    if len(text)>OVERVIEW_MAX:
        cut = text.rfind('. ', 0, OVERVIEW_MAX)
        text = text[:cut+1 if cut>OVERVIEW_MAX//2 else OVERVIEW_MAX].rstrip() + ' ...'
    body = latin1('\n'.join(facts))
    return body + ('\n\n' + text if text else '')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--metadata', required=True, help='LaunchBox Metadata.zip or Metadata.xml')
    ap.add_argument('--games', required=True, help='SAROO ISO folder')
    ap.add_argument('--out', help='output folder (default: the folder holding the ISO folder)')
    ap.add_argument('--dry-run', action='store_true', help='only report the matches')
    ap.add_argument('--aliases', help='alias file (default: aliases.txt next to the --games folder)')
    ap.add_argument('--match', action='append', default=[], metavar='GAME=NAME',
                    help='look a game folder up as NAME instead (e.g. the title as LaunchBox spells it), '
                    'without changing what the menu shows; repeatable')
    args = ap.parse_args()

    games, by_key, by_short = read_database(args.metadata)
    print('%d Saturn games in the database' % len(games))

    rows, missing = [], []
    aliases = load_aliases(args.games, args.aliases)
    matches = dict(m.split('=', 1) for m in args.match)
    for game in find_games(args.games):
        name = aliases.get(game, game)
        look = matches.get(game, name)
        # Full title, then without subtitles on either side ("Sakura Taisen 2" = "Sakura Taisen 2: Kimi..."),
        # a shortened title only when one game has it
        short = short_key(look)
        dbid = by_key.get(title_key(look)) or (by_key.get(short) if short in by_short else None) or by_short.get(short)
        g = games.get(dbid)
        if g is None and game not in aliases:
            missing.append(game)
            continue
        rows.append((game, name if game in aliases else None, g))

    print('%d matched, %d not found' % (sum(1 for r in rows if r[2]), len(missing)))
    for game, alias, g in rows:
        if g:
            p = g['MaxPlayers']
            print('  [%3sP %4s %-12s] %s%s' % (p or '-', year_of(g) or '-', short_genre(g) or '-', game,
                                                '   as ' + alias if alias else ''))
        else:
            print('  [alias only        ] %s   as %s' % (game, alias))
    for game in missing:
        print('  [--] %s' % game)
    if args.dry_run:
        return

    out_dir = args.out or os.path.dirname(os.path.abspath(args.games))
    about = ABOUT_HEADER.encode('utf-8')
    lines = [INFO_HEADER]
    for game, alias, g in rows:
        players = int(g['MaxPlayers']) if g and g['MaxPlayers'].isdigit() else 0
        offset = '-'
        if g:
            about += ('@@ %s\n' % game).encode('utf-8')
            offset = str(len(about))
            about += (about_entry(g, players) + '\n\n').encode('utf-8')
        fields = [str(players) if players else '-',
                  (year_of(g) if g else '') or '-',
                  (short_genre(g) if g else '') or '-',
                  rating_of(g) if g else '-',
                  offset,
                  latin1(alias) if alias else '-',
                  game]
        lines.append('\t'.join(fields) + '\n')

    for fname, data in (('gameabout.txt', about), ('gameinfo.txt', ''.join(lines).encode('utf-8'))):
        path = os.path.join(out_dir, fname)
        with open(path + '.part', 'wb') as f:
            f.write(data)
        os.replace(path + '.part', path)
        print('wrote %s (%d KB)' % (path, (len(data)+1023)//1024))


if __name__=='__main__':
    main()
