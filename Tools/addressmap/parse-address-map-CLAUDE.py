"""Parse the FANTOM-0 Parameter Address Map into structured JSON."""
import json, re, sys

text = open(sys.argv[1], encoding='utf-8').read()
start = text.index('5. Parameter Address Map')
body = text[start:]

BLOCK = re.compile(r'^\* \[([^\]]+)\](?:\s*/\s*\[[^\]]+\])*\s*$')
# | 00 11 | 0aaa aaaa | Zone Cutoff Offset (CC#74) (0 - 127) |
LEAF = re.compile(
    r'^\|(?P<nib>#?)\s*(?P<off>(?:[0-9A-F]{2} )+[0-9A-F]{2})\s*\|\s*'
    r'(?P<bits>[01a-z ]+?)\s*\|\s*(?P<desc>.*?)\s*\|\s*$')
# | 02 10 00 00 | Temporary Z-Core Tone (zone 1) [Z-Core Tone] |
INDEX = re.compile(
    r'^\|\s*(?P<addr>(?:[0-9A-F]{2} ){3}[0-9A-F]{2})\s*\|\s*'
    r'(?P<desc>.*?)\s*\[(?P<block>[^\]]+)\]\s*\|\s*$')
CONT = re.compile(r'^\|\s*\|\s*\|\s*(?P<text>.*?)\s*\|\s*$')
# | 00 00 00 49 |Total Size |  - the block's documented length, which is what
# an RQ1 for the whole block must ask for.
TOTAL = re.compile(r'^\|\s*(?P<size>(?:[0-9A-F]{2} ){3}[0-9A-F]{2})\s*\|\s*Total Size\s*\|\s*$')
RANGE = re.compile(r'^(?P<name>.*?)\s*\((?P<lo>-?\d+)\s*-\s*(?P<hi>-?\d+)\)\s*$')

blocks, index, current, sizes = {}, [], None, {}
pending = None
# A "#"-marked row with no description starts a value split across several
# nibbles; the following rows continue it and the named row ends it. Writing
# only the named row's byte would send a wrong value to the instrument.
nib_start, nib_rows = None, 0

def flush():
    global pending
    if pending and current:
        blocks[current].append(pending)
    pending = None

for raw in body.splitlines():
    line = raw.rstrip()
    m = BLOCK.match(line)
    if m:
        flush()
        current = m.group(1)
        blocks.setdefault(current, [])
        continue
    m = INDEX.match(line)
    if m:
        flush()
        index.append({'address': m.group('addr'), 'description': m.group('desc'),
                      'block': m.group('block')})
        continue
    m = LEAF.match(line)
    if m and current:
        flush()
        desc = m.group('desc')
        if not desc:
            if m.group('nib'):
                nib_start, nib_rows = m.group('off'), 1
            elif nib_start is not None:
                nib_rows += 1
            continue
        if desc == 'Reserved':
            pending = {'offset': m.group('off'), 'name': 'Reserved',
                       'bits': m.group('bits'), 'bytes': 1,
                       'reserved': True, 'labels': []}
            nib_start, nib_rows = None, 0
            continue
        entry = {'offset': m.group('off'), 'bits': m.group('bits'), 'labels': []}
        if nib_start is not None:
            entry['offset'] = nib_start
            entry['bytes'] = nib_rows + 1
            entry['nibbled'] = True
            nib_start, nib_rows = None, 0
        else:
            entry['bytes'] = 1
            entry['nibbled'] = False
        rm = RANGE.match(desc)
        if rm:
            entry['name'] = rm.group('name').strip()
            entry['min'] = int(rm.group('lo'))
            entry['max'] = int(rm.group('hi'))
        else:
            entry['name'] = desc
        pending = entry
        continue
    m = TOTAL.match(line)
    if m and current:
        flush()
        value = 0
        for part in m.group('size').split():
            value = value * 128 + int(part, 16)
        sizes[current] = value
        continue
    m = CONT.match(line)
    if m and pending is not None:
        value = m.group('text')
        if value:
            pending['labels'].append(value)
        continue
flush()

out = {'index': index, 'blocks': blocks, 'sizes': sizes}
json.dump(out, open(sys.argv[2], 'w'), indent=1)

total = sum(len(v) for v in blocks.values())
named = sum(1 for v in blocks.values() for e in v if not e.get('reserved'))
nibbled = sum(1 for v in blocks.values() for e in v if e.get('nibbled'))
print('blocks: %d   index rows: %d   parameters: %d (%d named, %d multi-nibble)'
      % (len(blocks), len(index), total, named, nibbled))
for name in ['Scene Common', 'Scene Zone', 'Zone EQ', 'Zone Control', 'Reverb',
             'Chorus', 'Tone Partial', 'Tone Common', 'Drum Kit', 'Inst', 'System Common']:
    if name in blocks:
        print('   %-18s %4d parameters' % (name, len(blocks[name])))
