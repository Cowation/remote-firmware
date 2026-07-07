/**
 * @file display_ui.h
 * @brief Simple ST7789 240x135 display and UI API.
 */
#ifndef DISPLAY_UI_H
#define DISPLAY_UI_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "stm32f1xx_hal.h"

#define DISPLAY_WIDTH 240u
#define DISPLAY_HEIGHT 135u
#define DISPLAY_ST7789_CASET 0x2Au
#define DISPLAY_ST7789_RASET 0x2Bu
#define DISPLAY_ST7789_RAMWR 0x2Cu
#define DISPLAY_ST7789_MADCTL 0x36u
#define DISPLAY_ST7789_COLMOD 0x3Au

/** @brief Build a 16-bit RGB565 color from 8-bit RGB values. */
#define DISPLAY_RGB565(red, green, blue)                  \
  ((Display_Color)(((((uint16_t)(red)) & 0xF8u) << 8) |   \
                   ((((uint16_t)(green)) & 0xFCu) << 3) | \
                   ((((uint16_t)(blue)) & 0xF8u) >> 3)))

/** @brief One RGB565 display pixel. */
typedef uint16_t Display_Color;

/** @brief Rectangular area on the display. */
typedef struct {
  uint16_t x;
  uint16_t y;
  uint16_t width;
  uint16_t height;
} Display_Rect;

/** @brief Screen rotation. */
typedef enum {
  DISPLAY_ROTATION_0,
  DISPLAY_ROTATION_90,
  DISPLAY_ROTATION_180,
  DISPLAY_ROTATION_270,
} Display_Rotation;

/** @brief Main UI screen. */
typedef enum {
  DISPLAY_VIEW_HOME,
  DISPLAY_VIEW_LEARN,
  DISPLAY_VIEW_PROFILES,
  DISPLAY_VIEW_ASSIGN_BUTTON,
  DISPLAY_VIEW_AC_STATE,
  DISPLAY_VIEW_ERROR,
} Display_View;

/** @brief Button event passed to the UI. */
typedef enum {
  DISPLAY_INPUT_NONE,
  DISPLAY_INPUT_UP,
  DISPLAY_INPUT_DOWN,
  DISPLAY_INPUT_LEFT,
  DISPLAY_INPUT_RIGHT,
  DISPLAY_INPUT_SELECT,
  DISPLAY_INPUT_BACK,
} Display_Input;

/** @brief Battery state shown in the UI. */
typedef struct {
  uint8_t percent;
  bool charging;
  bool low;
} Display_Battery;

/** @brief App state shown in the UI. */
typedef struct {
  const char* profile_name;
  const char* button_name;
  bool learning;
  bool transmitting;
  bool stateful;
  int8_t temperature_c;
} Display_Model;

/** @brief Initialize the ST7789 in RGB565 SPI mode. */
HAL_StatusTypeDef Display_Init(void);

/** @brief Set screen rotation. */
HAL_StatusTypeDef Display_SetRotation(Display_Rotation rotation);

/** @brief Turn the backlight on or off. */
HAL_StatusTypeDef Display_SetBacklight(bool enabled);

/** @brief true while SPI-DMA is using the pixel buffer. */
bool Display_IsBusy(void);

/** @brief Write a small RGB565 pixel window using DMA.
 *
 * Do not modify pixels until Display_IsBusy() returns false.
 */
HAL_StatusTypeDef Display_WriteWindow(const Display_Rect* rect,
                                      const Display_Color* pixels,
                                      size_t pixel_count);

/** @brief Change the current UI screen. */
void Display_SetView(Display_View view);

/** @brief Get the current UI screen. */
Display_View Display_GetView(void);

/** @brief Handle one debounced button event. */
void Display_HandleInput(Display_Input input);

/** @brief Render the current UI using small buffers, not a full framebuffer. */
void Display_Render(const Display_Model* model, const Display_Battery* battery);

#ifdef __cplusplus
}
#endif

#endif /* DISPLAY_UI_H */
