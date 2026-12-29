# Parameter address map tooling

`fantom0-address-map.json` is the FANTOM-06/07/08 Parameter Address Map in
machine-readable form: 45 blocks and 1619 parameters, each with its offset
address, bit mask, name, numeric range and value labels.

It is generated from Roland's MIDI Implementation PDF, which is **not**
redistributed here - supply your own copy:

```powershell
python extract-pdf-text-CLAUDE.py FANTOM-06_07_08_MIDI_Imple_eng01_W.pdf midi_imple.txt
python parse-address-map-CLAUDE.py midi_imple.txt fantom0-address-map.json
```

The committed JSON holds only addresses, parameter names and ranges - the
factual interface description needed to talk to the instrument. No tone names,
sample data or other content is included.

The parse is checked against hardware: every Scene Zone offset the editor uses
was confirmed on a FANTOM-08 before this file existed, and all fifteen agree
with it.
