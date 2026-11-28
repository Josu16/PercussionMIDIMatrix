# Design and milestones

## v0.1: host and CPU baseline
AUv2 MIDI processor, Intel x86_64, macOS deployment target 11.0. Fixed channel-9 exclusions: 58, 65, 66, 76, 77, 83. One automatable enable parameter; defaults enabled. Other channels and all non-note-on messages pass unchanged. Note-offs, including zero-velocity note-ons, pass deliberately to protect already sounding notes. No added scheduling delay. State is stored in the AU. No polling, logging, or GUI activity in the real-time callback. Empty and disabled blocks return immediately. Only blocks containing a blocked note are copied into the reusable MIDI buffer. JUCE/host buffer growth is still possible on unusually large MIDI bursts; not a hard-real-time guarantee.

## v0.2: configurable rules
16 x 128 source-note rules, permanent block, one-step remap, signed velocity offset, optional min/max clamp. Fixed stable group parameter IDs (initial proposal: 32 slots per instance); groups belong to one channel, any disabled group wins, permanent exclusions win. Decisions use source note before mapping. Clamp velocity to 1..127, never convert an attack into a release. Track source/destination note lifetimes and overlapping hits, including mapping edits and many-to-one mappings. Use bounded storage and define overflow/reset policy before enabling remap live. Publish configuration safely to callback; no locks or heap allocations in our rule engine.

## v0.3: editor
Channel selector, 128-note matrix, create/name/delete groups, list of note rules with independent switches. Persist configuration per instance; preserve parameter IDs across renames. Verify MainStage parameter mapping and session restoration.

## Acceptance
Compare no MIDI FX, v0.1 disabled, and enabled with 1/2/3 instances at 48 kHz / 64 samples using identical sounding notes and pattern. Check dropouts and CPU peaks; compare both stopped and playing. AU validation on CI cannot establish Big Sur/MainStage compatibility or live performance. A successful CI build is an experimental binary, not a live-use release. JUCE licensing applies; no distribution license for project code has been selected.
