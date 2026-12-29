# FANTOM-0 Editor

> **Early work in progress — adapted from [FA Series Editor](https://github.com/vvintt/fa-series-editor) v0.3.0-beta.1**

Unofficial open-source Windows VST3 and Standalone hardware editor / MIDI
bridge for the Roland **FANTOM-06, FANTOM-07 and FANTOM-08**.

This is a fork of vvintt's FA Series Editor retargeted from the FA-06/07/08
(Studio Set, model ID `00 00 77`) to the FANTOM-0 series (Scene, model ID
`00 00 00 5B`). The two instruments share Roland's RQ1/DT1 transport but almost
nothing else: the parameter address map, the zone block layout and the bank
numbering are all different.

FANTOM-0 Editor lets each MIDI track select one of the 16 Scene Zones, routes
incoming MIDI to that Zone's actual Receive Channel, and provides safe
read/write control of common Temporary Scene parameters.

The plug-in does not generate or return audio. Route the FANTOM's sound to a
separate audio track through USB Audio or an audio interface.

## What changed from the FA version

| | FA-06/07/08 | FANTOM-06/07/08 |
|---|---|---|
| Model ID | `00 00 77` (3 bytes) | `00 00 00 5B` (4 bytes) |
| Edited buffer | Temporary Studio Set `18 00 00 00` | Temporary Scene `02 00 00 00` |
| Per-part block | Studio Set Part `18 00 20 00`+, size `4C` | Scene Zone `02 00 10 00`+, size `49` |
| Tone tuple offset | `06` / `07` / `08` | `00` / `01` / `02` |
| Receive channel offset | `00` | `03` |
| Level / Pan offset | `09` / `0A` | `07` / `08` |
| Filter/env offsets | `13`–`17` (no decay) | `11`–`15` (decay included) |
| Reverb send offset | `2C` | `24` (chorus send at `23`) |
| Reverb block | Studio Set Reverb `18 00 02 00` | Scene Reverb `02 00 03 00`, 8 types |
| Chorus | not edited | Scene Chorus `02 00 02 00`, 10 types |
| Identity Reply | documented, model decoded | **not documented by Roland** — see below |

Two parameters are new in this fork: per-zone **Decay Offset** and per-zone
**Chorus Send**, both of which the FANTOM-0 Scene Zone block exposes and the FA
did not.

### Identity handling

Roland's FANTOM-06/07/08 MIDI Implementation documents RQ1 and DT1 but **not**
the Universal Identity Reply, so this fork does not pretend to decode a model
name from it. `Identify` accepts any Roland reply and reports its family, member
and version bytes verbatim. What actually proves the instrument is a FANTOM-0 is
`Pull`: a successful Temporary Scene read addressed with model ID
`00 00 00 5B`.

A FANTOM-08 running firmware 2.3 was observed replying with family code
`5B 03`, member `00 01` and version `2.3`, at device ID 17. Roland publishes
none of this, so the editor reports the bytes rather than matching against
them, and treats any Roland reply as valid.

Because a unit may answer no Identity Request at all, **`Pull` does not require
an Identity Reply**. A DT1 returned from a Temporary Scene read confirms the
instrument on its own, and the status line then reads "FANTOM confirmed by Scene
read". `Push` still requires a confirmed device plus a valid pull, so the
write-safety gate is unchanged.

If `Identify` times out, check that **Receive Exclusive is ON** under
`MENU -> SYSTEM -> MIDI` - the MIDI Implementation notes that RQ1 and DT1 are
not received while it is off - and that the editor is on the FANTOM's main USB
MIDI port rather than `DAW CTRL`. Then just press `Pull`.

## Features

- Windows x64 VST3 and Standalone applications.
- One plug-in instance per MIDI track, independently selecting Zone 01–16.
- Automatic routing of Note, CC, Pitch Bend and other Channel Voice messages
  to the selected Zone's Receive Channel.
- Multiple instances share one FANTOM MIDI/SysEx session inside the same DAW
  process, including safe owner handoff.
- Level, Pan, Cutoff, Resonance, Attack, Decay, Release, Mute, Reverb Send and
  Chorus Send for every Zone.
- Scene Reverb switch and type (8 types, labelled numerically - see below).
- Explicit `Pull from FANTOM` and `Push to FANTOM` operations with SysEx
  checksum and read-back verification.
- Tone selection by list or previous/next buttons.
- A numeric bank-slot catalog without redistributed Roland factory names.
- Optional local `tones.csv` labels supplied by the user.
- DAW project-state recall and 211 automatable editor parameters.

## 16-Zone workflow

1. Connect the FANTOM through its normal USB MIDI ports, not the `CTRL` ports.
2. Add FANTOM-0 Editor to the first MIDI track.
3. Run `Connect → Identify → Pull from FANTOM`.
4. Add a separate plug-in instance to every additional MIDI track you need.
5. Click `Connect` in each instance and select `ZONE 01…16`.
6. Leave MIDI clips on any input channel. The plug-in rewrites Channel Voice
   messages to the selected Zone's verified Receive Channel.
7. Return the FANTOM's sound through a separate Audio Track.

Before Pull, the safe fallback is `Zone N → MIDI Channel N`. Pull reads the
actual Receive Channel and Zone Receive Switch from the current Scene.

If two Zones use the same Receive Channel, both may sound together. If the Zone
Receive Switch is off, the editor warns but does not enable it automatically.
Shared sessions work only between instances hosted in the same DAW process. Do
not run the Standalone application while a connected VST3 instance uses the same
ports.

## Tone catalog and local names

The public build intentionally contains no Roland factory tone-name list. It
uses numeric slot labels such as `USER 001`, `ZEN 0001`, `SN-A 001`, `VTW 001`
and `MDL 0001`. Tone selection, arrows and MSB/LSB/Program changes work
normally regardless.

The bank topology is built from the bank-select values this fork could source:

| Group | Bank MSB | Bank LSB | Programs |
|---|---|---|---|
| User Tone | 87 | 0 | 0–127 |
| ZEN-Core preset | 87 | 64–95 | 0–127 |
| SuperNATURAL Acoustic preset | 89 | 65 | 0–127 |
| Virtual ToneWheel preset | 91 | 65 | 0–127 |
| Model Expansion | 97 | 64, 66, 68, 70 | 0–127 |

Only the User Tone row comes straight from the MIDI Implementation; the others
come from the bank values Roland's FANTOM-06/07/08 Sound List prints. The
ZEN-Core preset span is deliberately a **superset** — every LSB from 64 to 95 is
listed, which covers each preset bank while leaving some slots empty on the
instrument. Selecting an empty slot is harmless: the FANTOM keeps its current
tone. **Drum-kit banks are deliberately absent** rather than guessed.

Optional names and categories can be added locally at:

```text
%LOCALAPPDATA%\FANTOM-0 Editor\tones.csv
```

CSV header:

```csv
msb,lsb,program,name,category
```

`msb`, `lsb` and `program` are raw decimal MIDI values from 0 to 127; `program`
is zero-based. An overlay row changes only the local display name and category
of a tuple already in the catalog. It cannot change MIDI addresses, catalog
order or hardware behaviour. Missing or invalid files safely leave the numeric
catalog active.

`Tools/make-tones-csv-CLAUDE.py` builds this file from the FANTOM-06/07/08
Sound List PDF supplied with your own instrument, which has the exact
Bank / No. / Tone Name / MSB / LSB / PC / Category columns the overlay needs:

```powershell
pip install pdfplumber
python Tools\make-tones-csv-CLAUDE.py "FANTOM-06_07_08_SoundList.pdf"
```

It writes straight to `%LOCALAPPDATA%\FANTOM-0 Editor\tones.csv`, prints its
progress, and keeps everything local - `tones.csv` is in `.gitignore`.

Only enter data that you have permission to use. Do not submit tone-name tables
or private CSV files in issues or pull requests.

## Write-safety notes

Save your DAW project and Scene before testing this in an important session.

- `Connect` and loading a DAW project do not write to the synthesizer.
- `Push to FANTOM` requires an Identity reply and a valid Pull, asks for
  confirmation, and verifies the result by reading it back.
- `Live Write` is off by default and turns off again when a project is loaded.
- The editor changes only the Temporary Scene. It does not perform User Write
  or write User Memory.
- Panic sends All Sound Off and All Notes Off.

## Build from source

Requirements: Windows 10/11 x64, CMake 3.22+, Visual Studio 2022 Build Tools
with Desktop development with C++, and a Windows SDK. CMake downloads the
pinned JUCE 8.0.13 source automatically.

**MSVC is required on Windows; MSYS2/MinGW will not work.** JUCE 8 refuses
MinGW outright - `modules/juce_core/system/juce_TargetPlatform.h` contains
`#error "MinGW is not supported. Please use an alternative compiler."` - and it
defines `JUCE_64BIT` only under `_MSC_VER`, so even with that `#error` removed a
MinGW build gets neither 32- nor 64-bit set and `pointer_sized_uint` degrades to
a 32-bit type. Only the Build Tools are needed, not the Visual Studio IDE:

```powershell
winget install --id Microsoft.VisualStudio.2022.BuildTools --override "--quiet --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
```

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --target Fantom0Editor_VST3 Fantom0Editor_Standalone Fantom0Probe
ctest --test-dir build -C Release --output-on-failure
```

JUCE-free protocol tests can be built separately, on Windows or Linux:

```powershell
cmake -S . -B build-core -DFANTOM0_BUILD_PLUGIN=OFF
cmake --build build-core --config Release
ctest --test-dir build-core -C Release --output-on-failure
```

These tests include Roland's own worked checksum example from the
FANTOM-06/07/08 MIDI Implementation (Scene Level = 74).

To install the VST3, copy the complete `FANTOM-0 Editor.vst3` directory to:

```text
%LOCALAPPDATA%\Programs\Common\VST3
```

Read-only hardware and shared-session diagnostics:

```powershell
build\Fantom0Probe_artefacts\Release\Fantom0Probe.exe
build\Fantom0Probe_artefacts\Release\Fantom0Probe.exe --verify-shared-session
build\Fantom0Probe_artefacts\Release\Fantom0Probe.exe --dump-scene scene-dump.txt
```

`--dump-scene` walks the whole Temporary Scene - Scene Common, Chorus, Reverb,
all 16 Scene Zones and the Zone EQ and Zone Control blocks - and writes an
annotated hex dump. Every request is an RQ1, so nothing is written to the
instrument. Blocks whose size Roland does not document are requested with a
best guess; the instrument stays silent when a guess is wrong, and the report
says which blocks answered, which makes silence informative in itself.

## Verified on hardware

Confirmed on a FANTOM-08 running firmware 2.3:

| Area | Result |
|---|---|
| Identity Reply | answers with family `5B 03`, member `00 01`, v2.3, device ID 17 |
| Scene Common `02 00 00 00` | Scene Name reads back as shown on the instrument |
| Scene Zone `02 00 10 00` | zone block reads back correctly |
| Tone tuple `00`/`01`/`02` | MSB 87 / LSB 93 / PC 61 read back as `0189 Ac Pop Piano 1` |
| Tone writes | take effect on the instrument and pass read-back verification |
| Zone controls | write correctly |

Still unconfirmed: the names behind Reverb Type 0-7, and the drum-kit bank
numbers, which are omitted rather than guessed.

## Current limitations

- Verified against a FANTOM-08 (firmware 2.3): Scene Common, the Scene Name,
  Scene Zone and the tone tuple all read back correctly; tone selection and the
  zone controls write, take effect on the instrument, and pass read-back
  verification. Reverb type names are still unconfirmed, as are the drum-kit
  bank numbers.
- Drum-kit bank-select values are not included.
- The ZEN-Core preset bank span is a superset and lists some empty slots.
- Windows builds require MSVC; MinGW/MSYS2 is rejected by JUCE itself.
- No macOS or Linux release, though the whole tree (VST3, Standalone, probe and
  tests) does build and link on Linux with GCC.
- Shared sessions require instances in the same host process.
- The VST3 audio output is intentionally silent; hardware audio returns
  separately.
- No User Memory write.
- Scene Chorus switch/type addresses are defined but not yet bound to UI
  controls (only per-zone Chorus Send is editable).
- No complete Tone, MFX, Drum Kit or Model-expansion editor.
- No sampler, sequencer, SD/file, firmware, ROM or librarian operations.
- Proprietary Roland tone names are not bundled.

## Protocol references

- [Roland FANTOM-06/07/08 MIDI Implementation](https://files.kraftmusic.com/media/ownersmanual/Roland_Fantom-08_MIDI_Implementation.pdf)
- [Roland FANTOM-06/07/08 Sound List](https://static.roland.com/assets/media/pdf/FANTOM-06_07_08_SoundList_multi01_W.pdf)

## Licence

Copyright © 2026 vvintt and contributors.

FANTOM-0 Editor is free software licensed under the
[GNU Affero General Public License v3.0 only](LICENSE) (`AGPL-3.0-only`), the
same licence as the FA Series Editor it is derived from. JUCE 8.0.13 is used
under its AGPL licensing option. See [third-party notices](THIRD_PARTY_NOTICES.md).

## Unofficial project notice

Roland, FANTOM, ZEN-Core and SuperNATURAL are trademarks or registered
trademarks of Roland Corporation. This independent project is not affiliated
with, endorsed by, sponsored by or supported by Roland Corporation. Product
names are used solely to identify compatible hardware.

No Roland manuals, factory tone-name tables, samples, firmware, ROM data or
expansion content are distributed with this project.
