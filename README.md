# Percussion MIDI Matrix v1.1.0 — release candidate

Native AUv2 MIDI FX for Intel x86-64, macOS 11 deployment target and MainStage. Keep the v0.4.0 binary and a copy of your concert for rollback.

## Use
- Select a MIDI channel and Block / allow mode; click note cells or use Allow all / Block all. The six channel-9 exclusions are the initial defaults.
- Select one of 32 stable group slots, enter a name and click Assign group. Switch to Group membership mode and click notes. Group enabled controls passage (on = pass). Any disabled group blocks its member notes, and permanent blocks take precedence. Each group belongs to one channel. To change its channel, delete and reassign the slot (also clears membership). MainStage sees fixed Group 1–32 parameters, not custom names. Reused slots retain their automation binding and on/off state; check that state when assigning a group.
- Remap select mode: select a source note, set the destination slider, click Apply remap. Remove remap restores the original pitch. Many sources may map to one destination. Remaps are one step, source rules take precedence, and velocity is processed independently using source-note settings.
- Use Matrix enabled for bypassing rules, rather than host bypass while holding notes. A bounded FIFO per source tracks attacks, including suppressed attacks; a converged destination receives its release after its final tracked attack. For overlapping identical MIDI notes FIFO is a convention, not a MIDI voice ID. If eight distinct consecutive destination runs are pending, further attacks for that source are suppressed until the overflow releases drain. CC 120/123 clears channel history; other messages (including poly pressure) are unchanged. Hosts may skip processing in bypass; stop playback and release notes before using host bypass, editing bulk settings or loading state.
- Rules and group state are stored in the plugin state; v0.1 state migration restores default exclusions and the old master parameter value. v1.0 migrates v0.4 saved rules and group mappings; existing notes receive neutral velocity settings.

- Remap / velocity mode: click an input note, edit destination and click Apply remap. For velocity, check Offset and/or Min / max, enter values and click Apply velocity. The signed offset is applied before limiting. Positive attack velocities always remain 1–127; zero-velocity releases and Note Off release velocities are untouched. Reset velocity disables both features without altering other rules. An asterisk in the note cell marks an active velocity rule. Settings belong to the input channel and note; changing destination does not change the velocity rule.
- Group slots remain stable (32 total per instance). Named groups and parameters are not separate per destination note. Use Matrix enabled, not host bypass, during a performance.

## Performance and validation
The 64-bit atomic rule now includes destination, block flag, group mask and velocity settings. Disabled velocity functions take an early return. No per-event table searches, heap allocations in the rule engine, timer or MIDI activity monitoring. JUCE buffers may allocate for unusually large bursts. No hard real-time guarantee.

User measurements on a MacBook Pro 2012, Big Sur, MainStage 3.6.3, 48 kHz / 64 samples: v0.1 three instances 38–40%, peak 42%; v0.4 reported essentially unchanged, peak 43%. These are user-reported observations, not a controlled benchmark. v1.0 is not yet measured or validated in the target host.

## Acceptance before live use
Save a backup concert and old binary; verify state migration, group mappings, remap, offsets and limits on multiple channels; test notes 1 and 127 and zero-velocity releases, group changes and many-to-one remaps; reopen saved concert and confirm rules; run a sustained rehearsal at 48 kHz/64 samples with three instances. CI auval does not substitute for these checks. The binary is ad-hoc signed, not notarized.

## v1.1.0 hotfix
Preserve the group selector ID when updating names and guard invalid indices. Regression test models JUCE 8.0.9 selection invalidation. MIDI engine and saved state format unchanged. Host confirmation required.

## v1.1.0
Remap / velocity mode accepts one to eight distinct destinations separated by commas, e.g. 98, 33, 72. All outputs share the source-note velocity rule, channel and sample position; the source is replaced unless explicitly listed. Input blocking and group filtering precede fan-out, destination rules are not reapplied. Note Off follows the recorded list even after editing; shared output pitches retain the existing final-release policy. The note grid uses compact labels (source>destination for a single mapping, source +N for multiple) and full lists in tooltips and selected-note detail. Saved velocity preview shows output for inputs 40, 80, 120; Apply velocity is still required. State schema 11 reads schemas 4 and 10; old remaps migrate unchanged. Keep a backup concert before opening with this version; older versions cannot read schema 11. More output notes increase downstream instrument voice load, and JUCE output buffers may grow. No performance or live stability claim until tested.
