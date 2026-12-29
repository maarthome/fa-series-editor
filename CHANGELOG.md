# Changelog

## Unreleased — FANTOM-06/07/08 port (branch `My_Changes`)

Retargeted vvintt's FA Series Editor from the Roland FA-06/07/08 to the
FANTOM-06/07/08. Source files, namespaces and build targets were renamed from
`Fa`/`fa07` to `Fantom`/`fantom0`.

- Switched the Roland SysEx model ID from the FA's three bytes `00 00 77` to
  the FANTOM-0's four bytes `00 00 00 5B`, which moves every RQ1/DT1 frame
  index and checksum span by one byte.
- Replaced the Temporary Studio Set address map with the Temporary Scene map:
  Scene Common `02 00 00 00`, Scene Chorus `02 00 02 00`, Scene Reverb
  `02 00 03 00` and Scene Zone 1–16 at `02 00 10 00`–`02 00 1F 00`
  (`49`-byte blocks).
- Re-pointed every zone parameter at its FANTOM-0 offset: tone tuple `00`–`02`,
  receive channel `03`, zone switch `04`, mute `05`, level `07`, pan `08`,
  cutoff/resonance/attack/decay/release `11`–`15`, chorus send `23`, reverb
  send `24`.
- Added per-zone Decay Offset and Chorus Send, which the FANTOM-0 Scene Zone
  block exposes and the FA did not. Editor parameters: 179 → 211.
- Extended Scene Reverb Type from 7 to 8 types.
- Made Identity Reply handling model-agnostic: Roland does not document the
  FANTOM-0 reply, so the family, member and version bytes are reported verbatim
  and the instrument is confirmed by a successful Temporary Scene read instead.
- Rebuilt the numeric tone catalog around the FANTOM-0 bank groups (User
  87/0, ZEN-Core preset 87/64–95, SN-Acoustic 89/65, Virtual ToneWheel 91/65,
  Model Expansion 97/64–70 step 2). Drum-kit banks are omitted rather than
  guessed.
- Rewrote the protocol tests against FANTOM-0 frames, including Roland's own
  worked checksum example (Scene Level = 74 → `F0 41 10 00 00 00 5B 12 02 00 00
  10 4A 24 F7`).
- Kept all hardware writes limited to the FANTOM Temporary Scene.
- Verified the port on a FANTOM-08 (firmware 2.3): Scene Common, Scene Name,
  Scene Zone and the tone tuple read back correctly, and tone selection plus
  the zone controls write and take effect, each confirmed by read-back.
- Added Tools/make-tones-csv-CLAUDE.py to build the local tones.csv overlay
  from the user's own Sound List PDF.

## v0.3.0-beta.1 — first public beta (upstream, FA-06/07/08)

- Added one-instance-per-track routing to any of the 16 FA Parts.
- Learned each Part's actual Receive Channel through verified hardware reads.
- Added process-wide multi-instance MIDI/SysEx session sharing and owner
  handoff.
- Added Attack, Release, large rotary controls, and explicit Part buttons.
- Added previous/next tone navigation with read-back verification.
- Added a public-safe numeric tone catalog and optional local CSV labels.
- Added protocol/routing tests and a read-only two-client hardware probe.
- Kept all hardware writes limited to the FA Temporary Studio Set.
