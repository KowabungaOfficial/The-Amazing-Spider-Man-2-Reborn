# Writes src/menu_strings.inc from strings.json: the words of the mod's menu rows in the game's seven languages.
# The mod gives them to the engine as text at run time (engine_ui.h, SetWide); no game file is changed.
# Usage: python3 make_strings.py <strings.json> <menu_strings.inc>
import sys, json
S = json.load(open(sys.argv[1], encoding='utf-8'))
L = ('en', 'fr', 'de', 'it', 'pt', 'ru', 'es')
def c(s):
    b = []
    for ch in s:
        o = ord(ch)
        b.append(ch if 32 <= o < 127 and ch not in '"\\' else '\\x%04x" L"' % o if o != 34 else '\\"')
    return 'L"' + ''.join(b) + '"'
with open(sys.argv[2], 'w') as f:
    f.write('// made by tools/menu_data/make_strings.py from strings.json: key, then ' + ', '.join(L) + ' (null: as English)\n')
    for k, v in S.items():
        f.write('{"%s", {%s}},\n' % (k, ', '.join(c(v[l]) if l == 'en' or v.get(l, v['en']) != v['en'] else 'nullptr' for l in L)))
