# Member 1: Platform/integration

## Mission

Own the firmware skeleton that lets the rest of the team plug in their modules safely. This includes the STM32F103C8Tx clock tree, pin map, peripheral ownership, scheduler shape, HAL wrapper conventions, and integration test entry points.

## Datasheet-Derived Constraints

- Target the STM32F103C8-class limits unless the physical board proves otherwise: 72 MHz core, 64 KB Flash, 20 KB SRAM, 1 KB Flash erase pages, DMA, SPI, I2C, CRC, and timer IC/OC/PWM resources.
- Do not allocate a full ST7789 framebuffer. A 240x135 RGB565 frame needs 64,800 bytes, which exceeds available SRAM.
- Reserve timer input capture for the TSMP96000 active-low carrier output and timer PWM/gating for the transistor-driven TSAL6200 path.
- Treat the MAX17048 as the only I2C power telemetry device. The BQ25185 and TPS631000 are pin-controlled on the breakout wiring.
- Use unshifted 7-bit I2C addresses in user APIs; the MAX17048 address is `0x36`.

## Responsibilities

- Maintain the CubeMX project configuration and keep generated-file edits inside `USER CODE BEGIN` / `USER CODE END` blocks.
- Define the project pin map for the TSMP96000 carrier output, TSAL6200 PWM/gate transistor path, ST7789 SPI/control pins, MAX17048 I2C/ALRT, BQ25185 STAT/CE/TS_MR pins, TPS631000 EN/MODE pins, buttons, SWD, and debug UART.
- Bring up clocks, GPIO, timers, SPI-DMA, I2C, UART, EXTI, Flash, CRC, and low-power wake sources needed by the other modules.
- Provide scheduler hooks so IR capture/transmit, UI rendering, power/input scanning, and Flash storage do not block timing-critical work.
- Provide HAL wrapper functions for time, GPIO, PWM/timer capture, SPI-DMA, I2C, Flash page erase/program, critical sections, and sleep entry.
- Own integration tests that exercise each module boundary on target hardware.

## Deliverables

- Implement the declarations in `platform_integration.h`.
- A documented pin/peripheral ownership map that names logical breakout signals, STM32 pins, timer channels, DMA channels, and EXTI lines.
- A board bring-up checklist covering power rails, boot, UART logging, SWD, clocks, one sanity test per bus, and one sanity test per power/IR/display signal.
- A hardware access log template so only one person uses the board at a time and test results are reproducible.

## Hardware Access Plan

This role has the highest hardware dependence and should get the first board sessions. Use early sessions to verify clock, debug UART, timers, SPI-DMA, I2C, GPIO, and low-power wake before other members need the board. When another member has the hardware, work on HAL wrapper APIs, fake platform backends, pin-map review, and integration test scaffolding.

## Dependencies

- Member 2 needs timer capture for TSMP96000 and timer PWM/gating for TSAL6200.
- Member 3 needs SPI-DMA, ST7789 control GPIO, and a small-buffer display transfer policy.
- Member 4 needs I2C, MAX17048 ALRT if wired, BQ25185/TPS631000 GPIO, button GPIO/EXTI, and sleep/wake hooks.
- Member 5 needs Flash page layout, CRC availability, and Flash critical-section wrappers.

## Tests Without Hardware

- Compile declarations against stub implementations.
- Review that every planned peripheral and DMA/timer channel has a single owner.
- Run static checks for blocking calls inside scheduler-facing APIs.
- Build host-side fakes for GPIO, time, I2C, SPI-DMA, timer capture, timer PWM, and Flash wrappers.

## Stateful IR Notes

The integration layer must allow Member 2 and Member 5 to exchange full IR state frames, not only fixed learned button waveforms. Scheduler APIs should leave enough time budget for generating an AC-style frame from profile state before transmit starts.

## Board References

The project uses breakout boards from the Taobao links below rather than a custom PCB. These pages require login from this environment, so do not infer unverified pinouts or module features from them; use the IC/controller datasheets until the team records exact breakout pin labels and measurements.

- https://item.taobao.com/item.htm?from=cart&id=718841595707&mi_id=0000P9c8Ki-5FzgiKtTmB_dIbQ6QNGq1IV2HeUgFxDjFaTc&skuId=5009321400725&spm=a1z0d.6639537%2F202410.item.d718841595707.6a367484lhBLUe&upStreamPrice=950
- https://item.taobao.com/item.htm?from=cart&id=898117551322&mi_id=0000aJ5V0wcXNXscYcIKhinvohMSp-VorL9P-hXAWdKDaIk&spm=a1z0d.6639537%2F202410.item.d898117551322.6a367484lhBLUe&upStreamPrice=6000
- https://item.taobao.com/item.htm?spm=a1z0d.6639537/202410.item.d891793158553.6a367484lhBLUe&id=891793158553&from=cart&skuId=5905805890121&mi_id=0000fuUjQBMYYhMdx_pqKwy2lXsSesJ4APjyG-7I7VHmwWg&upStreamPrice=3200
- https://item.taobao.com/item.htm?from=cart&id=1061684386038&mi_id=0000MKb5e3q6VCrHhTJCdkgRNzjVp1HbASpgCNEmgGBC98M&skuId=6272878930778&spm=a1z0d.6639537%2F202410.item.d1061684386038.6a367484lhBLUe&upStreamPrice=5800
