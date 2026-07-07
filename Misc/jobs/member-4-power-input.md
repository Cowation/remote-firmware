# Member 4: Power/input

## Mission

Own battery telemetry, charger/regulator pin state, button input handling, and sleep/wake behavior.

## Datasheet-Derived Constraints

- The MAX17048 is the I2C fuel gauge at unshifted 7-bit address `0x36`; expose VCELL, SOC, STATUS/ALRT, quick-start, and hibernate behavior.
- The BQ25185 is a standalone charger, not an I2C peripheral. Firmware can only observe/control routed pins such as `STAT1`, `STAT2`, `/CE`, and `TS/MR`.
- The TPS631000 regulator exposes `EN` and `MODE`. Do not assume a power-good pin exists unless the selected breakout provides one.
- Sleep policy must coordinate MAX17048 hibernate, ST7789 backlight state, pending Flash writes, button wake sources, and IR timing.
- Button events may change stateful remote state rather than directly mapping to static IR waveforms.

## Responsibilities

- Communicate with the MAX17048 fuel gauge and expose battery voltage, fixed-point SOC, alert/status, quick-start, and hibernate controls.
- Decode BQ25185 charger status from routed STAT pins and control charging through `/CE` if wired.
- Control TPS631000 `EN` and `MODE` pins if routed by the breakout wiring.
- Scan direct buttons or a button expander if one is added later.
- Convert raw button states into debounced press, release, hold, and repeat events.
- Coordinate sleep and wake logic with display backlight, IR timing constraints, storage flushes, and wake-capable buttons.

## Deliverables

- Implement the declarations in `power_input.h`.
- MAX17048 initialization, register reads, quick-start, alert threshold, and hibernate helpers.
- BQ25185 charger-pin decode helpers.
- TPS631000 enable/mode helpers.
- Button scanner and event queue interface.
- Sleep readiness checks and wake reason reporting.

## Hardware Access Plan

This role has medium hardware dependence. Use board sessions after Member 1 verifies I2C and relevant GPIO/EXTI pins. When another member has the board, work with an I2C mock for MAX17048 register reads, debounce tests with synthetic button timelines, and low-power policy review.

## Dependencies

- Member 1 supplies I2C wrappers, GPIO/EXTI wrappers, timebase, regulator/charger pin mappings, and sleep entry hooks.
- Member 3 consumes battery and button events for UI rendering.
- Member 5 needs shutdown/sleep notifications before Flash writes are interrupted.
- Member 2 needs input events to trigger learning and transmission without disturbing IR timing.

## Tests Without Hardware

- Replay synthetic button timelines and verify debounce, hold, repeat, and release behavior.
- Decode mocked MAX17048 VCELL, SOC, STATUS, CONFIG, and HIBRT register values.
- Decode mocked BQ25185 STAT pin combinations and charge-enable state.
- Verify low-battery thresholds and sleep-readiness decisions.
- Test that storage flush and IR transmit can veto sleep entry.

## Stateful IR Notes

For stateful remotes, button events may change stored state rather than map directly to a fixed waveform. For example, a temperature-up press should update the active AC state and then request a full generated frame from the IR subsystem.

## Board References

The Taobao breakout pages require login from this environment. During hardware access, record the exact MAX17048 pins exposed, BQ25185 STAT/CE/TS_MR availability, TPS631000 EN/MODE availability, and whether any board-specific status LED or divider is visible to firmware.

- https://item.taobao.com/item.htm?from=cart&id=718841595707&mi_id=0000P9c8Ki-5FzgiKtTmB_dIbQ6QNGq1IV2HeUgFxDjFaTc&skuId=5009321400725&spm=a1z0d.6639537%2F202410.item.d718841595707.6a367484lhBLUe&upStreamPrice=950
- https://item.taobao.com/item.htm?from=cart&id=898117551322&mi_id=0000aJ5V0wcXNXscYcIKhinvohMSp-VorL9P-hXAWdKDaIk&spm=a1z0d.6639537%2F202410.item.d898117551322.6a367484lhBLUe&upStreamPrice=6000
- https://item.taobao.com/item.htm?spm=a1z0d.6639537/202410.item.d891793158553.6a367484lhBLUe&id=891793158553&from=cart&skuId=5905805890121&mi_id=0000fuUjQBMYYhMdx_pqKwy2lXsSesJ4APjyG-7I7VHmwWg&upStreamPrice=3200
- https://item.taobao.com/item.htm?from=cart&id=1061684386038&mi_id=0000MKb5e3q6VCrHhTJCdkgRNzjVp1HbASpgCNEmgGBC98M&skuId=6272878930778&spm=a1z0d.6639537%2F202410.item.d1061684386038.6a367484lhBLUe&upStreamPrice=5800
