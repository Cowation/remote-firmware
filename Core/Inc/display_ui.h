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

/** Maximum number of pixels accepted by one DMA window transfer. */
#define DISPLAY_DMA_MAX_PIXELS (DISPLAY_WIDTH * 4u)
#define DISPLAY_MAX_PROFILE_ITEMS 8u
#define DISPLAY_MAX_BUTTON_ITEMS 16u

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
  DISPLAY_VIEW_SAVING,
  DISPLAY_VIEW_TRANSMIT,
  DISPLAY_VIEW_RESULT,
  DISPLAY_VIEW_DELETE_CONFIRM,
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
  bool available;
  bool charging;
  bool low;
} Display_Battery;

/** @brief One lightweight item supplied to a UI list. */
typedef struct {
  uint32_t id;
  const char* label;
} Display_ListItem;

/** @brief Editable field on a stateful air-conditioner screen. */
typedef enum {
  DISPLAY_AC_FIELD_POWER,
  DISPLAY_AC_FIELD_MODE,
  DISPLAY_AC_FIELD_TEMPERATURE,
  DISPLAY_AC_FIELD_FAN,
  DISPLAY_AC_FIELD_SWING,
} Display_AcField;

/** @brief User intent returned to the application integration layer. */
typedef enum {
  DISPLAY_ACTION_NONE,
  DISPLAY_ACTION_TRANSMIT,
  DISPLAY_ACTION_START_LEARN,
  DISPLAY_ACTION_REQUEST_DELETE,
  DISPLAY_ACTION_CONFIRM_DELETE,
  DISPLAY_ACTION_CANCEL,
  DISPLAY_ACTION_SELECT_PROFILE,
  DISPLAY_ACTION_SELECT_BUTTON,
  DISPLAY_ACTION_SAVE_BUTTON,
  DISPLAY_ACTION_AC_CHANGE,
  DISPLAY_ACTION_AC_TRANSMIT,
} Display_ActionType;

typedef struct {
  Display_ActionType type;
  uint32_t item_id;
  Display_AcField ac_field;
  int16_t value;
} Display_Action;

/** @brief App state shown in the UI. */
typedef struct {
  const char* profile_name;
  const char* button_name;
  const char* status_text;
  const Display_ListItem* profiles;
  size_t profile_count;
  const Display_ListItem* buttons;
  size_t button_count;
  bool learning;
  bool transmitting;
  bool stateful;
  bool ac_power;
  int8_t temperature_c;
  uint8_t ac_mode;
  uint8_t fan_level;
  bool swing;
} Display_Model;

/** @brief Initialize the ST7789 in RGB565 SPI mode. */
HAL_StatusTypeDef Display_Init(void);

/** @brief Set screen rotation. */
HAL_StatusTypeDef Display_SetRotation(Display_Rotation rotation);

/** @brief Turn the backlight on or off. */
HAL_StatusTypeDef Display_SetBacklight(bool enabled);

/** @brief Turn off and sleep the ST7789 controller before MCU STOP mode. */
HAL_StatusTypeDef Display_PrepareSleep(void);

/** @brief Wake the ST7789 controller and request a complete redraw. */
HAL_StatusTypeDef Display_HandleWake(void);

/** @brief true while the ST7789 controller is in sleep-in mode. */
bool Display_IsSleeping(void);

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

/** @brief Pop one user action for the application to execute. */
bool Display_GetAction(Display_Action* action);

/** @brief Render the current UI using small buffers, not a full framebuffer. */
void Display_Render(const Display_Model* model, const Display_Battery* battery);

/** @brief Request a complete redraw on the next render calls. */
void Display_Invalidate(void);

/** @brief Select a diagnostic color-bar screen for display bring-up. */
void Display_SetTestPattern(bool enabled);

#ifdef __cplusplus
}
#endif

#endif /* DISPLAY_UI_H */
