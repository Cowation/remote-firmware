# Member 2: IR subsystem

## Mission

Own learning, representing, analyzing, and replaying IR signals using the TSMP96000 receiver and TSAL6200 emitter. The module must support both raw learned waveforms and dynamic stateful protocols such as air-conditioner remotes.

## Datasheet-Derived Constraints

- The TSMP96000 provides an active-low carrier output for code learning, not a demodulated protocol output.
- Capture must measure carrier behavior in the 30 kHz to 60 kHz range before reducing input edges to mark/space durations.
- Stored learned waveforms should contain normalized mark/space timings plus carrier metadata, not every raw carrier transition.
- The TSAL6200 is a 940 nm high-power IR LED with a narrow beam; firmware owns carrier PWM and mark/space gating only. Transistor current limiting is hardware.
- IR timing work must not be blocked by display flushing, Flash erase/write, or UI logic.

## Responsibilities

- Capture TSMP96000 carrier output with timer input capture or equivalent timing hardware.
- Estimate carrier frequency, reject out-of-range captures, and reduce carrier bursts to compact mark/space intervals.
- Drive the TSAL6200 transistor path through timer PWM plus a gate signal or equivalent mark/space control.
- Provide encode/decode hooks for known stateful protocols where a command represents a complete device state.
- Detect likely stateful remotes by comparing related captures and looking for structured full-state fields rather than independent static buttons.
- Define validation data that Member 5 can store as import/export test vectors.

## Deliverables

- Implement the declarations in `ir_subsystem.h`.
- Raw capture and replay for simple remotes.
- Carrier-frequency analysis and timing tolerance checks for the TSMP96000 path.
- A stateful frame generation interface that can accept protocol, mode, temperature, fan, swing, and power state.
- Test vectors for simple static buttons and at least one synthetic AC-style full-state frame.

## Hardware Access Plan

This role has high hardware dependence and should get board access after Member 1 confirms timers, GPIO, UART logging, and the TSAL transistor path. When the board is unavailable, work on waveform structs, timing normalization, decoder heuristics, protocol generators, and replay tests using recorded timing arrays.

## Dependencies

- Member 1 supplies timer capture, carrier PWM, GPIO gating, timebase, and integration logging.
- Member 5 stores learned waveform payloads, protocol IDs, state models, and test vectors.
- Member 3 exposes learn/transmit/protocol status to users.
- Member 4 may provide wake-on-button or wake-on-IR policy if supported by the final wiring.

## Tests Without Hardware

- Feed recorded active-low carrier timestamps into the analyzer and verify carrier, marks, spaces, and frame boundaries.
- Round-trip learned waveform export/import through Member 5's format.
- Generate AC-style state frames from different temperatures and assert only expected encoded fields change.
- Validate transmit scheduling never blocks forever on malformed waveform data.

## Stateful IR Notes

Do not model every learned button as an isolated blob. For stateful protocols, store a profile-level state model and generate the emitted frame from the current desired state. Raw learned waveforms remain the fallback for unknown protocols.

## Board References

The Taobao breakout pages require login from this environment, so confirm actual TSMP96000 pin labels and TSAL transistor wiring during hardware access before assigning final pins. The TSAL6200 itself is controlled through a transistor as stated by the team.

- https://item.taobao.com/item.htm?from=cart&id=718841595707&mi_id=0000P9c8Ki-5FzgiKtTmB_dIbQ6QNGq1IV2HeUgFxDjFaTc&skuId=5009321400725&spm=a1z0d.6639537%2F202410.item.d718841595707.6a367484lhBLUe&upStreamPrice=950
- https://item.taobao.com/item.htm?from=cart&id=898117551322&mi_id=0000aJ5V0wcXNXscYcIKhinvohMSp-VorL9P-hXAWdKDaIk&spm=a1z0d.6639537%2F202410.item.d898117551322.6a367484lhBLUe&upStreamPrice=6000
- https://item.taobao.com/item.htm?spm=a1z0d.6639537/202410.item.d891793158553.6a367484lhBLUe&id=891793158553&from=cart&skuId=5905805890121&mi_id=0000fuUjQBMYYhMdx_pqKwy2lXsSesJ4APjyG-7I7VHmwWg&upStreamPrice=3200
- https://item.taobao.com/item.htm?from=cart&id=1061684386038&mi_id=0000MKb5e3q6VCrHhTJCdkgRNzjVp1HbASpgCNEmgGBC98M&skuId=6272878930778&spm=a1z0d.6639537%2F202410.item.d1061684386038.6a367484lhBLUe&upStreamPrice=5800
