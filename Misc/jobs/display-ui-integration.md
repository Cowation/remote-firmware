# Display/UI Integration and Bring-Up

## Final Hardware Assumptions

- Display: 1.14-inch ST7789 IPS TFT, 240x135 pixels.
- SPI1 SCK: PA5.
- SPI1 MOSI: PA7.
- LCD reset: PB0.
- LCD data/command: PB1.
- LCD chip select: PB12.
- LCD backlight: tied directly to 3.3 V, so firmware cannot dim or disable it.
- Pixel format: RGB565.
- Rendering: four scan lines per DMA transfer; no full framebuffer.

The default landscape address offsets are `X=40`, `Y=53`. Override
`DISPLAY_X_OFFSET` and `DISPLAY_Y_OFFSET` at compile time if the physical
breakout needs different values.

## Scheduler Contract

Call `Display_Render()` repeatedly from the cooperative main loop. It submits
at most one small SPI-DMA transfer per call and returns immediately while DMA
is busy. Do not wait in a loop for `Display_IsBusy()`.

```c
Display_Model model = {0};
Display_Battery battery = {0};

if (Display_Init() != HAL_OK) {
  Error_Handler();
}

while (1) {
  update_model_from_storage_ir_and_power(&model, &battery);
  Display_Render(&model, &battery);
  handle_display_actions();
}
```

The strings and list arrays only need to remain valid during the
`Display_Render()` call because the display module copies them into bounded
internal storage. At most eight profiles and twelve buttons are shown by this
firmware build.

## Input Mapping

The Power/Input owner should map debounced press or repeat events to
`Display_Input`. Release events do not need to be forwarded.

```c
static Display_Input map_button(Power_Button button) {
  switch (button) {
    case POWER_BUTTON_UP:
      return DISPLAY_INPUT_UP;
    case POWER_BUTTON_DOWN:
      return DISPLAY_INPUT_DOWN;
    case POWER_BUTTON_LEFT:
      return DISPLAY_INPUT_LEFT;
    case POWER_BUTTON_RIGHT:
      return DISPLAY_INPUT_RIGHT;
    case POWER_BUTTON_SELECT:
      return DISPLAY_INPUT_SELECT;
    case POWER_BUTTON_BACK:
      return DISPLAY_INPUT_BACK;
    default:
      return DISPLAY_INPUT_NONE;
  }
}
```

## Action Handling

`Display_HandleInput()` only updates navigation and queues user intent. The
integration layer owns IR, Flash, battery, and application state. Pop actions
with `Display_GetAction()` and dispatch them to the responsible module.

- `DISPLAY_ACTION_TRANSMIT`: transmit the selected button.
- `DISPLAY_ACTION_START_LEARN`: start IR capture for a new command.
- `DISPLAY_ACTION_CANCEL`: cancel the current operation if possible.
- `DISPLAY_ACTION_SELECT_PROFILE`: load `action.item_id` as the active profile.
- `DISPLAY_ACTION_SELECT_BUTTON`: load or assign `action.item_id`.
- `DISPLAY_ACTION_AC_CHANGE`: update `action.ac_field` to `action.value`, save
  the new AC state, and feed it back through the next `Display_Model`.
- `DISPLAY_ACTION_AC_TRANSMIT`: generate and transmit the full AC state frame.

Only one action is queued. The scheduler should drain it on every iteration.

## First Hardware Test

1. Call `Display_SetTestPattern(true)` after `Display_Init()`.
2. Repeatedly call `Display_Render()` until the complete color bars appear.
3. Check that the one-pixel border reaches all four edges.
4. If the image is shifted, adjust `DISPLAY_X_OFFSET` and
   `DISPLAY_Y_OFFSET`.
5. If red and blue are swapped, remove or change `DISPLAY_MADCTL_BGR` in
   `Display_SetRotation()`.
6. If colors look inverted, replace `INVON` with the panel-appropriate
   inversion setting.
7. Disable the test pattern and verify every view with synthetic model data.
8. Finally run IR capture and transmit while the display refreshes, confirming
   that DMA display updates do not disturb IR timing.

## Known Hardware-Only Checks

- Exact panel offsets and preferred landscape orientation.
- RGB versus BGR order.
- Whether display inversion is required by this breakout.
- Stability at the configured 18 MHz SPI clock.
- Sleep behavior, because the finalized BLK connection is always powered.
