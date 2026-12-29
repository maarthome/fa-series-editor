# Third-party notices

FANTOM-0 Editor, derived from FA Series Editor, is an independent,
unofficial interoperability project.

## JUCE

This project is built with JUCE 8.0.13. JUCE framework modules are
dual-licensed under AGPLv3 and the commercial JUCE licence. This repository
uses JUCE under AGPLv3 and is distributed under `AGPL-3.0-only`.

- JUCE source: <https://github.com/juce-framework/JUCE>
- JUCE licensing and dependency notices:
  <https://github.com/juce-framework/JUCE/blob/8.0.13/LICENSE.md>

The build downloads the pinned JUCE 8.0.13 source through CMake
`FetchContent`. JUCE's own licence file lists the licences of its bundled
dependencies, including the MIT-licensed VST3 SDK.

## Roland compatibility notice

Roland, FANTOM, ZEN-Core, FA-06, FA-07, FA-08, and SuperNATURAL are
trademarks or registered
trademarks of Roland Corporation. This project is not affiliated with,
endorsed by, sponsored by, supported by, or otherwise associated with Roland
Corporation.

No Roland manual, PDF, factory tone-name database, firmware, logo, or other
Roland-owned publication is included in this repository or its public release
archives. MIDI/SysEx interoperability is implemented from publicly available
documentation. Users may optionally provide their own local tone-name CSV;
that personal file is never required for MIDI routing and must not be committed
to this repository.

- FANTOM-06/07/08 MIDI Implementation:
  <https://files.kraftmusic.com/media/ownersmanual/Roland_Fantom-08_MIDI_Implementation.pdf>
- FA-06/FA-07/FA-08 MIDI Implementation (the upstream project's reference):
  <https://static.roland.com/assets/media/pdf/FA-06_07_08_MIDI_Imple_eng01_W.pdf>
