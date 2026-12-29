"""Generate the C++ parameter table for the Scene blocks."""
import json, sys

data = json.load(open(sys.argv[1]))
out = sys.argv[2]
WANTED = ['Scene Zone', 'Zone EQ', 'Zone Control', 'Scene Common', 'Reverb', 'Chorus',
          'Tone Common', 'Tone PMT(Partial Mix Table)', 'Tone Partial',
          'Partial Pitch Env', 'Partial Filter Env', 'Partial Amp Env',
          'Partial LFO', 'Partial EQ']
IDENT = {'Scene Zone': 'kSceneZone', 'Zone EQ': 'kZoneEq', 'Zone Control': 'kZoneControl',
         'Scene Common': 'kSceneCommon', 'Reverb': 'kReverb', 'Chorus': 'kChorus',
         'Tone Common': 'kToneCommon', 'Tone PMT(Partial Mix Table)': 'kTonePmt',
         'Tone Partial': 'kTonePartial', 'Partial Pitch Env': 'kPitchEnv',
         'Partial Filter Env': 'kFilterEnv', 'Partial Amp Env': 'kAmpEnv',
         'Partial LFO': 'kPartialLfo', 'Partial EQ': 'kPartialEq'}

def offset_value(text):
    # Roland offsets are base-128 digits: "01 12" is 1*128 + 0x12.
    value = 0
    for part in text.split():
        value = value * 128 + int(part, 16)
    return value

def esc(text):
    return text.replace('\\', '\\\\').replace('"', '\\"')

lines = []
lines.append('#pragma once')
lines.append('')
lines.append('// GENERATED FILE - do not edit by hand.')
lines.append('// Produced by Tools/addressmap/generate-parameter-table-CLAUDE.py from')
lines.append("// Roland's FANTOM-06/07/08 Parameter Address Map. Holds addresses, parameter")
lines.append('// names and ranges only: the factual interface description needed to talk to')
lines.append('// the instrument.')
lines.append('')
lines.append('#include <array>')
lines.append('#include <cstdint>')
lines.append('#include <string_view>')
lines.append('')
lines.append('namespace fantom0::params {')
lines.append('')
lines.append('struct Parameter final {')
lines.append('    std::uint32_t offset {};      // byte offset within the block')
lines.append('    std::uint8_t byteCount { 1 }; // >1 means a value split across nibbles')
lines.append('    std::int32_t minimum {};      // raw stored minimum')
lines.append('    std::int32_t maximum {};      // raw stored maximum')
lines.append('    std::string_view name;')
lines.append('    std::string_view labels;      // comma-separated value labels, or empty')
lines.append('};')
lines.append('')

for block in WANTED:
    entries = [e for e in data['blocks'].get(block, [])
               if not e.get('reserved') and 'min' in e]
    lines.append('// %s: %d parameters' % (block, len(entries)))
    lines.append('inline constexpr std::array<Parameter, %d> %s {{' % (len(entries), IDENT[block]))
    for e in entries:
        labels = ' '.join(e['labels']).strip()
        if len(labels) > 160:
            labels = labels[:157] + '...'
        lines.append('    { 0x%04X, %d, %d, %d, "%s", "%s" },'
                     % (offset_value(e['offset']), e.get('bytes', 1),
                        e['min'], e['max'], esc(e['name']), esc(labels)))
    lines.append('}};')
    lines.append('')

lines.append('// Documented Total Size of each block, which is what an RQ1 for the whole')
lines.append('// block must ask for.')
for block in WANTED:
    lines.append('inline constexpr std::uint32_t %sSize = 0x%02X;'
                 % (IDENT[block], data['sizes'][block]))
lines.append('')
lines.append('} // namespace fantom0::params')
lines.append('')
open(out, 'w').write('\n'.join(lines))
print('wrote %s' % out)
for block in WANTED:
    n = len([e for e in data['blocks'].get(block, []) if not e.get('reserved') and 'min' in e])
    print('  %-14s %3d' % (block, n))
