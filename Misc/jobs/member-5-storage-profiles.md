# Member 5: Storage/profiles

## Mission

Own persistent storage for learned remotes, button assignments, waveform payloads, stateful protocol profiles, CRC checks, and a portable import/export test format.

## Datasheet-Derived Constraints

- Target the STM32F103C8-class storage budget: 64 KB Flash, 1 KB Flash erase pages, and 20 KB SRAM.
- Keep metadata small. Do not embed full IR waveform payloads in profile or button summaries used by UI enumeration.
- Use a log-style or wear-aware Flash layout so updates do not require unnecessary erase cycles.
- Validate records with CRC; the STM32F103 includes a CRC calculation unit that Member 1 can expose.
- Coordinate Flash writes with Member 4 so low battery or sleep entry cannot interrupt a record update.

## Responsibilities

- Define the internal Flash layout for saved remotes, buttons, learned waveform payloads, stateful protocol metadata, CRCs, and versioning.
- Provide create, read, update, delete, enumerate, and clear operations for remote profiles.
- Store raw learned waveform data for unknown protocols and compact state fields for known stateful protocols.
- Implement CRC validation and recovery behavior for corrupt or partially written records.
- Define an import/export test format that can be used by Member 2 for IR vectors and by host-side tests without target hardware.
- Keep Flash erase/write behavior coordinated with power state and sleep entry.

## Deliverables

- Implement the declarations in `storage_profiles.h`.
- Flash-backed profile database with versioned records and CRC validation.
- Separate profile/button summaries from raw waveform and stateful payload storage.
- Import/export parser and serializer for deterministic test vectors.
- Host-side test data examples for simple learned remotes and AC-style stateful profiles.

## Hardware Access Plan

This role has low hardware dependence and should be mostly unblocked without the board. Use board access later to verify Flash erase/write timing, retention, and behavior during low-battery/sleep transitions. While others have the hardware, focus on data modeling, CRC tests, import/export tests, and fake Flash backends.

## Dependencies

- Member 1 supplies Flash wrappers, critical sections, CRC support, and memory layout constraints.
- Member 2 supplies waveform representation, protocol IDs, and generated-frame test vectors.
- Member 3 consumes profile names, button labels, and editable state fields without loading large payloads.
- Member 4 supplies low-battery and sleep/shutdown notifications to avoid interrupted writes.

## Tests Without Hardware

- Run CRUD tests against a RAM-backed fake Flash with 1 KB page boundaries.
- Corrupt bytes in stored records and verify CRC failure and recovery behavior.
- Round-trip import/export files and compare deterministic output.
- Store both raw learned waveform profiles and stateful AC-style profiles.
- Verify profile and button enumeration does not copy full waveform payloads into UI-facing summaries.

## Stateful IR Notes

Stateful remotes need profile-level state, not only button-level waveform blobs. Store enough metadata for Member 2 to regenerate full IR frames after UI changes such as temperature, fan, swing, mode, or power.

## Board References

The Taobao breakout pages require login from this environment. Storage work should not infer any board-specific behavior from those pages; use confirmed STM32 Flash limits and team-recorded wiring notes.

- https://item.taobao.com/item.htm?from=cart&id=718841595707&mi_id=0000P9c8Ki-5FzgiKtTmB_dIbQ6QNGq1IV2HeUgFxDjFaTc&skuId=5009321400725&spm=a1z0d.6639537%2F202410.item.d718841595707.6a367484lhBLUe&upStreamPrice=950
- https://item.taobao.com/item.htm?from=cart&id=898117551322&mi_id=0000aJ5V0wcXNXscYcIKhinvohMSp-VorL9P-hXAWdKDaIk&spm=a1z0d.6639537%2F202410.item.d898117551322.6a367484lhBLUe&upStreamPrice=6000
- https://item.taobao.com/item.htm?spm=a1z0d.6639537/202410.item.d891793158553.6a367484lhBLUe&id=891793158553&from=cart&skuId=5905805890121&mi_id=0000fuUjQBMYYhMdx_pqKwy2lXsSesJ4APjyG-7I7VHmwWg&upStreamPrice=3200
- https://item.taobao.com/item.htm?from=cart&id=1061684386038&mi_id=0000MKb5e3q6VCrHhTJCdkgRNzjVp1HbASpgCNEmgGBC98M&skuId=6272878930778&spm=a1z0d.6639537%2F202410.item.d1061684386038.6a367484lhBLUe&upStreamPrice=5800
