# Member 3: Display/UI

## Mission

Own the ST7789 240x135 display driver and user interface for learning, selecting, editing, and transmitting remote-control profiles.

## Datasheet-Derived Constraints

- The display is driven as an ST7789/ST7789V over 4-wire SPI with command/data control.
- Use RGB565 pixel format via `COLMOD`, address windows via `CASET` and `RASET`, memory writes via `RAMWR`, and orientation via `MADCTL`.
- Do not allocate a full framebuffer. A full 240x135 RGB565 buffer needs 64,800 bytes, while the STM32F103C8 has 20 KB SRAM.
- Rendering must use line buffers, tiles, or immediate primitive drawing with DMA-safe pixel-buffer lifetimes.
- SPI-DMA transfers must not block IR capture/transmit timing.

## Responsibilities

- Bring up the ST7789 controller over SPI with DMA-friendly window flush operations.
- Manage display control pins such as reset, data/command, chip select, and backlight through the platform layer.
- Provide drawing primitives and a small rendering surface suitable for the STM32F103C8Tx memory budget.
- Render battery status, selected profile, selected button, learn/transmit status, and error states.
- Implement menus for learning a signal, assigning a button, selecting a saved remote, and editing stateful remote fields such as temperature or mode.
- Keep UI rendering non-blocking enough that IR capture/transmit timing remains reliable.

## Deliverables

- Implement the declarations in `display_ui.h`.
- ST7789 initialization sequence, RGB565 mode, orientation setup, address-window control, and DMA pixel-window writes.
- Battery icon and low-battery visual states.
- Menu/view rendering functions that consume storage, IR, and power/input state without owning those modules.
- UI test screens for display bring-up and integration debugging.

## Hardware Access Plan

This role has medium hardware dependence. Use board sessions after Member 1 verifies SPI-DMA and display GPIO. When the board is unavailable, build rendering logic against a small memory tile buffer or host-side pixel buffer and review state transitions with exported buffers.

## Dependencies

- Member 1 supplies SPI-DMA, GPIO wrappers, scheduler hooks, and display pin assignments.
- Member 4 supplies MAX17048 battery percentage, BQ25185 charging status, and button events.
- Member 5 supplies profile names, button labels, and saved remote metadata without forcing large payload loads.
- Member 2 supplies learn, analysis, transmit, and protocol generation status.

## Tests Without Hardware

- Render each view into a small test tile buffer and verify clipping against 240x135 bounds.
- Exercise menu navigation from synthetic button events.
- Verify battery icon thresholds and charging state display.
- Ensure display update functions tolerate busy DMA and return without blocking.

## Stateful IR Notes

The UI must make stateful remotes feel different from static buttons. For AC-style remotes, show current power, mode, temperature, fan, and swing state, then ask Member 2 to generate a full-state frame when the user changes a field.

## Board References

The Taobao breakout pages require login from this environment. Confirm the actual display breakout pin labels, power requirements, backlight wiring, and any level shifting during hardware access before final pin assignment.

- https://item.taobao.com/item.htm?from=cart&id=718841595707&mi_id=0000P9c8Ki-5FzgiKtTmB_dIbQ6QNGq1IV2HeUgFxDjFaTc&skuId=5009321400725&spm=a1z0d.6639537%2F202410.item.d718841595707.6a367484lhBLUe&upStreamPrice=950
- https://item.taobao.com/item.htm?from=cart&id=898117551322&mi_id=0000aJ5V0wcXNXscYcIKhinvohMSp-VorL9P-hXAWdKDaIk&spm=a1z0d.6639537%2F202410.item.d898117551322.6a367484lhBLUe&upStreamPrice=6000
- https://item.taobao.com/item.htm?spm=a1z0d.6639537/202410.item.d891793158553.6a367484lhBLUe&id=891793158553&from=cart&skuId=5905805890121&mi_id=0000fuUjQBMYYhMdx_pqKwy2lXsSesJ4APjyG-7I7VHmwWg&upStreamPrice=3200
- https://item.taobao.com/item.htm?from=cart&id=1061684386038&mi_id=0000MKb5e3q6VCrHhTJCdkgRNzjVp1HbASpgCNEmgGBC98M&skuId=6272878930778&spm=a1z0d.6639537%2F202410.item.d1061684386038.6a367484lhBLUe&upStreamPrice=5800
