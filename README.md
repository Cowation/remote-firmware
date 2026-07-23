# STM32 IR Remote Firmware

Firmware for the STM32F103C8T6 IR-learning remote described by
`wiring.yaml`. The home screen lists saved raw actions and a
`+ RECORD NEW ACTION` item. Recordings from the TSMP96000 are stored with a
version and CRC in the final 16 KiB of internal Flash, then replayed
asynchronously through TIM1 and the TSAL6200 output stage. The MAX17048 state
of charge is shown at the top right of every application view.

## Build and flash

Use the project Nix development environment:

```sh
nix develop /etc/nixos/dev/stm32
make -j"$(nproc)"
stm32-flash-f103 build/remote-firmware.elf
```

The UART is USART1 on PA9/PA10 at 115200 baud, 8 data bits, no parity, and one
stop bit. Use the stable adapter path from `/dev/serial/by-id/`; do not connect
the adapter VCC while the target is battery-powered.

## UART commands

Commands are case-insensitive and terminated by a newline:

```text
tap UP[+DOWN...]
press UP[+DOWN...]
release UP[+DOWN...]
up | down | left | right | ok | back
status | actions | battery | storage | ir | platform
delete <action-id> CONFIRM
diag loopback
diag emit-test
sleep
storage fill CONFIRM
storage format CONFIRM
reset CONFIRM
help
```

`tap`, `press`, and `release` accept `+`, comma, or space-separated
combinations. Injected and physical inputs enter the same debounced event
queue and application state machine. `diag loopback` records a real optical
NEC-like test frame using the installed emitter/receiver arrangement.
On the home screen, select a saved action and press LEFT to open the delete
confirmation screen. Press OK to delete it or BACK to cancel. The UART
equivalent is `delete <action-id> CONFIRM`; use `actions` to list IDs.
`status` reports the combined logical button mask as well as separate
`physical` and `injected` masks; bits 0 through 5 are UP, DOWN, LEFT, RIGHT,
OK, and BACK.

## Low-power mode

After 30 seconds without button or UART activity on the home screen, the
firmware puts the ST7789 controller to sleep and enters STM32 STOP mode using
the low-power regulator. `sleep` requests the same transition immediately.
Any of the six physical buttons wakes the MCU through EXTI. The firmware
restores the HSE/PLL clock tree to 72 MHz before resuming peripherals, wakes
the display controller, redraws the UI, and reports the latched wake button
over UART.

USART1 cannot wake the MCU from STOP mode. The display backlight is also tied
directly to 3.3 V in the finalized wiring, so firmware can sleep the display
controller but cannot remove the backlight current; a transistor or load
switch would be required for that.

The fill, format, and reset commands require the literal `CONFIRM` suffix.
Lines longer than 95 bytes are discarded and reported as `ERR LINE_TOO_LONG`.
